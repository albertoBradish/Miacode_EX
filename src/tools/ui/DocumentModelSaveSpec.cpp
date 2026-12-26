#include "app/ui/document/DocumentModel.h"
#include "app/services/PreferenceDocument.h"
#include "common/RuntimePaths.h"
#include "app/services/StickingPublicationMetadata.h"
#include <QDir>

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QTextStream>

namespace {
class FakeBridge final : public miacode::DocumentBridge
{
public:
    QString sourceText() const override { return {}; }
    QString filePath() const override { return {}; }
    int activeDifficultyId() const override { return 5; }
    bool applyCommittedDocument(const QString&, const QString&, int, bool, quint64, CommitKind, bool) override
    { return true; }
    QVariantList recentDocumentEntries() override { return {}; }
    void noteRecentDocument(const QString&) override {}
    void removeRecentDocument(const QString&) override {}
    QVariantList backupDocumentEntries() override { return {}; }
    void restoreBackupDocument(const QString&) override {}
    miacode::chart_transform::ChartNormalizationOptions normalizationOptions() const override { return {}; }
    void setNormalizationOptions(const miacode::chart_transform::ChartNormalizationOptions&) override {}
    bool requestEditorNavigation(int, int, int, int, bool, bool, bool) override { return true; }
    void setDocumentSaveHandler(std::function<bool(const QString&)> value) override { save = std::move(value); }
    void setChartTextHandler(std::function<bool(const QString&)> value) override { chart = std::move(value); }
    void setLeaveDocumentHandler(std::function<void(std::function<void(bool)>)> value) override
    { leave = std::move(value); }
    void requestLeaveDocument(std::function<void(bool)> decided) override { leave(std::move(decided)); }
    bool applyDocumentDesignerSlots(const QVector<QPair<int, QString>>&, bool, const QString&) override
    { return false; }
    void reconcileUnifiedDocumentDesigner(UnifiedDesignerReconcileReason) override {}
    std::function<bool(const QString&)> save;
    std::function<bool(const QString&)> chart;
    std::function<void(std::function<void(bool)>)> leave;
};

bool expect(bool condition, const char* message)
{
    if (!condition) QTextStream(stderr) << "FAIL: " << message << Qt::endl;
    return condition;
}

QByteArray read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool verifyDropBeforePreview()
{
    miacode::ChartWorkspace workspace;
    miacode::ChartWorkspaceFileService files(workspace);
    workspace.openSource("&title=No audio\n&first=0.5\n&inote_4=(120){4}1,2,\nE\n"
                         "&inote_5=(180){4}3,4,\nE\n", {}, 5);
    miacode::AnalysisService analysis(workspace);
    analysis.setDiagnosticsDeferred(true);
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    FakeBridge fake;
    miacode::DocumentBridge* bridge = &fake;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel model(notifications, workspace, files, analysis, requests, bridge, preview);
    const auto old = model.chartText();
    workspace.selectDifficulty(4);
    const QString chart = QStringLiteral("(120){4}1,2,\n||Vig\n3,4,\n||Vig\nE");
    model.setChartText(chart);
    const int left = chart.indexOf(QStringLiteral("2,"));
    const int right = chart.indexOf(QStringLiteral("3,")) + 1;
    const auto revision = workspace.snapshot().revision;
    const auto plan = model.planSelectionDrop(chart, right, left);
    bool ok = expect(!model.planSelectionDrop(old, 0, old.size()) && plan
        && workspace.snapshot().revision == revision, "menu planning uses the active edit without a preview or worker");
    if (plan) {
        model.setChartText(QString(chart).replace(plan->begin, plan->end - plan->begin, plan->replacement));
        const auto reopened = SimaiDocument::fromText(workspace.document().toText());
        ok &= expect(miacode::chart_preview::readDropRegions(reopened, 4).ranges
                == miacode::chart_preview::MediaRanges{{1.0, 2.0}}
            && reopened.difficulty(4)->chart.count(QStringLiteral("||Vig")) == 2
            && miacode::chart_preview::readDropRegions(reopened, 5).ranges.isEmpty()
            && !miacode::chart_preview::demoWindow(reopened).isValid(),
            "reopening preserves the pair and leaves other difficulty, Vig and demo alone");
    }
    analysis.shutdown();
    return ok;
}

bool verifyDifficultyCardProjection()
{
    miacode::ChartWorkspace workspace;
    miacode::ChartWorkspaceFileService files(workspace);
    workspace.openSource("&title=Song\n&artist=Artist\n&des=Shared\n&version=PRiSM\n"
                         "&lv_4=12\n&des_4=Expert designer\n&inote_4=(174.5){4}1,E\n"
                         "&lv_5=14+\n&inote_5=(200){4}A1,E\n", {}, 5);
    miacode::AnalysisService analysis(workspace);
    analysis.setDiagnosticsDeferred(true);
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    FakeBridge fake;
    miacode::DocumentBridge* bridge = &fake;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel model(notifications, workspace, files, analysis, requests, bridge, preview);
    model.setHandOrderFeaturesEnabled(true);
    const auto revision = workspace.snapshot().revision;
    const auto expert = model.difficultyCardTrack(4);
    const auto master = model.difficultyCardTrack(5);
    bool ok = expect(expert.value("difficulty") == "EXPERT" && expert.value("level") == "12"
        && expert.value("designer") == "Expert designer" && expert.value("bpm") == "174.5"
        && expert.value("mode") == "Standard"
        && master.value("difficulty") == "MASTER"
        && master.value("level") == "14+" && master.value("designer") == "Shared"
        && master.value("bpm") == "200" && master.value("mode") == "DX",
        "card projection uses the requested difficulty's level, designer, BPM and chart type");
    ok &= expect(model.metadataVersion() == "PRiSM" && !expert.contains("version") && !master.contains("version"),
        "the chart version stays in metadata and out of difficulty cards");
    ok &= expect(model.currentDifficultyId() == 5 && workspace.snapshot().revision == revision
        && !workspace.snapshot().dirty && model.difficultyCardTrack(7).isEmpty(),
        "previewing a card neither selects an editor difficulty nor changes the document");
    workspace.updateDocumentField(miacode::ChartWorkspaceDocumentField::Title, "Renamed");
    workspace.updateDifficultyField(5, miacode::ChartWorkspaceDifficultyField::Level, "15");
    workspace.replaceDifficultyChart(5, "(180){4}1,E");
    const auto updated = model.difficultyCardTrack(5);
    ok &= expect(updated.value("title") == "Renamed" && updated.value("level") == "15"
        && updated.value("bpm") == "180" && updated.value("mode") == "Standard",
        "metadata and chart edits invalidate the card cache");
    workspace.openSource("&title=Next\n&wholebpm=150\n&lv_5=8\n&inote_5=(100){4}1,E\n", {}, 5);
    const auto replacement = model.difficultyCardTrack(5);
    ok &= expect(replacement.value("title") == "Next" && model.metadataVersion().isEmpty()
        && replacement.value("level") == "8"
        && replacement.value("bpm") == "150",
        "replacement documents refresh the card and preserve the whole-BPM priority");
    workspace.removeDifficulty(5);
    ok &= expect(model.difficultyCardTrack(5).isEmpty(), "deleted difficulties have no stale card");
    analysis.shutdown();
    return ok;
}

bool verifyUnsupportedOpenShowsError()
{
    QTemporaryDir directory;
    if (!directory.isValid()) return false;
    const QString path = directory.filePath(QStringLiteral("非谱面 file.mp4"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write("synthetic non-chart file") < 0) return false;
    file.close();
    miacode::ChartWorkspace workspace;
    miacode::ChartWorkspaceFileService files(workspace);
    workspace.openSource(QStringLiteral("&title=keep\n&inote_5=(120){4}1,E\n"));
    workspace.replaceActiveDifficultyChart(QStringLiteral("(120){4}2,E"));
    miacode::AnalysisService analysis(workspace);
    analysis.setDiagnosticsDeferred(true);
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    FakeBridge fake;
    miacode::DocumentBridge* bridge = &fake;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel model(notifications, workspace, files, analysis, requests, bridge, preview);
    model.setHandOrderFeaturesEnabled(true);
    int notices = 0;
    int replacements = 0;
    QVariantMap notice;
    QObject::connect(&requests, &miacode::UiRequestService::noticeRequested,
        &model, [&](const QString&, const QVariantMap& value) { ++notices; notice = value; });
    QObject::connect(&model, &miacode::ui::DocumentModel::documentReplaced,
        &model, [&] { ++replacements; });
    const auto before = workspace.snapshot();
    bool ok = expect(!model.openFile(QUrl::fromLocalFile(path)) && notices == 1
        && notice.value("severity") == QLatin1String("error")
        && notice.value("title") == qtTrId("document.open_failed")
        && notice.value("text").toString().startsWith(qtTrId("document.unsupported_file_type"))
        && notice.value("text").toString().endsWith(QDir::toNativeSeparators(path)),
        "a pasted unsupported path returns false and presents a file-type error with its path");
    const auto after = workspace.snapshot();
    ok &= expect(after.revision == before.revision && after.sourceText == before.sourceText
        && after.filePath == before.filePath && after.dirty == before.dirty
        && after.documentOpenGeneration == before.documentOpenGeneration && replacements == 0,
        "a rejected open never replaces the edited document or publishes it to the runtime");
    const QString validPath = directory.filePath(QStringLiteral("chart.simai"));
    QFile validFile(validPath);
    if (!validFile.open(QIODevice::WriteOnly) || validFile.write("&title=next\n&inote_5=(120){4}1,E\n") < 0)
        return false;
    validFile.close();
    ok &= expect(model.openFile(QUrl::fromLocalFile(validPath)) && notices == 1
        && workspace.document().title == QLatin1String("next") && replacements == 1,
        "a supported chart can still be opened after dismissing the error");
    analysis.shutdown();
    return ok;
}

bool verifyStickingCopyOnSave()
{
    QTemporaryDir directory;
    if (!directory.isValid()) return false;
    const QString original = directory.filePath(QStringLiteral("maidata.txt"));
    const QString sticking = directory.filePath(QStringLiteral("maidata_sticking.txt"));
    const QByteArray initial = "&title=Original\n&lv_5=12\n&inote_5=(150){16}2,1,2,1,E\n";
    QFile source(original);
    if (!source.open(QIODevice::WriteOnly) || source.write(initial) != initial.size()) return false;
    source.close();
    miacode::ChartWorkspace workspace;
    miacode::ChartWorkspaceFileService files(workspace);
    miacode::AnalysisService analysis(workspace);
    analysis.setDiagnosticsDeferred(true);
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    FakeBridge fake;
    miacode::DocumentBridge* bridge = &fake;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel model(notifications, workspace, files, analysis, requests, bridge, preview);
    model.setHandOrderFeaturesEnabled(true);
    QString prompt, picker;
    QObject::connect(&requests, &miacode::UiRequestService::choiceRequested, &model,
        [&](const QString& id) { prompt = id; });
    QObject::connect(&requests, &miacode::UiRequestService::fileRequested, &model,
        [&](const QString& id) { picker = id; });
    const auto answer = [&](const QString& choice) {
        const QString id = prompt;
        prompt.clear();
        requests.submitChoiceResult(id, choice);
    };

    bool ok = expect(model.openFile(QUrl::fromLocalFile(original)) && model.beginHandOrderEdit()
        && model.currentFilePath() == original && !QFile::exists(sticking) && prompt.isEmpty(),
        "opening a chart and beginning an edit do not create a copy");
    const auto plain = model.chartText();
    const QString annotated = QStringLiteral("(150){16}2~r,1~l,2~r,1~l,E");
    model.setChartText(plain + QStringLiteral("\n|| ~r"));
    ok &= expect(!files.hasHandOrderEdits(), "a comment is not a hand-order edit");
    model.setChartText(QStringLiteral("(150){16}2~,1,2,1,E"));
    ok &= expect(!files.hasHandOrderEdits(), "a partial suffix does not create a hand-order copy");
    model.setChartText(annotated);
    model.setChartText(plain);
    ok &= expect(!files.hasHandOrderEdits() && !QFile::exists(sticking) && !model.dirty(),
        "undo before saving removes the need for a copy");

    model.setChartText(annotated);
    ok &= expect(model.dirty() && !QFile::exists(sticking) && read(original) == initial
        && !files.save(5).accepted && !files.saveAs(original, 0).accepted,
        "inline and pasted annotations are protected even at the file-service boundary");
    ok &= expect(!model.save() && !prompt.isEmpty() && !model.saveWholeDocument()
        && requests.pendingChoiceCount() == 1 && !QFile::exists(sticking),
        "repeated Save waits for a single confirmation before creating anything");
    answer("cancel");
    ok &= expect(model.dirty() && model.chartText() == annotated && model.currentFilePath() == original
        && !QFile::exists(sticking) && read(original) == initial, "cancel retains annotations only in memory");

    model.saveDifficultySection(5);
    model.setChartText(QStringLiteral("(150){16}2~l,1,2,1,E"));
    answer("save");
    ok &= expect(!QFile::exists(sticking) && read(original) == initial && model.dirty(),
        "a stale confirmation cannot save a subsequent revision");
    model.setChartText(annotated);
    model.setMetadataTitle("Marked");
    QCoreApplication::processEvents();
    ok &= expect(!QFile::exists(sticking) && read(original) == initial,
        "automatic metadata saving does not publish the draft to the original");

    bool mayLeave = false;
    int decisions = 0;
    model.requestLeaveDocument([&](bool accepted) { mayLeave = accepted; ++decisions; });
    answer("save");
    ok &= expect(decisions == 0 && !prompt.isEmpty() && !QFile::exists(sticking),
        "saving before close waits for hand-order confirmation");
    answer("cancel");
    ok &= expect(decisions == 1 && !mayLeave && model.dirty() && !QFile::exists(sticking),
        "canceling the copy also cancels close");
    model.saveWholeDocument();
    answer("save");
    ok &= expect(model.currentFilePath() == sticking && !model.dirty() && read(original) == initial
        && read(sticking).contains("&title=Marked") && read(sticking).contains("2~r,1~l,2~r,1~l"),
        "confirmation saves the annotated draft once and selects its copy");
    model.setChartText(QStringLiteral("(150){16}2~l,1,2,1,E"));
    ok &= expect(model.save() && prompt.isEmpty() && read(sticking).contains("2~l,1,2,1")
        && read(original) == initial, "later saves update the active hand-order copy without prompting");
    const QByteArray saved = read(sticking);
    ok &= expect(model.openFile(QUrl::fromLocalFile(directory.path()))
        && model.currentFilePath() == original && model.chartText().contains("2,1,2,1"),
        "opening the folder still selects the original");
    model.setChartText(annotated);
    ok &= expect(!model.saveAs(QUrl::fromLocalFile(original)) && !prompt.isEmpty() && read(sticking) == saved,
        "Save As cannot silently replace an existing copy or put annotations in the original");
    answer("saveAs");
    const QString alternative = directory.filePath(QStringLiteral("alternate.txt"));
    ok &= expect(!picker.isEmpty() && !QFile::exists(alternative), "the user chooses another destination");
    requests.submitFileResult(picker, QUrl::fromLocalFile(alternative));
    ok &= expect(!model.dirty() && model.currentFilePath() == alternative && read(sticking) == saved
        && read(original) == initial && read(alternative).contains("2~r,1~l,2~r,1~l"),
        "saving another version preserves the original and the existing hand-order copy");

    ok &= expect(model.openFile(QUrl::fromLocalFile(original)), "reopen the original for ordinary editing");
    model.setChartText(QStringLiteral("(150){16}2,1,2,1,4,E"));
    ok &= expect(model.save() && prompt.isEmpty() && read(original).contains("2,1,2,1,4")
        && !read(original).contains('~') && read(sticking) == saved,
        "ordinary edits keep saving to the original");

    QTemporaryDir racing;
    if (!racing.isValid()) return false;
    const auto otherChart = racing.filePath("maidata.txt");
    const auto otherCopy = racing.filePath("maidata_sticking.txt");
    ok &= expect(QFile::copy(original, otherChart) && model.openFile(QUrl::fromLocalFile(otherChart)),
        "the next song opens in a separate directory");
    model.setChartText(annotated);
    model.save();
    ok &= expect(!prompt.isEmpty() && QFile::copy(sticking, otherCopy),
        "another writer publishes a hand-order chart while the prompt is open");
    answer("save");
    ok &= expect(!prompt.isEmpty() && read(otherCopy) == saved && model.dirty()
        && model.currentFilePath() == otherChart && read(otherChart) == read(original),
        "a late destination conflict prompts for another name and preserves both files");
    answer("cancel");
    analysis.shutdown();
    return ok;
}

bool verifyStickingPublicationMetadata()
{
    const auto document = SimaiDocument::fromText(QStringLiteral(
        "&title=曲名😀/A:B?\n&first=1.25\n&artist=曲师\n&des=默认谱师\n"
        "&lv_6=14+\n&des_6=难度谱师\n&inote_6=|| (888)\n(150){4}1,// (999)\n"
        "(75)2,|| (777)\n(75)3,(87.5)4,(150)5,E\n"));
    bool ok = expect(miacode::sticking::publicationVideoName(document, 6)
        == QStringLiteral("【舞萌DX手序拆解／读谱辅助】曲名😀／A：B？ REMAS 14+.mp4"),
        "publication video names retain Unicode, use REMAS, and replace illegal filename characters");
    const QString text = miacode::sticking::publicationInfoText(document, 6);
    ok &= expect(text.contains(QStringLiteral("曲名：曲名😀/A:B?\n曲师：曲师\n谱师：难度谱师\n"))
        && text.contains(QStringLiteral("BPM：00:01:250/150.00 - 00:01:650/75.00"))
        && text.contains(QStringLiteral("蓝色为左手，红色为右手"))
        && text.contains(QStringLiteral("星星自暗变为全亮时"))
        && !text.contains(QStringLiteral("999")) && !text.contains(QStringLiteral("888"))
        && !text.contains(QStringLiteral("777")),
        "publication information uses raw metadata and ordered BPM changes, excluding comments and repeated BPM");
    return ok;
}

bool verifyRejectedDraftBlocksPersistenceAndLeave()
{
    QTemporaryDir directory;
    if (!directory.isValid()) return false;
    const QString path = directory.filePath("maidata.txt");
    const QString copy = directory.filePath("copy.txt");
    const QString source = "&title=old\n&custom=old\n&lv_5=12\n&inote_5=(120){4}1,E\n";
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(source.toUtf8()) != source.toUtf8().size()) return false;
    file.close();
    miacode::ChartWorkspace workspace;
    miacode::ChartWorkspaceFileService files(workspace);
    if (!files.open(path).accepted) return false;
    miacode::AnalysisService analysis(workspace);
    analysis.setDiagnosticsDeferred(true);
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    FakeBridge fake;
    miacode::DocumentBridge* bridge = &fake;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel model(notifications, workspace, files, analysis, requests, bridge, preview);
    model.setHandOrderFeaturesEnabled(true);
    model.setWholeSourceEditorActive(true);
    const auto revision = workspace.snapshot().revision;
    const QByteArray originalBytes = read(path);
    const QString rejected = "&custom=new\n&missing_equals\n&another=new";
    bool submitted = false;
    const auto submitDraft = QObject::connect(&model, &miacode::ui::DocumentModel::editingFinishedRequested,
        &model, [&] { if (!submitted) { submitted = true; model.setMetadataExtraText(rejected); } });
    bool ok = expect(!model.save() && submitted && model.metadataExtraText() == rejected
        && !model.metadataExtraError().isEmpty() && model.dirty()
        && model.dirtyEditorKeys().contains("metadata") && !workspace.snapshot().dirty
        && workspace.snapshot().revision == revision && read(path) == originalBytes,
        "input rejected during flush stays visible and dirty without changing workspace or file");
    QObject::disconnect(submitDraft);
    ok &= expect(!model.applyDemoWindow(5.5, 23.0).isEmpty() && workspace.snapshot().revision == revision,
        "invalid extra metadata blocks both demo fields atomically");
    model.setMetadataTitle("new title");
    QCoreApplication::processEvents();
    ok &= expect(model.metadataExtraText() == rejected && read(path) == originalBytes,
        "unrelated metadata updates and autosave preserve the rejected draft");
    ok &= expect(!model.saveWholeDocument() && !model.saveDifficultySection(5)
        && !model.saveAs(QUrl::fromLocalFile(copy)) && !fake.save(copy)
        && !QFile::exists(copy) && read(path) == originalBytes,
        "all manual and bridge save entrances reject invalid input without publishing files");
    bool mayLeave = true;
    int decisions = 0;
    model.requestLeaveDocument([&](bool value) { mayLeave = value; ++decisions; });
    ok &= expect(!mayLeave && decisions == 1 && requests.pendingChoiceCount() == 0,
        "invalid input prevents document close before the clean-workspace fast path");
    model.requestLeaveCurrentField([&](bool value) { mayLeave = value; });
    ok &= expect(!mayLeave && model.metadataExtraText() == rejected,
        "invalid input prevents page navigation and retains its draft");
    model.requestCloseDifficulty(5);
    model.closeDocument();
    ok &= expect(requests.pendingChoiceCount() == 0 && model.hasDocument(),
        "invalid metadata prevents a difficulty close from hiding the input");
    model.setMetadataExtraText("&custom=new\n&another=new");
    ok &= expect(model.metadataExtraError().isEmpty() && model.saveWholeDocument()
        && !model.dirty() && read(path).contains("&custom=new") && read(path).contains("&another=new")
        && read(path).contains("&title=new title"),
        "correcting the draft saves every accepted field and clears its dirty state");
    const auto demoRevision = workspace.snapshot().revision;
    ok &= expect(model.applyDemoWindow(5.5, 23.0).isEmpty() && workspace.snapshot().revision == demoRevision + 1
        && model.saveWholeDocument() && read(path).contains("&demo_seek=5.5")
        && read(path).contains("&demo_len=17.5") && read(path).contains("&custom=new")
        && !read(path).contains("miacode_drop"), "one demo commit saves full duration without touching Drop");
    model.setMetadataExtraText(rejected);
    ok &= expect(model.discardChanges() && model.metadataExtraError().isEmpty() && !model.dirty()
        && model.metadataExtraText().contains("&custom=new"),
        "explicit discard restores the save point and clears the rejected draft");
    model.setMetadataExtraText(rejected);
    workspace.openSource(source, path, 5, miacode::ChartDocumentOrigin::NetPreview);
    ok &= expect(model.metadataExtraError().isEmpty() && !model.dirty()
        && model.metadataExtraText().contains("&custom=old"),
        "a new document generation does not inherit another document's draft");
    model.setMetadataExtraText(rejected);
    ok &= expect(!model.save() && requests.pendingFileRequestCount() == 0 && workspace.isNetPreview(),
        "invalid online-preview input is rejected before requesting a save-as path");
    model.setMetadataExtraText("&custom=online copy");
    ok &= expect(model.saveAs(QUrl::fromLocalFile(copy)) && !workspace.isNetPreview()
        && !model.dirty() && read(copy).contains("&custom=online copy"),
        "corrected online-preview input can still be saved as a local document");
    int metadataNotifications = 0;
    QObject::connect(&model, &miacode::ui::DocumentModel::metadataChanged,
                     &model, [&] { ++metadataNotifications; });
    workspace.updateDocumentField(miacode::ChartWorkspaceDocumentField::First,
                                  QStringLiteral("0.375"));
    ok &= expect(metadataNotifications > 0 && model.currentDifficultyOffset() == QLatin1String("0.375"),
                 "a calibration write through the workspace updates the header offset projection");
    analysis.shutdown();
    return ok;
}
bool verifyPickerDirectories()
{
    QTemporaryDir directory;
    QDir root(directory.path());
    root.mkpath("charts"); root.mkpath("images"); root.mkpath("videos"); root.mkpath("documents");
    const QString chart = directory.filePath("charts/maidata.txt");
    const QString source = "&title=test\n&lv_5=12\n&inote_5=(120){4}1,E\n";
    PreferenceDocument::savePreferencesObject({{"app", QJsonObject{{"last_open_dir", directory.filePath("documents")}}}});
    miacode::ChartWorkspace workspace;
    workspace.openSource(source, chart, 5, miacode::ChartDocumentOrigin::NetPreview);
    miacode::ChartWorkspaceFileService files(workspace);
    miacode::AnalysisService analysis(workspace);
    analysis.setDiagnosticsDeferred(true);
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    FakeBridge fake;
    miacode::DocumentBridge* bridge = &fake;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel model(notifications, workspace, files, analysis, requests, bridge, preview);
    model.setHandOrderFeaturesEnabled(true);
    QString id;
    QVariantMap request;
    QObject::connect(&requests, &miacode::UiRequestService::fileRequested,
                     [&](const QString& nextId, const QVariantMap& value) { id = nextId; request = value; });
    const auto folder = [&] { return request.value("startFolder").toUrl().toLocalFile(); };
    int invalidAudioNotices = 0;
    QObject::connect(&requests, &miacode::UiRequestService::noticeRequested,
                     [&](const QString&, const QVariantMap&) { ++invalidAudioNotices; });
    model.createDocumentFromPickedAudio();
    const auto newFilters = request.value("nameFilters").toStringList();
    const auto openFilters = model.openFileNameFilters();
    bool ok = expect(newFilters.size() == 1 && openFilters.size() == 1
        && openFilters.first() == qtTrId("qml.simai_files_txt_simai"),
        "new picker offers audio only; open picker offers charts only");
    requests.submitFileResult(id, QUrl::fromLocalFile(directory.filePath("documents/not_audio.txt")));
    ok &= expect(invalidAudioNotices == 1 && !QFileInfo::exists(directory.filePath("documents/maidata.txt")),
                 "new chart rejects a non-audio path without creating a chart");
    ok &= expect(!model.openChartFile(QUrl::fromLocalFile(directory.filePath("documents/song.mp3")))
        && invalidAudioNotices == 2 && !QFileInfo::exists(directory.filePath("documents/maidata.txt")),
        "open chart rejects an audio path without creating a chart");
    model.saveWholeDocument();
    ok &= expect(folder() == directory.filePath("documents")
        && request.value("startFile").toUrl().fileName() == QLatin1String("maidata.txt"),
        "first network-preview save uses remembered documents folder and maidata name");
    requests.cancelFileRequest(id);
    ok &= expect(model.fileDialogLocation(false).value("folder").toUrl().toLocalFile() == directory.filePath("documents"),
                 "main open uses the persisted document folder");
    PreferenceDocument::savePreferencesObject({});
    ok &= expect(model.fileDialogLocation(true).value("folder").toUrl().toLocalFile() != QFileInfo(chart).absolutePath(),
                 "network preview with no history never suggests its cache directory");
    PreferenceDocument::savePreferencesObject({{"app", QJsonObject{{"last_open_dir", QFileInfo(chart).absolutePath()}}}});
    ok &= expect(model.fileDialogLocation(true).value("folder").toUrl().toLocalFile() != QFileInfo(chart).absolutePath(),
                 "a network cache stored by an older runtime is not proposed as a save destination");
    workspace.openSource(source, chart, 5);
    ok &= expect(model.fileDialogLocation(true).value("file").toUrl().toLocalFile() == chart,
                 "local save-as proposes the current chart path");
    const auto pick = [&](bool video, const QString& sourcePath) {
        if (video) model.importChartBackgroundVideo(); else model.importChartBackgroundImage();
        requests.submitFileResult(id, QUrl::fromLocalFile(sourcePath));
        if (video) model.importChartBackgroundVideo(); else model.importChartBackgroundImage();
        ok &= expect(folder() == QFileInfo(sourcePath).absolutePath(),
                     video ? "chart video import remembers its source" : "chart image import remembers its source");
        requests.cancelFileRequest(id);
    };
    pick(false, directory.filePath("images/picture.png"));
    pick(true, directory.filePath("videos/background.mp4"));
    model.importChartBackgroundImage();
    ok &= expect(folder() == directory.filePath("images"), "video selection does not overwrite image source history");
    requests.cancelFileRequest(id);
    root.mkpath("new_chart");
    const QString audioPath = directory.filePath("new_chart/song.mp3");
    QFile audio(audioPath);
    if (!audio.open(QIODevice::WriteOnly) || audio.write("audio fixture") < 0) return false;
    audio.close();
    model.createDocumentFromPickedAudio();
    requests.submitFileResult(id, QUrl::fromLocalFile(audioPath));
    ok &= expect(QFileInfo::exists(directory.filePath("new_chart/track.mp3"))
        && QFileInfo::exists(directory.filePath("new_chart/maidata.txt")),
        "new chart from an audio file creates a track and chart beside it");
    analysis.shutdown();
    return ok;
}

bool verifyPlainSimaiExport()
{
    QTemporaryDir directory;
    if (!directory.isValid()) return false;
    const QString path = directory.filePath(QStringLiteral("maidata.txt"));
    const QString plainPath = directory.filePath(QStringLiteral("plain.txt"));
    const QByteArray annotated =
        "&title=A~B\n&lv_5=12\n&inote_5=(120){4}1~l,E\n";
    QFile source(path);
    if (!source.open(QIODevice::WriteOnly) || source.write(annotated) != annotated.size()) {
        return false;
    }
    source.close();

    miacode::ChartWorkspace workspace;
    miacode::ChartWorkspaceFileService files(workspace);
    if (!files.open(path).accepted) return false;
    miacode::AnalysisService analysis(workspace);
    analysis.setDiagnosticsDeferred(true);
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    FakeBridge fake;
    miacode::DocumentBridge* bridge = &fake;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel model(notifications, workspace, files, analysis, requests, bridge, preview);
    model.setHandOrderFeaturesEnabled(true);
    const auto before = workspace.snapshot();
    bool ok = expect(model.exportPlainSimai(QUrl::fromLocalFile(plainPath)),
                     "plain Simai export writes a separate file");
    const QByteArray exported = read(plainPath);
    ok &= expect(exported.contains("&title=A~B") && exported.contains("&inote_5=(120){4}1,E")
                     && !exported.contains("1~l") && read(path) == annotated,
                 "plain export strips chart annotations and preserves source metadata and file");
    ok &= expect(!model.exportPlainSimai(QUrl::fromLocalFile(path)) && read(path) == annotated,
                 "plain export refuses to overwrite the annotated source");
    ok &= expect(workspace.snapshot().revision == before.revision
                     && workspace.snapshot().dirty == before.dirty
                     && workspace.snapshot().filePath == before.filePath,
                 "plain export leaves workspace revision, dirty state and path unchanged");
    analysis.shutdown();
    return ok;
}
bool verifyFirstOpenAutomaticPreparation()
{
    QTemporaryDir directory;
    const QString path = directory.filePath("maidata.txt");
    const QByteArray source = "&title=First open\n&lv_5=12\n&inote_5=(120){4}1,2,3,4,E\n";
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(source) != source.size()) return false;
    file.close();
    auto preferences = PreferenceDocument::loadPreferencesObject();
    auto ui = preferences.value("ui").toObject(); ui.insert("auto_normalize_enabled", true);
    preferences.insert("ui", ui); PreferenceDocument::savePreferencesObject(preferences);
    miacode::ChartWorkspace workspace;
    miacode::ChartWorkspaceFileService files(workspace);
    miacode::AnalysisService analysis(workspace); analysis.setDiagnosticsDeferred(true);
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    FakeBridge fake;
    miacode::DocumentBridge* bridge = &fake;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel model(notifications, workspace, files, analysis, requests, bridge, preview);
    model.setHandOrderFeaturesEnabled(true);
    bool ok = expect(model.openChartFile(QUrl::fromLocalFile(path)), "real document-model open path accepts fixture");
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    const QString copy = directory.filePath("maidata_sticking.txt");
    const QByteArray prepared = read(path);
    ok &= expect(!prepared.isEmpty() && !QFile::exists(copy) && workspace.snapshot().filePath == path
        && !workspace.snapshot().dirty, "first-open preparation acts on the ordinary chart");
    ok &= expect(model.openChartFile(QUrl::fromLocalFile(path)), "already-opened chart reopens");
    QCoreApplication::processEvents();
    ok &= expect(read(path) == prepared && !QFile::exists(copy) && workspace.snapshot().filePath == path,
        "reopen leaves the prepared chart and creates no Sticking files");
    analysis.shutdown();
    return ok;
}

bool verifyExternalChartReload()
{
    QTemporaryDir directory;
    const QString path = directory.filePath("maidata.txt");
    const QByteArray chart = "\n&inote_4=(120){4}1,E\n&inote_5=(120){4}2,E\n";
    const auto replace = [&](const QByteArray& title) {
        const QByteArray source = "&title=" + title + chart;
        for (int attempt = 0; ; ++attempt) {
            QSaveFile file(path);
            const auto fail = [&](const char* stage) {
                QTextStream(stderr) << "External writer " << title << " " << stage << ": "
                                    << file.error() << " " << file.errorString() << Qt::endl;
                return false;
            };
            if (!file.open(QIODevice::WriteOnly)) return fail("open");
            if (file.write(source) != source.size()) return fail("write");
            if (file.commit()) return true;
#ifdef Q_OS_WIN
            // Windows can briefly deny the replacement while the file is
            // being inspected. Retry only the fixture's atomic rename,
            // without dispatching events or answering the reload prompt.
            if (file.error() == QFileDevice::RenameError && attempt < 5) {
                QThread::msleep(5u << attempt);
                continue;
            }
#endif
            return fail("commit");
        }
    };
    if (!replace("Opened")) return false;
    miacode::ChartWorkspace workspace;
    miacode::ChartWorkspaceFileService files(workspace);
    miacode::AnalysisService analysis(workspace);
    analysis.setDiagnosticsDeferred(true);
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    FakeBridge fake;
    miacode::DocumentBridge* bridge = &fake;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel model(notifications, workspace, files, analysis, requests, bridge, preview);
    if (!model.openChartFile(QUrl::fromLocalFile(path), 4)) return false;
    model.checkForExternalChartChange();

    QString requestId;
    QEventLoop loop;
    QObject::connect(&requests, &miacode::UiRequestService::choiceRequested, &loop,
                     [&](const QString& id) { requestId = id; loop.quit(); });
    const auto waitForChoice = [&] {
        if (!requestId.isEmpty()) return true;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(3000);
        loop.exec();
        return !requestId.isEmpty();
    };
    const auto answer = [&](const QString& choice) {
        const QString id = requestId;
        requestId.clear();
        requests.submitChoiceResult(id, choice);
    };

    model.setChartText("(120){4}3,E");
    const auto songIdentity = workspace.songIdentity();
    bool ok = expect(replace("External 1") && waitForChoice(), "atomic disk replacement offers reload");
    answer("keep");
    model.checkForExternalChartChange();
    ok &= expect(requestId.isEmpty() && model.dirty() && model.chartText().contains("3,E")
        && model.metadataTitle() == "Opened", "keep retains memory and acknowledges only the observed change");
    ok &= expect(!model.save() && read(path).contains("External 1"), "keep does not overwrite the external edit");

    ok &= expect(replace("External 2") && waitForChoice(), "a new disk version asks again");
    ok &= expect(replace("External 3"), "replacement while reload is pending succeeds");
    answer("reload");
    ok &= expect(model.metadataTitle() == "Opened" && waitForChoice(), "reload choice only covers the observed bytes");
    answer("reload");
    ok &= expect(model.metadataTitle() == "External 3" && !model.dirty() && model.currentDifficultyId() == 4
        && workspace.songIdentity() == songIdentity, "reload adopts disk as the save point in the current song and difficulty");

    model.setChartText("(120){4}4,E");
    ok &= expect(model.save(), "editor can save after reload");
    model.checkForExternalChartChange();
    ok &= expect(requestId.isEmpty(), "an in-app save does not offer external reload");
    analysis.shutdown();
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    app.setApplicationName(QStringLiteral("MiaCodeDocumentModelSaveSpec"));
    QTemporaryDir profile;
    if (!profile.isValid()) return 1;
    QDir().mkpath(profile.filePath("source")); QDir().mkpath(profile.filePath("runtime/spec"));
    const auto fixtureFile = [&](const QString& name, const QByteArray& data) {
        QFile file(profile.filePath(name)); return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    if (!fixtureFile("baseline.json", "{}") || !fixtureFile("source/AGENTS.md", "synthetic fixture")
        || !fixtureFile("runtime/spec/.sticking-runtime", "MiaCodeSticking.runtime.v1\n")) return 1;
    qputenv("MIACODE_HAND_ORDER_RUNTIME_ROOT", profile.filePath("runtime/spec").toUtf8());
    QString runtimeError;
    if (!miacode::runtime_paths::initializeFromEnvironment(&runtimeError)) {
        QTextStream(stderr) << runtimeError << Qt::endl;
        return 1;
    }
    return verifyExternalChartReload() && verifyFirstOpenAutomaticPreparation()
        && verifyDropBeforePreview() && verifyDifficultyCardProjection() && verifyUnsupportedOpenShowsError()
        && verifyStickingCopyOnSave() && verifyStickingPublicationMetadata()
        && verifyRejectedDraftBlocksPersistenceAndLeave() && verifyPickerDirectories() && verifyPlainSimaiExport() ? 0 : 1;
}
