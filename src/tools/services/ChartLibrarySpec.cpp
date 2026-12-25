#include "app/services/ChartLibraryFiles.h"
#include "app/services/ChartZipExport.h"
#include "app/services/HandOrderFeaturePreferences.h"
#include "app/services/StickingPublicationMetadata.h"
#include <miniz.h>
#include <QDirIterator>
#include "app/services/ManagedChartLibrary.h"
#include "app/services/AutomaticChartPreparation.h"
#include "app/services/PreferenceDocument.h"
#include "app/ui/document/DocumentModel.h"
#include "app/ui/library/ChartLibraryModel.h"
#include "common/RuntimePaths.h"
#include "core/chart/document/SimaiDocument.h"
#include "core/chart/document/SimaiTimingMetadata.h"
#include "core/chart/parser/SimaiParser.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <cmath>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QProcess>
#include <QtEndian>
#include <QQuickItem>
#include <QQuickWindow>
#include <QWheelEvent>
#include <QWindow>
#include <QTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTimeZone>
#include <QTimer>
#include <QTranslator>
#include <algorithm>
#include <memory>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
namespace files = miacode::library;
using miacode::ui::ChartLibraryModel;
using miacode::ui::LibraryDocument;
int failures = 0;

QString createFixtureLibrary(const QString& parent, QString* error)
{
    QTemporaryDir directory(QDir(parent).filePath("library-XXXXXX"));
    if (!directory.isValid()) { *error = directory.errorString(); return {}; }
    directory.setAutoRemove(false);
    return directory.path();
}

void check(bool value, const char* description)
{
    QTextStream(stdout) << (value ? "PASS " : "FAIL ") << description << Qt::endl;
    if (!value) ++failures;
}

bool put(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray get(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray chart(const QString& title)
{
    return (QStringLiteral("&title=") + title
        + QStringLiteral("\n&artist=Generated artist\n&version=QA\n&lv_5=12\n&inote_5=(120){4}1,2h[4:1],3-5[4:1],A1,E\n")).toUtf8();
}

void zipPreferences()
{
    check(files::chartZipOptions(true, false).value("normalize").toBool()
        && !files::chartZipOptions(false, true).value("normalize").toBool(),
        "ZIP normalization initially follows the editor default");
    const QVariantMap choices{{"withoutPvCopy", true}, {"compressVideo", true}, {"basicMetadata", true},
        {"normalize", false}, {"convertSampleRate", true}, {"balanceVolume", true}};
    auto request = choices;
    request.insert("chartPath", "fixture/maidata.txt");
    request.insert("outputZipPath", "fixture/output.zip");
    request.insert("hasPv", true);
    files::saveChartZipOptions(request, true);
    PreferenceDocument::Repository reopened(PreferenceDocument::preferencesFilePath());
    check(reopened.snapshot().value("app").toObject().value("chart_zip").toObject().toVariantMap() == choices,
        "only the six ZIP choices survive a preferences reload");
    auto unavailable = files::chartZipOptions(true, false);
    check(!unavailable.value("hasPv").toBool() && !unavailable.value("withoutPvCopy").toBool()
        && !unavailable.value("compressVideo").toBool() && !unavailable.value("normalize").toBool()
        && unavailable.value("convertSampleRate").toBool() && unavailable.value("balanceVolume").toBool(),
        "missing PV masks only PV options and explicit normalization overrides the global default");
    unavailable.insert("basicMetadata", false);
    files::saveChartZipOptions(unavailable, false);
    auto expected = choices;
    expected.insert("hasPv", true);
    expected.insert("basicMetadata", false);
    check(files::chartZipOptions(true, true) == expected,
        "export without PV remembers other choices and restores both PV options on the next eligible chart");
}

void zipExportOptions(const QString& base)
{
    QDir folder(QDir(base).filePath("zip-options"));
    QDir().mkpath(folder.path());
    const QString path = folder.filePath("maidata.txt");
    const QByteArray bytes = "&title=Test\n&artist=Artist\n&des=Designer\n&first=0.25\n&clock_count=4\n"
        "&wholebpm=120\n&video=pv.mp4\n&version=Custom\n&level_constant_5=14.8\n&lv_5=14+\n"
        "&inote_5=(120){4}1,\n||Drop\n||Vig\n2,3,\n||Drop\n||Vig\n4,E\n"
        "&lv_4=13.7\n&inote_4=(120){4}4,\n|| Drop Start\n||VIG IN\n3,2,\n|| Drop End\n||VIG OUT\n1,E\n";
    put(path, bytes);
    put(folder.filePath("pv.mp4"), "video");
    put(folder.filePath("bg.jpg"), "image");
    put(folder.filePath("track.mp3"), "audio");
    const QString archive = folder.filePath("song.zip");
    const miacode::zip_export::ChartZipInput input{QString::fromUtf8(bytes), path, "pv.mp4", archive};
    const QVariantMap options{{"basicMetadata", true}, {"normalize", true}, {"withoutPvCopy", true}};
    const auto result = files::exportChartZip(input, options);
    check(result.ok && QFile::exists(result.companionPath) && get(path) == bytes,
        "paired normalized ZIP keeps the original chart byte-for-byte");
    for (const auto& zipPath : {archive, result.companionPath}) {
        mz_zip_archive zip{};
        const bool open = mz_zip_reader_init_file(&zip, zipPath.toUtf8().constData(), 0);
        if (!open) { check(false, "exported ZIP opens"); continue; }
        size_t size = 0;
        void* data = mz_zip_reader_extract_file_to_heap(&zip, "maidata.txt", &size, 0);
        const QByteArray text(static_cast<const char*>(data), qsizetype(size));
        mz_free(data);
        const bool hasVideo = zipPath == archive;
        check(text.count("\n||Drop\n||Vig\n") == 2 && text.contains("\n|| Drop Start\n||VIG IN\n")
            && text.contains("\n|| Drop End\n||VIG OUT\n"),
            "both ZIP variants keep new and legacy playback directives on standalone lines");
        check(text.contains("&inote_4=") && text.contains("&inote_5=") && text.contains("&first=0.25")
            && text.contains("&wholebpm=120") && text.contains("&lv_5=14+") && text.contains("&des=Designer")
            && text.contains("&lv_4=13+\n") && !text.contains("13.7")
            && !text.contains("&level_constant") && !text.contains("&version="), "basic ZIP retains timing and display grades for both charts");
        check((mz_zip_reader_locate_file(&zip, "pv.mp4", nullptr, 0) >= 0) == hasVideo
            && text.contains("&video=pv.mp4") == hasVideo && mz_zip_reader_locate_file(&zip, "bg.jpg", nullptr, 0) >= 0
            && mz_zip_reader_locate_file(&zip, "track.mp3", nullptr, 0) >= 0, "companion only omits video and its reference");
        mz_zip_reader_end(&zip);
    }
    const auto before = get(archive);
    const auto canceled = files::exportChartZip(input, options, [](int, int, const QString&) { return false; });
    check(canceled.canceled && get(archive) == before && folder.entryList({"*.zip"}, QDir::Files).size() == 2,
        "canceling paired ZIP preserves previous archives");
    const auto previousCompanion = get(result.companionPath);
    bool removed = false;
    const auto vanished = files::exportChartZip(input, options, [&](int, int, const QString&) {
        if (!removed) removed = QFile::remove(folder.filePath("pv.mp4"));
        return true;
    });
    check(removed && vanished.ok && !vanished.includesVideo() && vanished.companionPath.isEmpty()
        && folder.entryList({"*.zip"}, QDir::Files).size() == 2 && get(result.companionPath) == previousCompanion,
        "PV removed during packaging leaves no new duplicate companion");
    auto staleOptions = options;
    staleOptions.insert("compressVideo", true);
    const auto missingPv = files::exportChartZip(input, staleOptions);
    check(missingPv.ok && !missingPv.includesVideo() && missingPv.companionPath.isEmpty()
        && get(result.companionPath) == previousCompanion
        && folder.entryList({"*.zip"}, QDir::Files).size() == 2, "a missing referenced PV produces only the main ZIP");
}

void handOrderZip(const QString& base)
{
    const QDir folder(QDir(base).filePath("hand-order-zip"));
    const QString original = folder.filePath("maidata.txt");
    const QString copy = folder.filePath("maidata_sticking.txt");
    const QByteArray originalText = "&title=Song/A\n&artist=Artist\n&lv_6=13+\n&inote_6=(120){4}1,2,E\n";
    const QByteArray handText = QStringLiteral(
        "&title=Song/A\n&artist=Artist\n&video=pv.mp4\n&lv_5=12\n&level_constant_5=12.2\n"
        "&inote_5=(120){4}3,4,E\n&lv_6=13+\n&level_constant_6=13.9\n"
        "&inote_6=(120){4}1~l,2~r,E\n&sticking_designer=Previous\n"
        "&Sticking_Designer=Duplicate\n&sticking_time=Old\n").toUtf8();
    const auto document = SimaiDocument::fromText(QString::fromUtf8(handText));
    const auto infoName = miacode::sticking::publicationInfoName(document, 6);
    check(put(original, originalText) && put(copy, handText)
        && put(folder.filePath("track.mp3"), "track") && put(folder.filePath("bg.jpg"), "cover")
        && put(folder.filePath("pv.mp4"), "pv") && put(folder.filePath("excluded.txt"), "other")
        && put(folder.filePath(infoName), "checked publication info")
        && put(folder.filePath(miacode::sticking::publicationInfoName(document, 5)), "other difficulty info"),
        "write isolated hand-order chart and media");

    const QString stem = files::handOrderArchiveStem(document, 6);
    check(stem == QStringLiteral("【Song／A】 【ReMaster】 【13.9】 【手序拆解】"),
        "hand-order ZIP name uses the full difficulty name and the chart constant");
    const auto legacy = SimaiDocument::fromText(QStringLiteral("&title=Legacy\n&lv_5=13.9\n&inote_5=(120){4}1~l,E\n"));
    check(files::handOrderArchiveStem(legacy, 5) == QStringLiteral("【Legacy】 【Master】 【13.9】 【手序拆解】"),
        "legacy decimal lv is used as the constant");

    namespace handOrder = miacode::hand_order_features;
    check(handOrder::designer().isEmpty(), "a new profile does not attribute work to anyone");
    auto preferences = PreferenceDocument::loadPreferencesObject();
    auto settings = preferences.value("app").toObject();
    settings.insert("sticking_designer", QStringLiteral("    ExampleID    "));
    preferences.insert("app", settings);
    check(PreferenceDocument::savePreferencesObject(preferences) && handOrder::designer() == QStringLiteral("ExampleID"),
        "hand-order annotator can be set independently");

    const QString archive = folder.filePath(stem + ".zip");
    const QDateTime timestamp(QDate(2026, 12, 10), QTime(20, 0), QTimeZone::fromSecondsAheadOfUtc(-8 * 3600));
    const auto result = files::exportHandOrderZip(document, 6, copy, archive, handOrder::designer(), timestamp);
    check(result.ok && result.includedEntries == QStringList({"maidata_sticking.txt", "track.mp3", "bg.jpg", "pv.mp4", infoName}),
        "hand-order ZIP contains the copied chart and only its related assets");
    check(get(original) == originalText && get(copy) == handText, "hand-order ZIP leaves both local charts unchanged");

    const QByteArray archiveBytes = get(archive);
    mz_zip_archive zip{};
    if (mz_zip_reader_init_mem(&zip, archiveBytes.constData(), size_t(archiveBytes.size()), 0)) {
        size_t size = 0;
        void* data = mz_zip_reader_extract_file_to_heap(&zip, "maidata_sticking.txt", &size, 0);
        const QByteArray bytes(static_cast<const char*>(data), qsizetype(size));
        mz_free(data);
        check(bytes.contains("&inote_6=") && bytes.contains("1~l,2~r") && bytes.contains("&level_constant_6=13.9")
            && !bytes.contains("&inote_5=") && !bytes.contains("&level_constant_5=")
            && bytes.contains("&sticking_designer=ExampleID\n") && bytes.contains("&sticking_time=2026/12/10, UTC-8")
            && !bytes.contains("Duplicate") && !bytes.contains("Previous") && !bytes.contains("Old"),
            "hand-order ZIP keeps only the selected chart and replaces its export metadata");
        mz_zip_reader_end(&zip);
    } else {
        check(false, "hand-order ZIP opens");
    }
    const auto canceled = files::exportHandOrderZip(document, 6, copy, archive, {}, timestamp,
        [](int, int, const QString&) { return false; });
    check(canceled.canceled && get(archive) == archiveBytes, "canceling hand-order ZIP export preserves the previous archive");

    const QString ordinaryArchive = folder.filePath("ordinary.zip");
    const auto ordinary = files::exportChartZip({QString::fromUtf8(originalText), original, {}, ordinaryArchive}, {});
    check(ordinary.ok && ordinary.includedEntries == QStringList({"maidata.txt", "track.mp3", "bg.jpg", "pv.mp4"}),
        "ordinary ZIP selects standard entries even when a hand-order copy and publication info exist");

    QString libraryError;
    const QString library = createFixtureLibrary(base, &libraryError);
    const std::atomic_bool keepImporting{false};
    const auto regularImport = files::importChartFolders(library, {ordinaryArchive}, keepImporting);
    const auto handOrderImport = files::importChartFolders(library, {archive}, keepImporting);
    const auto indexed = files::librarySongs(library);
    const auto plain = std::find_if(indexed.begin(), indexed.end(), [](const auto& song) {
        return QFileInfo(song.path).fileName() == QLatin1String("maidata.txt");
    });
    const auto handOrderChart = std::find_if(indexed.begin(), indexed.end(), [](const auto& song) {
        return QFileInfo(song.path).fileName() == QLatin1String("maidata_sticking.txt");
    });
    check(regularImport.imported == 1 && handOrderImport.imported == 1 && !handOrderImport.conflicts
            && !handOrderImport.merged && indexed.size() == 2 && plain != indexed.end() && get(plain->path) == originalText
            && handOrderChart != indexed.end() && get(handOrderChart->path).contains("&sticking_designer=ExampleID")
            && get(QFileInfo(handOrderChart->path).dir().filePath("track.mp3")) == "track",
        "managed ZIP import retains maidata_sticking and media alongside the independent same-song original");
    const auto repeatedImport = files::importChartFolders(library, {archive}, keepImporting);
    check(repeatedImport.existing == 1 && !repeatedImport.imported && files::librarySongs(library).size() == 2,
        "reimporting identical hand-order ZIP chart bytes does not add another song");
}

void zipMediaOptions(const QString& base)
{
    const QDir folder(QDir(base).filePath("zip-media"));
    const QString path = folder.filePath("maidata.txt");
    const auto notes = chart("media");
    put(path, notes);
    const auto track = folder.filePath("track.wav");
    const auto video = folder.filePath("pv.mp4");
    const auto ffmpeg = qEnvironmentVariable("MIACODE_FFMPEG_PATH");
    if (QProcess::execute(ffmpeg, {"-loglevel", "error", "-f", "lavfi", "-i",
            "sine=frequency=500:sample_rate=48000:duration=2", track}) != 0
        || QProcess::execute(ffmpeg, {"-loglevel", "error", "-f", "lavfi", "-i",
            "color=size=320x240:duration=2", "-c:v", "libx264", video}) != 0
        || !QFile::resize(video, 20000000)) {
        check(false, "generate media fixtures");
        return;
    }
    const auto originalTrack = get(track);
    const auto originalVideo = get(video);
    const QString target = folder.filePath("song.zip");
    const miacode::zip_export::ChartZipInput input{QString::fromUtf8(notes), path, "pv.mp4", target};
    const auto member = [](const QString& archive, const char* name) {
        mz_zip_archive zip{};
        if (!mz_zip_reader_init_file(&zip, archive.toUtf8().constData(), 0)) return QByteArray();
        size_t size = 0;
        void* data = mz_zip_reader_extract_file_to_heap(&zip, name, &size, 0);
        QByteArray bytes(static_cast<const char*>(data), qsizetype(size));
        mz_free(data);
        mz_zip_reader_end(&zip);
        return bytes;
    };
    const auto sampleRate = [](const QByteArray& wav) -> quint32 {
        const auto fmt = wav.indexOf("fmt ");
        return fmt >= 0 && fmt + 16 <= wav.size()
            ? qFromLittleEndian<quint32>(wav.constData() + fmt + 12) : 0;
    };
    auto result = files::exportChartZip(input, {{"convertSampleRate", true}});
    const auto converted = member(target, "track.wav");
    check(result.ok && sampleRate(converted) == 44100
        && member(target, "pv.mp4") == originalVideo, "sample rate converts independently to 44100 Hz");
    result = files::exportChartZip(input, {{"convertSampleRate", true}, {"balanceVolume", true},
        {"compressVideo", true}, {"withoutPvCopy", true}});
    const auto balanced = member(target, "track.wav");
    const auto compressed = member(target, "pv.mp4");
    check(result.ok && balanced.size() > 28 && balanced != converted
        && sampleRate(balanced) == 44100
        && member(result.companionPath, "track.wav") == balanced
        && member(result.companionPath, "pv.mp4").isEmpty()
        && !compressed.isEmpty() && compressed.size() < originalVideo.size()
        && get(video) == originalVideo && get(track) == originalTrack,
        "combined ZIP processes copies once and shares the adjusted track with the no-PV companion");
    const auto previous = get(target);
    put(track, "broken");
    result = files::exportChartZip(input, {{"balanceVolume", true}});
    check(!result.ok && !result.errorMessage.isEmpty() && get(target) == previous,
        "media processing failure preserves the previous ZIP");
}

void clearRecovery()
{
    QDir runtime(QFileInfo(miacode::runtime_paths::configFile("preferences_v2.json")).absolutePath());
    runtime.cdUp();
    QFile::remove(runtime.filePath("sessions/chart-library.json"));
}

bool settled(ChartLibraryModel& model, int limitMs = 20000)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (model.busy() && elapsed.elapsed() < limitMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    QCoreApplication::processEvents();
    return !model.busy();
}

class LibraryTestBridge final : public miacode::DocumentBridge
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

struct Host {
    miacode::ChartWorkspace workspace;
    miacode::ChartWorkspaceFileService fileService{workspace};
    miacode::AnalysisService analysis{workspace};
    miacode::ShellNotifications notifications;
    miacode::UiRequestService requests;
    LibraryTestBridge bridgeImpl;
    miacode::DocumentBridge* bridge = &bridgeImpl;
    miacode::PreviewSurface* preview = nullptr;
    miacode::ui::DocumentModel document{notifications, workspace, fileService, analysis, requests, bridge, preview};
    std::unique_ptr<ChartLibraryModel> library;
    Host()
    {
        analysis.setDiagnosticsDeferred(true);
        library = std::make_unique<ChartLibraryModel>(requests, document);
    }
    ~Host() { library.reset(); analysis.shutdown(); }
};

void independentSongTabs(const QString& base)
{
    QString error;
    const auto root = createFixtureLibrary(base,&error);
    const auto pathA = QDir(root).filePath("A/maidata.txt");
    const auto pathB = QDir(root).filePath("B/maidata.txt");
    const QByteArray a = "&title=Song A\n&inote_5=(120){4}1,E\n&inote_6=(120){4}2,E\n";
    const QByteArray b = "&title=Song B\n&inote_5=(140){4}3,E\n";
    check(put(pathA,a) && put(pathB,b), "independent song fixtures created");
    Host host;
    auto& document = host.document;
    QString pending;
    QObject::connect(&host.requests,&miacode::UiRequestService::choiceRequested,&document,
        [&](const QString& id,const QVariantMap&) {pending=id;});
    check(document.openFile(QUrl::fromLocalFile(pathA)), "first song opens normally");
    document.selectDifficulty(6);
    const QString editA = "(120){4}4,5,6,E";
    const QString editB = "(140){4}7,8,E";
    document.setChartText(editA);
    check(files::registerSong(root,pathA,"Test") && files::registerSong(root,pathB,"Test")
        && host.library->setRoot(root) && settled(*host.library), "both songs available through library list");
    host.library->selectSongRow(pathB, true, false);
    check(document.currentFilePath() == pathA && document.songTabs().size() == 1 && pending.isEmpty(),
        "Ctrl selection preserves the dirty active document");
    document.openAdditionalSong(pathB);
    check(document.currentFilePath()==pathB && document.songTabs().size()==2 && pending.isEmpty(),
        "additive open retains the outgoing dirty song in the same document model");
    document.setChartText(editB);
    host.library->setDifficultyMask(1 << 5);
    host.library->openInEditor(pathA);
    check(document.currentFilePath()==pathA && document.currentDifficultyId()==5
        && document.dirty() && pending.isEmpty() && document.songTabs().size()==2,
        "ordinary library open activates a parked dirty song at the matching difficulty without prompting");
    host.library->openInEditor(pathB);
    host.library->setDifficultyMask(1 << 6);
    host.library->openInEditor(pathA);
    check(document.currentFilePath()==pathA && document.currentDifficultyId()==6 && document.chartText()==editA
        && document.dirty() && get(pathA)==a && pending.isEmpty() && document.songTabs().size()==2,
        "Opening a parked song switches to the requested difficulty without reloading the dirty parked song");
    host.library->setDifficultyMask(0);
    host.library->openInEditor(pathB);
    const auto openGeneration = document.documentOpenGeneration();
    host.library->openInEditor(pathB);
    check(document.currentFilePath()==pathB && document.chartText()==editB && document.dirty()
        && document.documentOpenGeneration()==openGeneration && pending.isEmpty(),
        "reopening the active library song keeps its unsaved text and open generation");
    check(!document.openAdditionalSong(QDir(base).filePath("missing/maidata.txt"))
        && document.songTabs().size()==2 && document.currentFilePath()==pathB && document.chartText()==editB,
        "failed additive open leaves both tabs intact");
    check(document.openAdditionalSong(pathA) && document.currentSongTab()==0 && document.songTabs().size()==2
        && document.currentDifficultyId()==6 && document.chartText()==editA && document.dirty()
        && get(pathA)==a && get(pathB)==b, "reopening a song restores its unsaved difficulty without a duplicate tab");
    check(!document.saveAs(QUrl::fromLocalFile(pathB)) && get(pathB)==b,
        "Save As cannot overwrite the other open song");
    check(document.activateSongTab(1) && document.chartText()==editB && document.saveWholeDocument()
        && get(pathB).contains(editB.toUtf8()) && get(pathA)==a, "saving B leaves parked A untouched");
    bool exitApproved=true;
    host.bridgeImpl.requestLeaveAllSongs([&](bool accepted) {exitApproved=accepted;});
    check(!pending.isEmpty() && document.currentSongTab()==0, "window close visits unsaved background song");
    host.requests.submitChoiceResult(pending,"cancel");
    check(!exitApproved && document.dirty() && document.songTabs().size()==2, "cancel preserves both tabs");
    pending.clear();
    document.requestCloseSongTab(0);
    host.requests.submitChoiceResult(pending,"discard");
    check(document.songTabs().size()==1 && document.currentFilePath()==pathB && document.chartText().trimmed()==editB
        && get(pathA)==a, "discard closes only A and returns to B at its own save point");
}

void encodingAndNormalization(const QString& base)
{
    QString error, decoded;
    const QByteArray original = QByteArray("\xef\xbb\xbf")
        + "&title=Encoding fixture\r\n&unknown=keep = value\r\n"
          "&custom_multiline=first line\r\nsecond line\r\n"
          "&lv_5=12\r\n&inote_5=(120){4}1,2h[4:1],3-5[4:1],A1,E\r\n";
    check(files::decode(original, &decoded, &error), "UTF-8 BOM and CRLF decode");
    check(!decoded.startsWith(QChar(0xfeff)) && !decoded.contains('\r'), "buffer has no BOM glyph or CRLF duplication");
    check(files::encode(decoded, original) == original, "unchanged buffer round-trips BOM and CRLF exactly");
    QByteArray normalized;
    check(files::normalize(original, &normalized, &error), "valid chart normalization prepares bytes");
    const QByteArray marked = "&title=Cues\r\n&inote_4=(120){8}1,\r\n||Drop\r\n||Vig\r\n2,\r\n||Drop\r\n||Vig\r\nE\r\n"
        "&inote_5=(150){4}3,\r\n|| Drop Start\r\n||VIG IN\r\n4,\r\n|| VIG OUT\r\n|| Drop End\r\nE\r\n";
    QByteArray markedOutput, again;
    check(files::normalize(marked, &markedOutput, &error) && markedOutput != marked
        && markedOutput.contains("\r\n||Drop\r\n||Vig\r\n") && markedOutput.count("||Drop") == 2
        && markedOutput.contains("\r\n|| Drop Start\r\n||VIG IN\r\n")
        && markedOutput.contains("\r\n|| VIG OUT\r\n|| Drop End\r\n")
        && files::normalize(markedOutput, &again, &error) && again == markedOutput,
        "ZIP and library normalization preserve per-difficulty playback marker lines and CRLF");
    check(normalized.startsWith("\xef\xbb\xbf") && !normalized.contains("\r\r\n"), "normalization retains BOM and valid CRLF");
    check(normalized.contains("&unknown=keep = value\r\n&custom_multiline=first line\r\nsecond line\r\n"),
        "unknown fields, multiline values and ordering survive normalization");
    QString normalizedText;
    files::decode(normalized, &normalizedText, &error);
    const auto before = SimaiDocument::fromText(decoded);
    const auto after = SimaiDocument::fromText(normalizedText);
    const auto* beforeDifficulty = before.difficulty(5);
    const auto* afterDifficulty = after.difficulty(5);
    check(beforeDifficulty && afterDifficulty, "normalization retains the difficulty field");
    if (!beforeDifficulty || !afterDifficulty) return;
    const auto beforeNotes = SimaiParser::parseForTimeline(beforeDifficulty->chart, miacode::simai::buildTimingMetadata(before));
    const auto afterNotes = SimaiParser::parseForTimeline(afterDifficulty->chart, miacode::simai::buildTimingMetadata(after));
    bool preserved = beforeNotes.ok && afterNotes.ok && beforeNotes.noteMarkers.size() == afterNotes.noteMarkers.size();
    for (int i = 0; preserved && i < beforeNotes.noteMarkers.size(); ++i) {
        const auto& a = beforeNotes.noteMarkers[i];
        const auto& b = afterNotes.noteMarkers[i];
        preserved = a.type == b.type && a.lane == b.lane && a.endLane == b.endLane
            && std::abs(a.second - b.second) < 1e-8 && std::abs(a.endSecond - b.endSecond) < 1e-8
            && a.slideDisplayKey == b.slideDisplayKey && a.isBreak == b.isBreak && a.isEx == b.isEx
            && a.headBreak == b.headBreak && a.trackBreak == b.trackBreak && a.isMine == b.isMine;
    }
    check(preserved, "normalization preserves representative note types, lanes, timings and attributes");
    const auto native = SimaiParser::parseForTimeline(QStringLiteral("(120){4}1,2,3,4,E"));
    const auto moved = SimaiParser::parseForTimeline(QStringLiteral("(120){4}8,2,3,4,E"));
    check(!miacode::automatic_chart::normalizationPreservesGameplay(native, moved),
        "same count and end time do not permit a changed lane");
    auto retimed = native;
    if (!retimed.noteMarkers.isEmpty()) retimed.noteMarkers[0].second += 0.1;
    check(!miacode::automatic_chart::normalizationPreservesGameplay(native, retimed),
        "same count and end time do not permit shifted note timing");
    check(!files::normalize("&title=A\n&title=B\n&inote_5=(120){4}1,E\n", &normalized, &error),
        "duplicate fields block normalization instead of silently collapsing values");
    check(!files::decode(QByteArray("\xc3\x28", 2), &decoded, &error), "invalid UTF-8 is rejected");
    const QString oversized = QDir(base).filePath("oversized.txt");
    QFile large(oversized);
    check(large.open(QIODevice::WriteOnly) && large.resize(files::kMaximumFileBytes + 1), "oversized fixture created");
    large.close();
    QByteArray bytes;
    check(!files::read(oversized, &bytes, &error), "files over the 4 MiB edit cap are rejected");
}

void fileTransactions(const QString& base)
{
    const QString root = QDir(base).filePath("transactions");
    const QString first = QDir(root).filePath("first/maidata.txt");
    const QString second = QDir(root).filePath("second/maidata.txt");
    const QString outside = QDir(base).filePath("outside/maidata.txt");
    const QByteArray a = chart(QStringLiteral("First")), b = chart(QStringLiteral("Second"));
    check(put(first, a) && put(second, b) && put(outside, a), "transaction fixtures created");
    check(files::withinRoot(root, first) && !files::withinRoot(root, outside), "canonical path boundary excludes sibling directories");
    QString error;
    QVector<files::Change> changes{{first, a, a + "|| A\n", {}}, {second, b + "stale", b + "|| B\n", {}}};
    const QString journal = QDir(base).filePath("journals/transaction.json");
    check(!files::apply(root, &changes, journal, &error) && get(first) == a && get(second) == b,
        "external conflict in a later file prevents every batch write");
    check(!QFileInfo::exists(QDir(root).filePath("first/.autosave")), "full preflight happens before backup writes");

    changes[1].before = b;
    const QString blocked = QDir(root).filePath("second/.autosave");
    check(put(blocked, "blocked"), "backup failure fixture created");
    check(!files::apply(root, &changes, journal, &error) && get(first) == a && get(second) == b,
        "backup failure leaves all source bytes unchanged");
    QFile::remove(blocked);
    const QString invalidJournal = QDir(base).filePath("journal_directory");
    QDir().mkpath(invalidJournal);
    check(!files::apply(root, &changes, invalidJournal, &error) && get(first) == a && get(second) == b,
        "journal creation failure occurs before source mutation");

    QVector<int> checkpoints;
    check(!files::apply(root, &changes, journal + ".cancel", &error, [&](int index) {
        checkpoints.append(index);
        return index == 0;
    }), "canceling at the second write stops a partially applied transaction");
    check(checkpoints == QVector<int>{0, 1} && get(first) == a && get(second) == b,
        "mid-batch cancellation restores the first file and leaves the next file untouched");
    check(QJsonDocument::fromJson(get(journal + ".cancel")).object().value("state") == "rolled_back",
        "cancellation journal records completed rollback");
    const QByteArray intervening = chart(QStringLiteral("Outside edit during cancellation"));
    check(!files::apply(root, &changes, journal + ".external", &error, [&](int index) {
        if (index == 0) return true;
        check(put(first, intervening), "external-write fixture replaces a previously committed file");
        return false;
    }), "transaction stops when cancellation follows an outside edit");
    check(get(first) == intervening && get(second) == b,
        "rollback never overwrites bytes modified outside the transaction");
    check(QJsonDocument::fromJson(get(journal + ".external")).object().value("state") == "recovery_required",
        "rollback conflict is recorded for manual recovery");
    put(first, a);

    check(files::apply(root, &changes, journal, &error), "batch writes all prepared changes");
    check(get(changes[0].backup) == a && get(changes[1].backup) == b, "each backup contains original bytes");
    const auto logged = QJsonDocument::fromJson(get(journal)).object();
    check(logged.value("state") == "complete" && logged.value("written").toInt() == 2,
        "journal records completed file count");
    check(get(first) == changes[0].after && get(second) == changes[1].after, "committed bytes match the preview");
    const QByteArray external = chart(QStringLiteral("External edit"));
    put(second, external);
    check(!files::undo(root, changes, journal + ".undo", &error)
        && get(first) == changes[0].after && get(second) == external,
        "undo preflights all files and preserves an outside edit");
    put(second, changes[1].after);
    check(files::undo(root, changes, journal + ".undo", &error) && get(first) == a && get(second) == b,
        "undo restores all original bytes after a successful preflight");

    const QString link = QDir(root).filePath("redirect.txt");
#ifdef Q_OS_WIN
    const bool linked = CreateSymbolicLinkW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(link).utf16()),
        reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(outside).utf16()), 0x2) != 0;
#else
    const bool linked = QFile::link(outside, link);
#endif
    if (linked) {
        check(!files::withinRoot(root, link), "symbolic-link chart path is rejected");
        QVector<files::Change> redirected{{link, a, b, {}}};
        check(!files::apply(root, &redirected, journal + ".link", &error) && get(outside) == a,
            "transaction cannot write through a symbolic link");
        bool swapped = false;
        check(!files::apply(root, &changes, journal + ".redirected", &error, [&](int index) {
            if (index == 0) return true;
            swapped = QFile::remove(second) && QFile::rename(link, second);
            return swapped;
        }), "path replacement after preflight is rejected at the write boundary");
        check(swapped && get(first) == a && get(outside) == a,
            "late symlink replacement cannot escape the root and prior writes roll back");
        QFile::remove(second);
        put(second, b);
        QFile::remove(link);
    } else QTextStream(stdout) << "SKIP symbolic-link creation is unavailable on this host" << Qt::endl;
}

void indexAndBuffers(const QString& base)
{
    clearRecovery();
    const QString parent = QDir(base).filePath("library");
    QDir().mkpath(parent);
    QString error;
    const QString root = createFixtureLibrary(parent, &error);
    // A pre-bundle library remains readable until its first catalog mutation.
    QFile::remove(files::librarySettingsFile(root));
    put(QDir(root).filePath("miacode-library.json"),R"({"format":"BetterMiacode.ChartLibrary","version":1})");

    check(!root.isEmpty(), "managed test library created");
    const QByteArray identical = chart(QStringLiteral("Duplicate song"));
    for (int i = 0; i < 6; ++i)
        check(put(QDir(root).filePath(QStringLiteral("packs/Test/%1/maidata.txt").arg(i)), i < 2 ? identical : chart(i == 4 ? QStringLiteral("SongUniqueFour") : QStringLiteral("Song %1").arg(i))),
            "index fixture created");
    check(put(QDir(base).filePath("not_selected/maidata.txt"), chart(QStringLiteral("Outside"))), "unselected fixture created");
    Host host;
    auto& model = *host.library;
    check(model.rootPath().isEmpty() && model.totalCount() == 0 && !model.busy(), "new library does not scan an implicit directory");
    check(model.setRoot(root) && settled(model), "explicit root scan completes");
    check(model.totalCount() == 6, "only charts below the chosen root are indexed");
    model.setDuplicatesOnly(true);
    check(model.rowCount() == 2, "duplicate filter uses identical content hashes");
    model.setDuplicatesOnly(false);
    model.setQuery(QStringLiteral("SongUniqueFour"));
    check(model.rowCount() == 1, "search intersects title and other metadata terms");
    model.setQuery({});
    const int previousCount = model.totalCount();
    put(QDir(root).filePath("packs/Test/new/maidata.txt"), chart(QStringLiteral("Newly added")));
    model.refresh(); model.cancel();
    check(settled(model) && model.totalCount() == previousCount, "canceled refresh retains the previous complete index");
    model.refresh();
    check(settled(model) && model.totalCount() == 7, "explicit refresh discovers newly created directories");
    const auto oldLast = model.index(model.rowCount() - 1, 0);
    const QString oldTitle = model.data(oldLast, ChartLibraryModel::TitleRole).toString();
    QString observedOldTitle;
    bool resetObserved = false;
    const auto resetConnection = QObject::connect(&model, &QAbstractItemModel::modelAboutToBeReset, &model, [&] {
        resetObserved = true;
        observedOldTitle = model.data(oldLast, ChartLibraryModel::TitleRole).toString();
    });
    check(QFile::remove(QDir(root).filePath("packs/Test/new/maidata.txt")), "shrinking-index fixture removes one generated chart");
    model.refresh();
    check(settled(model) && model.totalCount() == 6, "refresh removes deleted entries");
    QObject::disconnect(resetConnection);
    check(resetObserved && observedOldTitle == oldTitle,
        "about-to-reset observers can still read the old index before backing storage shrinks");
    const QString first = QDir(root).filePath("packs/Test/0/maidata.txt"), second = QDir(root).filePath("packs/Test/1/maidata.txt");
    model.openBuffer(first);
    auto* a = qobject_cast<LibraryDocument*>(model.activeSession());
    model.openBuffer(second);
    auto* b = qobject_cast<LibraryDocument*>(model.activeSession());
    check(a && b && a != b && model.sessions().size() == 2, "two documents own independent live buffers");
    if (!a || !b) return;
    const QString before = a->text();
    a->setText(before + "|| draft A\n");
    const auto editedRevision = a->revision();
    check(a->dirty() && a->canUndo() && !b->dirty() && b->text() == before, "editing one buffer leaves the other untouched");
    a->undo();
    check(!a->dirty() && a->text() == before && a->canRedo() && a->revision() > editedRevision,
        "undo changes revision and returns to the saved baseline");
    a->redo();
    b->setText(b->text() + "|| draft B\n"); b->undo();
    check(a->dirty() && !b->dirty(), "undo stacks remain independent across active-tab switches");
    check(!model.setRoot(QDir(base).filePath("not_selected")) && model.rootPath() == QFileInfo(root).canonicalFilePath(),
        "changing root cannot discard open documents");
    for (int i = 2; i < 6; ++i) model.openBuffer(QDir(root).filePath(QStringLiteral("packs/Test/%1/maidata.txt").arg(i)));
    check(model.sessions().size() == 5, "buffer count is bounded at five documents");
    model.activateBuffer(0);
    model.saveActive();
    check(settled(model) && !a->dirty() && get(first).contains("draft A"), "saving a buffer writes only its own content");
    a->setText(a->text() + "|| newer A\n");
    const QByteArray external = chart(QStringLiteral("External replacement"));
    put(first, external);
    model.saveActive();
    check(a->dirty() && get(first) == external, "external disk modification blocks buffered save");
    model.selectPath(first, true);
    model.prepareNormalization();
    const int preparedSelectionCount = model.selectedCount();
    model.selectPath(second, true);
    const bool changedDuringPreparation = model.selectedCount() != preparedSelectionCount;
    check(settled(model), "normalization preview preparation completes asynchronously");
    check(!changedDuringPreparation || model.proposals().isEmpty(),
        "selection changes during preparation cannot install an obsolete batch proposal");
    model.applyPrepared();
    check(get(first) == external, "batch apply cannot overwrite an open buffered document");
    model.activateBuffer(0);
    QString requestId;
    QObject::connect(&host.requests, &miacode::UiRequestService::noticeRequested, &host.requests,
        [&](const QString& id, const QVariantMap&) { requestId = id; });
    const auto sessionCount = model.sessions().size();
    model.closeActive();
    check(!requestId.isEmpty(), "dirty buffer close requires an explicit decision");
    host.requests.submitNoticeResult(requestId, false);
    check(model.sessions().size() == sessionCount && model.activeSession() == a,
        "canceling dirty close preserves the buffer and its edits");
}

void importPacks(const QString& base)
{
    clearRecovery();
    QString error;
    const QString root = createFixtureLibrary(base, &error);
    const QDir source(QDir(base).filePath("Pack A"));
    const QString nested = source.filePath("unsorted/sub/renamed.txt");
    const QByteArray dx = chart("Twin[DX]") + "&shortid=18\n&genre=maimai\n&video=media/clip.mp4\n";
    put(nested, dx);
    put(source.filePath("unsorted/sub/track.ogg"), "audio");
    put(source.filePath("unsorted/sub/media/clip.mp4"), "video");
    put(source.filePath("readme.txt"), "ordinary text");
    put(source.filePath("谱面/18/version/other/maidata.txt"), chart("Twin[SD]"));
    const QString packB = QDir(base).filePath("Pack B");
    put(QDir(packB).filePath("odd.simai"), chart("Party") + "&shortid=161852\n&genre=宴会場\n");
    put(source.filePath("unsorted/sub/bg.png"), "art");
    const QDir standard(QFileInfo(source.filePath("谱面/18/version/other/maidata.txt")).dir());
    put(standard.filePath("track.wav"), "audio");
    put(standard.filePath("bg.png"), "art");
    put(QDir(packB).filePath("track.wav"), "audio");
    put(QDir(packB).filePath("bg.png"), "art");
    Host host;
    auto& model = *host.library;
    check(model.setRoot(source.path()) && settled(model), "ordinary folders open without a catalog");
    check(model.setRoot(root) && settled(model), "empty managed library opens");
    model.importFolders({source.path(), packB});
    check(settled(model) && model.totalCount() == 3 && model.packs().size() == 2,
        "batch import detects renamed Simai charts and excludes unrelated files");
    model.setPack("Pack A");
    model.setGenre("maimai");
    check(model.rowCount() == 1 && model.data(model.index(0), ChartLibraryModel::SongIdRole) == "10018",
        "combined pack and genre filters distinguish the DX ID");
    const auto imported = model.data(model.index(0), ChartLibraryModel::PathRole).toString();
    check(get(imported) == dx && get(nested) == dx && get(QFileInfo(imported).dir().filePath("track.ogg")) == "audio"
        && get(QFileInfo(imported).dir().filePath("media/clip.mp4")) == "video",
        "import preserves chart bytes, track and nested referenced video");
    model.setPack({});
    model.setGenre({});
    model.setQuery("Twin[SD]");
    check(model.rowCount() == 1 && model.data(model.index(0), ChartLibraryModel::SongIdRole) == "18",
        "a recognized archive directory supplies the missing standard ID");
    model.setQuery("161852");
    check(model.rowCount() == 1 && model.data(model.index(0), ChartLibraryModel::KindRole) == "UTAGE",
        "extended banquet ID survives import and search");
    model.setQuery({});
    model.importFolders({source.path(), packB});
    check(settled(model) && model.totalCount() == 3, "repeat import is idempotent");
}

void smartImport(const QString& base)
{
    QString error;
    const QString root = createFixtureLibrary(base, &error);
    const QDir inputs(QDir(base).filePath("smart-inputs"));
    const QByteArray common = "&title=Innocent\n&artist=QA\n&des=Test Author\n&genre=Original\n";
    const QByteArray master = common + "&lv_5=13+\n&inote_5=(120){4}1,2,E\n";
    const QByteArray remaster = common + "&lv_6=14\n&inote_6=(120){4}4,3,E\n";
    const auto putSong = [&](const QString& folder, const QByteArray& bytes) {
        put(inputs.filePath(folder + "/maidata.txt"), bytes);
        put(inputs.filePath(folder + "/bg.png"), "test jacket");
        put(inputs.filePath(folder + "/track.wav"), "test audio");
    };
    const std::atomic_bool cancel{false};
    putSong("Pack A", master);
    QList<int> percent;
    const auto first = files::importChartFolders(root, {inputs.filePath("Pack A")}, cancel, {}, {}, false,
        [&](int value){percent.append(value);});
    check(!percent.isEmpty() && percent.first()==0 && percent.last()==100 && std::is_sorted(percent.begin(),percent.end()),
        "import reports monotone percentages through completion");
    check(first.imported == 1, "batch import accepts a chart with both media assets");
    const auto indexed=files::librarySongs(root);
    if (indexed.size()!=1) {check(false,"master is indexed");return;}
    QString canonical=indexed.first().path;
    check(QFileInfo(canonical).dir().absolutePath() != inputs.filePath("Pack A") && QDir(root).relativeFilePath(canonical).count('/') == 1 && QFileInfo(canonical).fileName() == "maidata.txt" && QDir(root).entryList({"*.miabundle"}).isEmpty(),
        "import creates an official-format local song folder");
    const auto makeZip = [&](const QString& filename, const QList<QPair<QByteArray,QByteArray>>& members) {
        mz_zip_archive archive{};
        if (!mz_zip_writer_init_heap(&archive, 0, 0)) return false;
        bool ok = true;
        for (const auto& [name, bytes] : members)
            ok = ok && mz_zip_writer_add_mem(&archive, name.constData(), bytes.constData(), bytes.size(), MZ_BEST_SPEED);
        void* data = nullptr; size_t size = 0;
        ok = ok && mz_zip_writer_finalize_heap_archive(&archive, &data, &size)
            && put(filename, QByteArray(static_cast<const char*>(data), qsizetype(size)));
        mz_free(data); mz_zip_writer_end(&archive);
        return ok;
    };
    const QString zip = inputs.filePath("对照曲包.zip");
    check(makeZip(zip, {{"music/maidata.txt", remaster}, {"music/bg.png","art"}, {"music/track.wav","track"}}), "ZIP fixture created");
    auto merged = files::importChartFolders(root, {zip}, cancel);
    canonical=files::librarySongs(root).first().path;
    const auto combined = get(canonical);
    check(get(inputs.filePath("Pack A/maidata.txt"))==master,"merge preserves the external master");
    check(merged.merged == 1 && !merged.imported && combined.startsWith(master)
        && combined.count("&title=") == 1 && combined.contains("&inote_6="), "ZIP complements a chart without rewriting its original difficulty");
    auto again = files::importChartFolders(root, {zip}, cancel);
    check(again.existing == 1 && !again.merged && !again.imported, "ZIP reimport skips the same difficulty");
    putSong("Different source", master);
    auto duplicate = files::importChartFolders(root, {inputs.filePath("Different source")}, cancel);
    check(duplicate.existing == 1 && !duplicate.imported, "duplicate detection is independent of path and pack");
    putSong("Conflict", QByteArray(master).replace("1,2,E", "8,7,E"));
    auto conflict = files::importChartFolders(root, {inputs.filePath("Conflict")}, cancel);
    check(conflict.conflicts == 1 && get(canonical) == combined, "overlapping difficulty conflict preserves indexed chart");
    putSong("Metadata", QByteArray(remaster).replace("genre=Original", "genre=Changed"));
    check(files::importChartFolders(root, {inputs.filePath("Metadata")}, cancel).conflicts == 1, "disagreeing global metadata blocks a merge");
    putSong("Other author", QByteArray(master).replace("Test Author", "Other Author"));
    check(files::importChartFolders(root, {inputs.filePath("Other author")}, cancel).imported == 1, "different chart credits remain independent");
    put(inputs.filePath("Missing/alternate.simai"), "&title=No media\n&inote_5=(120){4}1,E\n");
    put(inputs.filePath("Missing/no-fields.txt"), "ordinary text accepted by the standalone editor");
    put(inputs.filePath("Missing/no-title.txt"), "&inote_5=(120){4}1,E\n");
    put(inputs.filePath("Missing/metadata-only.txt"), "&title=No chart\n&lv_5=13\n&inote_5= \n&artist=QA\n");
    const QString secondZip = inputs.filePath("Mixed.zip");
    check(makeZip(secondZip, {{"normal/alternate.txt", "&title=ZIP without media\n&inote_4=(120){4}1,E\n"},
                              {"normal/readme.txt", "&title=No chart\n&inote_5= \n&artist=QA\n"}}),
        "content-validation ZIP fixture created");
    const auto mixed = files::importChartFolders(root, {inputs.filePath("Missing"), secondZip}, cancel);
    check(mixed.imported == 2 && mixed.failed == 0,
        "mixed batch imports valid alternate filenames without requiring a designer or media");
    const auto extra = QDir(root).filePath("packs/legacy/copy/maidata.txt");
    put(extra,master);
    check(files::registerSong(root,extra,"legacy"),"register legacy edition");
    auto cleaned=files::importChartFolders(root,{},cancel,{},{canonical},true);
    check(cleaned.existing==1 && QFileInfo::exists(extra),"consolidating references preserves original files");
    const QDir out(QDir(base).filePath("sorted-export"));QDir().mkpath(out.path());
    const auto exported=files::exportLibrary(root,out.path(),cancel,{},&error);
    check(!exported.isEmpty() && QDir(exported).entryList({"*.miabundle"}).isEmpty(),
        "export creates a folder library without a bundle");
    const auto exportedSongs = files::librarySongs(exported);
    check(!exportedSongs.isEmpty() && !QFileInfo::exists(QDir(exported).filePath(".better-library.json"))
        && files::librarySongs(exported).size() == exportedSongs.size(),
        "exported songs are discoverable directly without Better settings");
    check(QFileInfo(QDir(exported).filePath("按谱师查找/Test Author")).isDir()
        && QFileInfo(QDir(exported).filePath("按难度查找/Master")).isDir(),"export has both browse indexes");
#ifdef Q_OS_WIN
    const QDir authorsDir(QDir(exported).filePath("按谱师查找/Test Author"));
    const auto links=authorsDir.entryInfoList({"*.lnk"},QDir::AllEntries|QDir::NoDotAndDotDot);
    check(!links.isEmpty() && QFileInfo(links.first().symLinkTarget()).isDir()
        && QFileInfo::exists(QDir(links.first().symLinkTarget()).filePath("maidata.txt")),
        "a published author shortcut resolves to the song folder");
#endif
    const auto unsafeZip = inputs.filePath("unsafe.zip");
    check(makeZip(unsafeZip, {{"../escape.txt","blocked"}})
        && files::importChartFolders(root, {unsafeZip}, cancel).failed == 1, "archive path outside extraction folder is rejected");

    for (const auto& song : files::librarySongs(root)) {
        if (song.pack != "Pack A") continue;
        const QDir edits(QDir(root).filePath(".edits"));
        const auto beforeLookup = edits.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        check(files::existingChartPath(root, song.path, song.record) == song.path
            && edits.entryList(QDir::Dirs | QDir::NoDotAndDotDot) == beforeLookup,
            "checking an indexed song for an open tab leaves its archive and edit directory untouched");
        const auto editing = files::editableChartPath(root, song.path, song.record);
        check(files::existingChartPath(root, song.path, song.record) == editing,
            "a cached bundle row resolves an existing working chart before the next reindex");
        const auto unrelated = QFileInfo(editing).dir().filePath("notes.md");
        check(!editing.isEmpty() && put(unrelated, "keep me"), "packed chart has a private working copy");
        check(files::removeCollection(root, "Pack A", {editing}) == files::CollectionRemoval::InUse,
            "open working copies protect packs against deletion");
        check(files::removeCollection(root, "Pack A", {}) == files::CollectionRemoval::Removed
                && !QFileInfo::exists(editing) && get(unrelated) == "keep me"
                && get(inputs.filePath("Pack A/maidata.txt")) == master && QFileInfo::exists(zip),
            "pack deletion removes private copies and preserves external originals and unrelated files");
        break;
    }
}

void collectionLifecycle(const QString& base)
{
    clearRecovery();
    QString error;
    const QString root = createFixtureLibrary(base, &error);
    const QDir library(root);
    const auto native = library.filePath("local-project/maidata.txt");
    const auto original = QDir(base).filePath("native-original/maidata.txt");
    const auto invalid = library.filePath("registered-before-upgrade/maidata.txt");
    const auto privateDirectory = library.filePath("packs/Legacy/0123456789abcdef-fedcba9876543210");
    const auto legacy = QDir(privateDirectory).filePath("maidata.txt");
    const auto relatedTrack = QDir(privateDirectory).filePath("track.wav");
    const auto unrelated = QDir(privateDirectory).filePath("notes.md");
    check(put(original, chart("Native save")) && put(library.filePath("local-project/notes.md"), "project notes")
            && put(invalid, "not a Simai chart") && files::registerSong(root, invalid, "Old")
            && put(legacy, chart("Legacy copy")) && put(relatedTrack, "owned track")
            && put(unrelated, "private folder note") && put(library.filePath("packs/Legacy/.source"),
                QFileInfo(original).absolutePath().toUtf8())
            && put(QDir(privateDirectory).filePath("source.json"),
                QJsonDocument(QJsonObject{{"path", original}}).toJson())
            && files::registerSong(root, legacy, "Legacy"),
        "legacy and modern library lifecycle fixtures created");
    Host host;
    auto& model = *host.library;
    check(model.setRoot(root) && settled(model) && model.totalCount() == 1 && !model.hasSong(invalid),
        "refresh hides invalid existing registrations");
    check(host.document.openFile(QUrl::fromLocalFile(original)) && host.document.saveAs(QUrl::fromLocalFile(native)),
        "native editor saves a chart under the open library");
    check(QTest::qWaitFor([&] { return model.hasSong(native) && !model.busy(); }, 6000),
        "successful native Save As registers an eligible chart automatically");
    check(!model.deleteCollection("Legacy", "wrong") && QFileInfo::exists(legacy),
        "pack deletion requires its exact typed name");
    check(model.deleteCollection("Legacy", "Legacy") && settled(model) && !model.packs().contains("Legacy")
            && !QFileInfo::exists(legacy) && !QFileInfo::exists(relatedTrack) && get(unrelated) == "private folder note",
        "legacy pack deletion removes verified managed copies and preserves unrelated siblings");
    check(model.deleteCollection({}, model.collectionName()) && model.rootPath().isEmpty()
            && QFileInfo(root).isDir() && QFileInfo::exists(native) && QFileInfo::exists(original)
            && QFileInfo::exists(invalid) && get(unrelated) == "private folder note",
        "library deletion unregisters the collection and keeps native and external files");
}

void songManager(const QString& base)
{
    clearRecovery();
    QString error;
    const QString root = createFixtureLibrary(base, &error);
    // A pre-bundle library remains readable until its first catalog mutation.
    QFile::remove(files::librarySettingsFile(root));
    put(QDir(root).filePath("miacode-library.json"),R"({"format":"BetterMiacode.ChartLibrary","version":1})");

    const QString file = QDir(root).filePath("packs/Pack/song/maidata.txt");
    const QByteArray original = QByteArray("\xef\xbb\xbf") + "&title=First\r\n&artist=QA\r\n&shortid=10018\r\n"
        "&genre=Old genre\r\n&version=One\r\n&keep=custom\r\n&lv_4=10\r\n&inote_4=(120){4}1,2,E\r\n"
        "&lv_5=13+\r\n&inote_5=(120){4}1,2,3,4,E\r\n";
    put(file, original);
    const QString track = QFileInfo(file).dir().filePath("track.wav");
    put(track, "original audio");
    Host host;
    auto& model = *host.library;
    check(model.setRoot(root) && settled(model), "managed song fixture indexed");
    const auto detail = model.songDetails(file);
    check(detail["songId"] == "10018" && detail["difficulties"].toList().size() == 2
        && detail["track"].toUrl().toLocalFile() == track, "song details bind identity, difficulties and track");
    int noteCount = -1;
    QObject::connect(&model, &ChartLibraryModel::noteCountReady, &model, [&](const QString&, int id, int notes) {
        if (id == 5) noteCount = notes;
    });
    model.requestNoteCount(file, 5);
    QElapsedTimer wait; wait.start();
    while (noteCount < 0 && wait.elapsed() < 5000) { QCoreApplication::processEvents(); QThread::msleep(1); }
    check(noteCount == 4, "count is derived from the selected difficulty");
    const auto stamp = detail["stamp"].toString();
    const auto next = model.stageSongFields(file, stamp, {{"title","Edited"},{"level_constant_5","13.8"},{"des_4","Author"}});
    check(!next.isEmpty() && get(file) == original && model.checkpoint(), "form edits stay in a recoverable draft until saved");
    check(model.stageSongFields(file, stamp, {{"artist","stale"}}).isEmpty(), "stale form cannot overwrite newer draft");
    check(model.stageSongFields(file, next, {{"title","injected\n&artist=bad"}}).isEmpty(), "multiline metadata rejected");
    check(model.saveSong(file) && settled(model), "explicit save writes and refreshes the song");
    auto expected = original;
    expected.replace("&title=First", "&title=Edited");
    expected.insert(3, "&des_4=Author\r\n&level_constant_5=13.8\r\n");
    check(get(file) == expected && model.sessions().isEmpty(), "save preserves notes, other fields, BOM and line endings");
    model.changeCategory("genre", {}, "Unused");
    check(settled(model) && model.genres().contains("Unused"), "unused genre is stored in the library");
    model.changeCategory("genre", "Old genre", "New genre");
    check(settled(model) && get(file).contains("&genre=New genre") && model.categoryUsage("genre","New genre") == 1,
        "category rename updates member songs");
    model.changeCategory("genre", "New genre", {});
    check(model.genres().contains("New genre"), "referenced category cannot be removed");
    model.undoBatch();
    check(settled(model) && get(file) == expected, "undo restores category and song together");
    const auto categorised = model.stageSongFields(file, model.songDetails(file)["stamp"].toString(), {{"miacode_version_category","Custom"}});
    check(!categorised.isEmpty() && model.saveSong(file) && settled(model), "version category can be assigned independently");
    model.changeCategory("miacode_version_category", "Custom", "Local");
    check(settled(model) && model.versions().contains("Local") && get(file).contains("&version=One")
        && get(file).contains("&miacode_version_category=Local"), "renaming a version category preserves the source release");
    model.stageSongFields(file, model.songDetails(file)["stamp"].toString(), {{"title","Discard me"}});
    model.discardSongEdits(file);
    check(model.songDetails(file)["fields"].toMap()["title"] == "Edited", "discard returns to the saved song");
    const QString extra = model.createSong("Pack", "Second", 4);
    check(!extra.isEmpty() && settled(model) && model.totalCount() == 2, "create song in selected pack");
    const QString source = QDir(base).filePath("Imported Folder");
    put(QDir(source).filePath("random.txt"), chart("Third"));
    model.importFolders({source}, "Pack");
    check(settled(model) && model.totalCount() == 3 && model.packs() == QStringList{"Pack"},
        "import songs into an existing pack without creating another pack");
    model.importFolders({source}, "Pack");
    check(settled(model) && model.totalCount() == 3, "repeat targeted import is idempotent");
    const QString audio = QDir(base).filePath("replacement.wav");
    put(audio, "replacement audio");
    model.replaceSongAudio(file, audio);
    check(settled(model) && get(track) == "replacement audio" && get(audio) == "replacement audio",
        "audio replacement copies into managed storage");
    const QDir backups(QDir(root).filePath("media-backups"));
    const auto backupList = backups.entryList(QDir::Files);
    check(backupList.size() == 1 && get(backups.filePath(backupList.value(0))) == "original audio", "old audio is recoverable");
    QString request;
    QObject::connect(&host.requests, &miacode::UiRequestService::noticeRequested, &model,
        [&](const QString& id, const QVariantMap&) { request = id; });
    model.removeSong(extra);
    host.requests.submitNoticeResult(request, false);
    check(QFileInfo::exists(extra), "canceling removal keeps the song");
    model.removeSong(extra);
    host.requests.submitNoticeResult(request, true);
    check(settled(model) && QFileInfo::exists(extra) && model.totalCount() == 2, "removal unlinks the record and preserves its source");
}

void recovery(const QString& base)
{
    clearRecovery();
    const QString parent = QDir(base).filePath("recovery");
    QDir().mkpath(parent);
    QString error;
    const QString root = createFixtureLibrary(parent, &error);
    // A pre-bundle library remains readable until its first catalog mutation.
    QFile::remove(files::librarySettingsFile(root));
    put(QDir(root).filePath("miacode-library.json"),R"({"format":"BetterMiacode.ChartLibrary","version":1})");

    check(!root.isEmpty(), "managed test library created");
    const QString path = QDir(root).filePath("packs/Test/maidata.txt");
    const QByteArray original = QByteArray("\xef\xbb\xbf") + "&title=Recover\r\n&lv_5=1\r\n&inote_5=(120){4}1,E\r\n";
    put(path, original);
    QString draft;
    {
        Host host;
        check(host.library->setRoot(root) && settled(*host.library), "recovery fixture indexes");
        host.library->openBuffer(path);
        auto* buffer = qobject_cast<LibraryDocument*>(host.library->activeSession());
        check(buffer != nullptr, "recovery fixture opens independently");
        if (!buffer) return;
        draft = buffer->text() + "|| recovered draft\n";
        buffer->setText(draft);
        QDir runtime(QFileInfo(miacode::runtime_paths::configFile("preferences_v2.json")).absolutePath());
        runtime.cdUp();
        const QString recoveryFile=runtime.filePath("sessions/chart-library.json");
        QFile::remove(recoveryFile);
        check(QDir().mkpath(recoveryFile), "blocked recovery destination prepared");
        check(!host.library->checkpoint() && buffer->dirty() && buffer->text()==draft && get(path)==original,
            "failed recovery checkpoint blocks closing unsaved drafts without touching source bytes");
        check(QDir().rmdir(recoveryFile) && host.library->checkpoint(), "recovery checkpoint can be retried after fixing storage");
    }
    check(get(path) == original, "saving session recovery never writes the source chart");
    const QString offline=root+"_offline";
    check(QDir().rename(root,offline), "recovery source directory becomes temporarily unavailable");
    {
        Host unavailable;
        check(unavailable.library->sessions().isEmpty() && unavailable.library->checkpoint(),
            "unavailable sources retain deferred recovery without creating empty live buffers");
        QDir runtime(QFileInfo(miacode::runtime_paths::configFile("preferences_v2.json")).absolutePath()); runtime.cdUp();
        const QString record=runtime.filePath("sessions/chart-library.json");
        QFile::remove(record);check(QDir().mkpath(record),"deferred recovery failure fixture created");
        check(!unavailable.library->checkpoint(),"unavailable dirty drafts also block closing if recovery cannot be saved");
        check(QDir().rmdir(record) && unavailable.library->checkpoint(),"deferred draft checkpoint retries without source files");
    }
    check(QDir().rename(offline,root), "recovery source directory returns");
    {
        Host host;
        check(settled(*host.library), "restored library indexed");
        auto* restored = qobject_cast<LibraryDocument*>(host.library->activeSession());
        check(restored && restored->dirty() && restored->text() == draft, "dirty text and path recover from isolated session storage");
        host.library->saveActive();
        check(settled(*host.library) && restored && !restored->dirty(), "recovered document can save against its original hash");
        const auto saved = get(path);
        check(saved.startsWith("\xef\xbb\xbf") && saved.contains("\r\n") && !saved.contains("\r\r\n"),
            "recovered save preserves BOM and CRLF style");
    }
    clearRecovery();
}

QQuickItem* libraryItem(QQuickItem* parent, const QString& name,
                       const char* property = nullptr, const QVariant& value = {})
{
    if (parent->objectName() == name && (!property || parent->property(property) == value)) return parent;
    for (auto* child : parent->childItems()) {
        if (auto* found = libraryItem(child, name, property, value)) return found;
    }
    return nullptr;
}

void libraryListInteractions(const QString& base)
{
    clearRecovery();
    QString error;
    const QString root = createFixtureLibrary(base, &error);
    if (root.isEmpty()) {
        QTextStream(stderr) << error << Qt::endl;
        check(false, "interactive library fixture can be created");
        return;
    }
    QStringList paths;
    bool registered = true;
    for (int i = 1; i <= 12; ++i) {
        const auto path = QDir(root).filePath(QStringLiteral("List/%1/maidata.txt").arg(i));
        auto bytes = QStringLiteral("&title=Aster %1\n&artist=Artist %2\n&lv_5=13\n&inote_5=(120){4}1,E\n")
            .arg(i, 2, 10, QLatin1Char('0')).arg(i).toUtf8();
        if (i == 2) bytes += "&lv_6=14+\n&inote_6=(120){4}2,E\n";
        registered = put(path, bytes) && files::registerSong(root, path, "Keyboard") && registered;
        paths.append(path);
    }
    Host host;
    auto& model = *host.library;
    if (!registered || !model.setRoot(root) || !settled(model)) {
        check(false, "interactive library fixture is ready");
        return;
    }
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral(MIACODE_QML_SPEC_IMPORT_ROOT));
    QQmlComponent harness(&engine);
    harness.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import MiaCode.UI

        ApplicationWindow {
            id: demo
            required property var backend
            required property var editor
            property bool chartInfo: false
            property bool advanced: false
            function showBatch() {
                chartInfo = false
                Qt.callLater(() => libraryPage.openCurrentBatch())
            }
            required property string fixtureFont
            width: 960
            height: 604
            visible: true
            color: Theme.colors.background.panel
            Component.onCompleted: Theme.preferences = appearance
            QtObject {
                id: appearance
                property bool darkTheme: true
                property bool blurMaterialsEnabled: false
                property string activeThemeToken: "dark"
                property string uiFontFamily: demo.fixtureFont
                property font codeFont: Qt.font({family: demo.fixtureFont})
                property int fontSize: 13
                property int editorBlockSpacing: 0
            }
            ChartLibraryPage {
                id: libraryPage
                anchors.fill: parent
                visible: !demo.chartInfo
                library: demo.backend
            }
            Loader {
                anchors.fill: parent
                visible: demo.chartInfo
                active: demo.editor.hasDocument
                sourceComponent: ChartMetadataPage {
                    objectName: "chartMetadataPage"
                    documentSession: demo.editor
                    commands: null
                    libraryModel: demo.backend
                    advancedEnabled: demo.advanced
                    onCurrentChartBatchRequested: demo.showBatch()
                }
            }
        }
    )QML", QUrl());
    const int font = QFontDatabase::addApplicationFont(
        QStringLiteral(MIACODE_SOURCE_ROOT "/assets/fonts/AlibabaPuHuiTi-3-75-SemiBold.ttf"));
    std::unique_ptr<QObject> object(harness.createWithInitialProperties({
        {"backend", QVariant::fromValue(&model)}, {"editor", QVariant::fromValue(&host.document)},
        {"fixtureFont", QFontDatabase::applicationFontFamilies(font).value(0)}
    }));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window || !QTest::qWaitForWindowExposed(window)) {
        QTextStream(stderr) << harness.errorString() << Qt::endl;
        check(false, "managed library list renders in a Quick window");
        return;
    }
    QTest::qWait(60);
    auto* canvas = window->contentItem();
    auto* search = libraryItem(canvas, "chartLibrarySearch");
    auto* list = libraryItem(canvas, "managedLibrarySongList");
    auto* filter = libraryItem(canvas, "chartLibraryDifficultyFilter");
    auto* batch = libraryItem(canvas, "enterLibraryBatchMode");
    const auto row = [&](int index) { return libraryItem(canvas, "chartLibrarySongRow", "chartPath", paths[index]); };
    const auto point = [](QQuickItem* item) {
        return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
    };
    const auto click = [&](QQuickItem* item) { QTest::mouseClick(window, Qt::LeftButton, {}, point(item)); };
    if (!search || !list || !filter || !batch || !row(0) || !row(1)) {
        check(false, "library controls and visible delegates are available");
        return;
    }

    const QString screenshot = qEnvironmentVariable("MIACODE_LIBRARY_SPEC_SCREENSHOT");
    if (!screenshot.isEmpty()) check(window->grabWindow().save(screenshot), "interactive library screenshot saved");

    files::saveChartZipOptions({{"withoutPvCopy", true}, {"compressVideo", true}}, true);
    check(put(QFileInfo(paths[1]).dir().filePath("bg.mp4"), "video"), "second library song has a PV");
    const auto checkPvControls = [&](int index, bool available) {
        model.selectPath(paths[index], true);
        model.prepareZipOptions({}, false);
        const auto matches = [&](const QString& name) {
            auto* item = libraryItem(canvas, name);
            return item && item->isVisible() && item->isEnabled() == available
                && item->property("checked").toBool() == available;
        };
        check(settled(model) && QTest::qWaitFor([&] {
            return matches("chartZipWithoutPvCopy") && matches("chartZipCompressVideo");
        }, 1500), available ? "PV controls restore saved choices" : "both PV controls are disabled and unchecked");
        qreal right = -1;
        qreal previousY = -1;
        for (const auto* name : {"chartZipBasicMetadata", "chartZipNormalize", "chartZipWithoutPvCopy",
                                 "chartZipCompressVideo", "chartZipConvertRate", "chartZipBalanceVolume"}) {
            auto* option = libraryItem(canvas, name);
            check(option != nullptr, "ZIP options expose all six rows");
            if (!option) continue;
            const auto bounds = option->mapRectToScene(option->boundingRect());
            check(bounds.top() > previousY && (right < 0 || qAbs(bounds.right() - right) < 1),
                "ZIP checkboxes share a right edge in chart, video and audio order");
            right = bounds.right();
            previousY = bounds.top();
        }
        QTest::keyClick(window, Qt::Key_Escape);
        check(QTest::qWaitFor([&] {
            auto* item = libraryItem(canvas, "chartZipWithoutPvCopy");
            return !item || !item->isVisible();
        }, 1000), "Escape dismisses the ZIP settings dialog");
        model.selectVisible(false);
    };
    checkPvControls(0, false);
    checkPvControls(1, true);

    const QString standalone = QDir(base).filePath("standalone-ui/alternate.simai");
    check(put(standalone, "&title=Outside\n&version=Legacy edition\n&miacode_drop_fingerprint_5=keep\n&lv_5=13.7\n&inote_5=(172){4}1,E\n")
        && host.document.openFile(QUrl::fromLocalFile(standalone)), "open a standalone chart from outside the displayed library");
    auto* libraryBatch = libraryItem(canvas, "currentChartBatchButton");
    check(libraryBatch && libraryBatch->isEnabled(), "library page offers batch for the open chart");
    window->setProperty("chartInfo", true);
    QTest::qWait(80);
    const auto capture = [&](const QString& name) {
        const QString folder = qEnvironmentVariable("MIACODE_METADATA_QA_DIR");
        if (!folder.isEmpty()) check(window->grabWindow().save(QDir(folder).filePath(name)), "metadata workflow screenshot saved");
    };
    auto* picker = libraryItem(canvas, "metadataVersionPicker");
    auto* custom = libraryItem(canvas, "metadataVersionCustomInput");
    auto* advanced = libraryItem(canvas, "advancedMetadataForm");
    auto* metadataBatch = libraryItem(canvas, "metadataCurrentChartBatchButton");
    if (!picker || !custom || !advanced || !metadataBatch) {
        check(false, "metadata page exposes its version picker and current-chart action");
        return;
    }
    check(picker->property("currentText") == "Legacy edition" && !custom->isVisible()
        && !advanced->isVisible() && !host.document.dirty(), "viewing legacy metadata preserves its original version");
    capture("metadata.png");
    {
        QString requestId;
        QVariantMap pickerRequest;
        const auto connection = QObject::connect(&host.requests, &miacode::UiRequestService::fileRequested,
            &host.document, [&](const QString& id, const QVariantMap& request) {
                requestId = id;
                pickerRequest = request;
            });
        const QString output = QDir(base).filePath("difficulty-card.png");
        const auto source = get(standalone);
        QImage image(420, 690, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        image.setPixelColor(40, 30, Qt::red);
        host.document.requestDifficultyCardSave(5, image);
        check(!requestId.isEmpty() && pickerRequest.value("saveMode").toBool()
            && pickerRequest.value("defaultSuffix") == "png"
            && pickerRequest.value("startPath").toString().endsWith("MASTER.png"),
            "card export requests a PNG destination for the selected chart");
        host.requests.cancelFileRequest(requestId);
        check(!QFileInfo::exists(output) && !host.document.dirty(), "canceling a card export makes no changes");
        host.document.requestDifficultyCardSave(5, image);
        host.requests.submitFileResult(requestId, QUrl::fromLocalFile(output));
        QObject::disconnect(connection);
        const QImage saved(output);
        check(saved.size() == image.size() && saved.pixelColor(40, 30) == QColor(Qt::red)
            && saved.pixelColor(0, 0).alpha() == 0 && get(standalone) == source,
            "card PNG preserves alpha and leaves chart data unchanged");
    }
    window->resize(420, 604);
    QTest::qWait(60);
    const QRectF narrowPicker = picker->mapRectToScene(picker->boundingRect());
    auto* cardSelector = libraryItem(canvas, "metadataCardDifficultySelector");
    auto* cardExport = libraryItem(canvas, "metadataCardExport");
    check(cardSelector && cardExport && cardExport->isEnabled() && cardSelector->width() > 0
        && cardSelector->mapRectToScene(cardSelector->boundingRect()).right()
            <= cardExport->mapRectToScene(cardExport->boundingRect()).left()
        && cardExport->mapRectToScene(cardExport->boundingRect()).right() <= window->width(),
        "the PNG action fits to the right of the difficulty selector in narrow docks");
    check(narrowPicker.left() >= 0 && narrowPicker.right() <= window->width()
        && metadataBatch->mapRectToScene(metadataBatch->boundingRect()).right() <= window->width(),
        "the version picker and batch action fit a narrow editor dock");
    window->resize(960, 604);
    QTest::qWait(60);
    click(picker);
    QTest::qWait(100);
    capture("version-options.png");
    QTest::keyClick(window, Qt::Key_End);
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(50);
    check(custom->hasActiveFocus() && custom->property("text") == "Legacy edition" && !host.document.dirty(),
        "selecting Custom opens the existing version without editing it");
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(window, Qt::Key_X);
    QTest::keyClick(window, Qt::Key_Return);
    check(host.document.metadataVersion() == "x", "typing a custom version commits from the metadata form");
    const auto official = host.document.officialChartVersions();
    click(picker);
    QTest::qWait(100);
    QTest::keyClick(window, Qt::Key_Home);
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(180);
    check(!official.isEmpty() && host.document.metadataVersion() == official.first() && !custom->isVisible(),
        "choosing a preset replaces the custom value with its canonical spelling");
    click(picker);
    QTest::qWait(100);
    QTest::keyClick(window, Qt::Key_Home);
    QTest::keyClick(window, Qt::Key_Return);
    check(QTest::qWaitFor([&] { return host.document.metadataVersion().isEmpty(); }, 400),
        "choosing Unset clears the stored version");
    check(host.document.saveWholeDocument() && get(standalone).contains("&miacode_drop_fingerprint_5=keep"),
        "saving chart metadata preserves hidden technical fields on disk");
    window->setProperty("advanced", true);
    QTest::qWait(50);
    auto* info = libraryItem(canvas, "chartMetadataPage");
    if (info) {
        info->setProperty("contentY", qMax(0.0, info->property("contentHeight").toDouble() - info->height()));
        QTest::qWait(60);
        capture("advanced-metadata.png");
        auto* toggle = libraryItem(canvas, "metadataShowRawFields");
        auto* viewport = libraryItem(canvas, "metadataRawViewport");
        auto* editor = libraryItem(canvas, "metadataRawEditor");
        check(toggle && viewport && editor, "raw metadata editor and its own viewport exist");
        if (toggle && viewport && editor) {
            click(toggle);
            check(QTest::qWaitFor([&] { return editor->hasActiveFocus() && viewport->height() > 0; }),
                "showing raw fields focuses the editor");
            const auto original = host.document.metadataExtraText();
            auto longText = original;
            for (int i = 0; i < 60; ++i) longText += QStringLiteral("\n&extra%1=value").arg(i);
            longText += QStringLiteral("\n&last=") + QString(300, QLatin1Char('x'));
            editor->setProperty("text", longText);
            QTest::keyClick(window, Qt::Key_End, Qt::ControlModifier);
            QTest::keyClick(window, Qt::Key_W);
            check(QTest::qWaitFor([&] {
                return viewport->property("contentX").toReal() > 0 && viewport->property("contentY").toReal() > 0;
            }), "Ctrl+End follows the caret to a long final line on both axes");
            check(host.document.saveWholeDocument() && get(standalone).contains("xxxxw"),
                "saving with focus in the raw editor submits the last keystroke");
            check(QTest::qWaitFor([&] {
                const auto rect = viewport->mapRectToScene(viewport->boundingRect());
                return rect.top() >= 0 && rect.bottom() <= window->height();
            }), "raw editor is revealed before wheel input");
            const auto outerY = info->property("contentY").toReal();
            const auto innerY = viewport->property("contentY").toReal();
            const auto pos = point(viewport);
            QWheelEvent up(pos, window->mapToGlobal(pos), {}, {0, 120}, Qt::NoButton, Qt::NoModifier,
                           Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(window, &up);
            check(viewport->property("contentY").toReal() < innerY && info->property("contentY").toReal() == outerY,
                "wheel over raw fields scrolls the editor without moving the metadata page");
            const QString rejected = "&extra=value\n&missing_equals";
            editor->setProperty("text", rejected);
            check(!host.document.finishPendingEdits() && host.document.metadataExtraText() == rejected
                && !host.document.metadataExtraError().isEmpty(), "invalid raw text stays in the document draft");
            editor->setProperty("text", original);
            check(host.document.saveWholeDocument() && host.document.metadataExtraError().isEmpty(),
                "correcting the raw draft restores saving");
            toggle->setProperty("checked", false);
        }
        info->setProperty("contentY", 0.0);
        QTest::qWait(60);
    }
    check(settled(model) && metadataBatch->isEnabled(), "the open saved chart is ready for batch processing");
    click(metadataBatch);
    check(!window->property("chartInfo").toBool(), "one click on the metadata action opens the library dock");
    QQuickItem* cleanup = nullptr;
    const bool menuOpened = QTest::qWaitFor([&] {
        cleanup = libraryItem(canvas, "currentChartCleanup");
        return cleanup && cleanup->isVisible();
    }, 2000);
    if (menuOpened) {
        auto* target = libraryItem(canvas, "currentBatchTarget", "visible", true);
        check(target && target->property("text").toString().contains("Outside"), "current-chart menu names the external chart");
        capture("current-chart-batch.png");
        click(cleanup);
    }
    check(menuOpened && settled(model) && model.proposals().size() == 1
        && model.proposals().first().toMap().value("path") == standalone && model.selectedCount() == 0,
        "the current chart menu previews only the open chart without a library selection");
    window->setProperty("chartInfo", true);
    QTest::qWait(80);
    host.document.selectDifficulty(5);
    host.document.setChartText("(172){4}7,8,7,E");
    metadataBatch = libraryItem(canvas, "metadataCurrentChartBatchButton");
    info = libraryItem(canvas, "chartMetadataPage");
    auto* confirm = info ? info->findChild<QObject*>("metadataSaveBeforeBatch") : nullptr;
    if (metadataBatch && confirm) {
        click(metadataBatch);
        check(confirm->property("visible").toBool(), "batch offers to save current edits in place");
        QMetaObject::invokeMethod(confirm, "reject");
        QTest::qWait(180);
        check(host.document.dirty() && !get(standalone).contains("7,8,7,E"), "canceling preserves the unsaved draft");
        click(metadataBatch);
        QMetaObject::invokeMethod(confirm, "accept");
        QTest::qWait(180);
        check(!host.document.dirty() && get(standalone).contains("7,8,7,E")
            && !window->property("chartInfo").toBool(), "saving proceeds to the current-chart batch action");
        QTest::keyClick(window, Qt::Key_Escape);
    } else {
        check(false, "the dirty-chart confirmation is available");
    }
    host.document.closeDocument();

    click(row(1));
    check(row(1)->property("selected").toBool() && host.document.currentFilePath().isEmpty(),
        "single click selects the song details");
    QTest::mouseDClick(window, Qt::LeftButton, {}, point(row(1)));
    check(host.document.currentFilePath() == paths[1], "double click opens the selected song");
    host.document.closeDocument();

    click(row(0));
    QTest::keyPress(window, Qt::Key_Control);
    QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, point(row(2)));
    check(model.selectedCount() == 2, "Ctrl adds a nonadjacent row");
    QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, point(row(2)));
    QTest::keyRelease(window, Qt::Key_Control);
    check(model.selectedCount() == 1, "Ctrl toggles an existing selection");
    QTest::keyPress(window, Qt::Key_Shift);
    QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, point(row(1)));
    QTest::keyRelease(window, Qt::Key_Shift);
    check(model.selectedCount() == 2, "Shift replaces the selection with the visible anchor range");
    model.selectSongRow(paths[0], true, true);
    check(model.selectedCount() == 3, "Ctrl+Shift adds the visible range to the selection");
    model.selectSongRow(paths[1], false, false);

    const qreal start = list->property("contentY").toReal();
    const qreal rowHeight = row(1)->y() - row(0)->y();
    const QPoint wheelPoint = point(list);
    QWheelEvent notch(wheelPoint, window->mapToGlobal(wheelPoint), {}, {0, -120},
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(window, &notch);
    check(qAbs(list->property("contentY").toReal() - start - rowHeight) < 1.0
        && row(1)->property("selected").toBool(), "one wheel notch scrolls one result without selecting another song");

    click(search);
    QTest::keyClick(window, Qt::Key_0);
    QTest::keyClick(window, Qt::Key_2);
    check(model.query() == QStringLiteral("02") && model.rowCount() == 1,
        "search filters the Better model as the user types");
    QTest::keyClick(window, Qt::Key_Down);
    check(list->hasActiveFocus() && list->property("currentIndex").toInt() == 0,
        "down transfers focus from search to the matching result");
    QTest::keyClick(window, Qt::Key_Return);
    check(host.document.currentFilePath() == paths[1], "enter opens the focused result");
    host.document.closeDocument();
    model.setQuery({});
    // Wait for the selection change and the previous popup's exit to settle before clicking.
    check(QTest::qWaitFor([&] {
        return window->isActive() && filter->isVisible() && filter->isEnabled()
            && !model.busy() && model.rowCount() == paths.size() && row(1);
    }, 2000), "filter is available after leaving the editor");
    QTest::qWait(200);
    click(filter);
    check(QTest::qWaitFor([&] {
        const auto* active = window->activeFocusItem();
        return active && active->property("difficultyId").toInt() == 1;
    }, 1500), "difficulty popup focuses its first visible entry");
    capture("library-filter.png");
    auto* popupInitialFocus = window->activeFocusItem();
    const int firstOption = popupInitialFocus ? popupInitialFocus->property("difficultyId").toInt() : 0;
    QTest::keyClick(window, Qt::Key_Up);
    QTest::keyClick(window, Qt::Key_Up);
    auto* popupLastFocus = window->activeFocusItem();
    const int targetOption = popupLastFocus ? popupLastFocus->property("difficultyId").toInt() : 0;
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(170);
    if (model.difficultyMask() != (1 << 6)) {
        QTextStream(stderr) << "difficulty popup: initial=" << firstOption << " target=" << targetOption
                            << " mask=" << model.difficultyMask()
                            << " active=" << filter->property("active").toBool()
                            << " focus=" << (popupLastFocus ? popupLastFocus->metaObject()->className() : "-")
                            << " window=" << window->isActive() << Qt::endl;
    }
    check(model.difficultyMask() == (1 << 6) && model.rowCount() == 1,
        "keyboard toggles Re:MASTER through the multi-select difficulty popup");
    if (model.difficultyMask() == (1 << 6)) {
        QTest::keyClick(window, Qt::Key_Up);
        QTest::keyClick(window, Qt::Key_Return);
        check(model.difficultyMask() == ((1 << 5) | (1 << 6)) && model.rowCount() == paths.size(),
            "a second keyboard choice stays in the popup and broadens the difficulty filter");
        QTest::keyClick(window, Qt::Key_Return);
    }
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::qWait(200);

    auto* result = row(1);
    auto* badge = result ? libraryItem(result, "chartLibraryDifficultyBadge", "difficultyId", 6) : nullptr;
    if (!badge) {
        check(false, "Re:MASTER badge remains accessible in the filtered row");
        return;
    }
    click(badge);
    check(host.document.currentFilePath() == paths[1] && host.document.currentDifficultyId() == 6,
        "clicking a badge opens its exact difficulty");
    host.document.closeDocument();
    badge->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(window, Qt::Key_Return);
    check(host.document.currentFilePath() == paths[1] && host.document.currentDifficultyId() == 6,
        "a focused difficulty badge also opens by keyboard");
    host.document.closeDocument();

    const auto original = get(paths[1]);
    model.openBuffer(paths[1]);
    auto* draft = qobject_cast<LibraryDocument*>(model.activeSession());
    check(draft != nullptr, "the result has a separate source draft");
    if (draft) {
        draft->setText(draft->text() + QStringLiteral("|| unsaved source draft\n"));
        click(badge);
        check(draft->dirty() && get(paths[1]) == original && host.document.currentFilePath().isEmpty(),
            "badge navigation respects the unsaved source draft");
        draft->undo();
    }

    click(batch);
    QTest::qWait(30);
    click(badge);
    check(model.selectedCount() == 1 && host.document.currentFilePath().isEmpty(),
        "a badge click in batch mode selects the row without opening the editor");
}

void folderAndCurrentChart(const QString& base)
{
    clearRecovery();
    const QDir folder(QDir(base).filePath("folder-library"));
    const QString native = folder.filePath("Untitled/maidata.txt");
    const QString external = QDir(base).filePath("external-song/alternate.simai");
    const QByteArray original = "&title=Current\n&lv_5=13.7\n&inote_5=(172){4}1,2,E\n";
    check(put(native, "&inote_5=(120){4}3,E\n") && put(external, original)
        && put(QFileInfo(external).dir().filePath("track.mp3"), "fixture audio"),
        "standalone and folder-native fixtures created");
    Host host;
    auto& model = *host.library;
    auto& editor = host.document;
    QString confirmation;
    QObject::connect(&host.requests, &miacode::UiRequestService::noticeRequested, &host.requests,
        [&](const QString& id, const QVariantMap&) { confirmation = id; });
    check(editor.openFile(QUrl::fromLocalFile(external)) && model.currentChartPath() == external
        && model.rootPath().isEmpty(), "opening a chart does not require or create a library");
    model.prepareMetadataCleanup(external);
    check(settled(model) && model.proposalCount() == 1 && get(external) == original,
        "current chart can preview a batch directly without any indexed rows");
    model.applyPrepared();
    editor.setChartText("(172){4}8,E");
    host.requests.submitNoticeResult(confirmation, true);
    check(editor.dirty() && editor.chartText().contains("8,E") && get(external) == original,
        "edits made after preview are protected at batch commit");
    editor.discardChanges();
    model.applyPrepared();
    host.requests.submitNoticeResult(confirmation, true);
    check(get(external).contains("&wholebpm=172") && editor.currentDifficultyLevel() == "13+"
        && !editor.dirty() && editor.currentFilePath() == external && model.canUndoBatch(),
        "batch commit updates both the open chart and its clean save point");
    model.undoBatch();
    check(get(external) == original && editor.currentDifficultyLevel() == "13.7" && !editor.dirty(),
        "batch undo restores exact bytes and updates the active editor without a library");
    QString picker;
    QObject::connect(&host.requests, &miacode::UiRequestService::fileRequested, &host.requests,
        [&](const QString& id, const QVariantMap&) { picker = id; });
    const QDir output(QDir(base).filePath("current-zip"));
    check(QDir().mkpath(output.path()), "prepare current chart ZIP output");
    QVariantMap currentOptions;
    QObject::connect(&model, &ChartLibraryModel::zipOptionsPrepared, &model,
        [&](const QString& path, const QVariantMap& options) { if (path == external) currentOptions = options; });
    model.prepareZipOptions(external, false);
    check(settled(model) && !currentOptions.isEmpty() && !currentOptions.value("hasPv").toBool(),
        "current chart without a library checks its own media");
    model.chooseSelectedZipOutput({}, external);
    host.requests.submitFileResult(picker, QUrl::fromLocalFile(output.path()));
    check(settled(model) && output.entryList({"*.zip"}, QDir::Files).size() == 1,
        "the current chart exports a ZIP without a library or selection");
    check(model.setRoot(folder.path()) && settled(model) && model.totalCount() == 1
        && model.data(model.index(0), ChartLibraryModel::TitleRole).toString() == "Untitled"
        && folder.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot) == QStringList{"Untitled"}
        && !QFileInfo::exists(files::librarySettingsFile(folder.path())),
        "native root lists an untitled chart by directory name and scanning creates no catalog");
    model.selectPath(native, true);
    QVariantMap queued;
    QObject::connect(&model, &ChartLibraryModel::renderQueuePrepared, &model,
        [&](const QVariantMap& charts) { queued = charts; });
    model.queueSelectedForRender({4, 5}, external);
    check(settled(model) && queued.size() == 1 && queued.value(external).toList() == QVariantList{5}
        && model.selectedCount() == 1, "current chart action ignores an unrelated library selection");
    model.prepareMetadataCleanup(external);
    check(settled(model) && model.proposalCount() == 1, "external chart remains a batch target with another library open");
    check(editor.openAdditionalSong(native), "park the target while its preview is pending");
    model.applyPrepared();
    host.requests.submitNoticeResult(confirmation, true);
    check(settled(model) && editor.currentFilePath() == native && editor.activateSongTab(0)
        && editor.currentFilePath() == external && editor.currentDifficultyLevel() == "13+",
        "committing a pending batch updates a parked chart without switching the active song");
    editor.setChartText("(172){4}7,E");
    check(editor.saveWholeDocument() && get(external).contains("7,E"),
        "the resumed editor can save against the new disk digest");
    model.undoBatch();
    check(get(external).contains("7,E"), "batch undo preserves edits saved since the transaction");

    model.openBuffer(native);
    auto* buffer = qobject_cast<LibraryDocument*>(model.activeSession());
    model.prepareMetadataCleanup();
    check(settled(model) && model.proposalCount() == 1, "a selected chart may be open in both a parked tab and a source session");
    model.applyPrepared();
    host.requests.submitNoticeResult(confirmation, true);
    check(settled(model) && buffer && !buffer->dirty() && buffer->text().contains("&wholebpm=120")
        && editor.currentFilePath() == external && get(native).contains("&wholebpm=120"),
        "the batch updates the clean source session and leaves unrelated editor tabs active");
    model.undoBatch();
    check(settled(model) && buffer && !buffer->dirty() && !buffer->text().contains("&wholebpm"),
        "undo updates the open source session's save point");

    const QByteArray settings = R"({"folders":{"Untitled":{"pack":"Legacy"}},"hidden":[]})";
    const auto legacy = folder.filePath(".better-library.json");
    check(put(legacy, settings) && files::librarySongs(folder.path()).first().pack == "Legacy",
        "folder libraries retain their existing Better pack assignments");
    check(files::registerSong(folder.path(), native, "Updated") && get(legacy) == settings
        && files::librarySongs(folder.path()).first().pack == "Updated",
        "changing a legacy assignment saves the override in the isolated runtime");
}

void batchLibraryActions(const QString& base)
{
    clearRecovery();
    QString error;
    const QString root = createFixtureLibrary(base, &error);
    QDir library(root);
    const QString two = library.filePath("tracks/two/alternate.simai");
    const QString three = library.filePath("tracks/three/maidata.txt");
    const QString ten = library.filePath("tracks/ten/maidata.txt");
    const QString twenty = library.filePath("tracks/twenty/maidata.txt");
    check(put(two, "&title=Song 2\n&artist=Beta\n&version=GreeN PLUS\n&genre=maimai\n"
        "&lv_5=13+\n&des_5=Beta\n&inote_5=(160){4}1,E\n")
        && put(three, "&title=Song 3\n&artist=Alpha\n&version=Custom\n&wholebpm=190\n"
            "&lv_4=13+\n&level_constant_4=15.1\n&des_4=Alpha\n&inote_4=(90){4}2,E\n"
            "&lv_5=13\n&des_5=Wrong designer\n&inote_5=(90){4}3,E\n")
        && put(ten, "&title=Song 10\n&artist=Gamma\n&version=maimai DX PRiSM\n&genre=maimai\n"
            "&lv_4=13?\n&des_4=Gamma\n&inote_4=(140){4}4,E\n")
        && put(twenty, "&title=Song 20\n&des=Default designer\n"
            "&lv_3=12.9\n&level_constant_3=12.8\n&inote_3=(172){4}2,E\n"
            "&lv_4=13.6\n&inote_4=(172){4}1,E\n"
            "&level_constant_5=13.9\n&inote_5=(172){4}A1,E\n"
            "&lv_6=14+\n&level_constant_6=14.5\n&inote_6=(172){4}3,E\n"
            "&lv_7=13?\n&level_constant_7=13.8\n&inote_7=(172){4}4,E\n")
        && put(QFileInfo(two).dir().filePath("track.mp3"), "audio")
        && put(QFileInfo(two).dir().filePath("pv.mp4"), "video")
        && put(QFileInfo(ten).dir().filePath("track.mp3"), "audio"), "batch action fixtures created");
    for (const auto& path : {two, three, ten, twenty})
        check(files::registerSong(root, path, "Batch"), "batch fixture registered");

    Host host;
    auto& model = *host.library;
    check(model.setRoot(root) && settled(model) && model.rowCount() == 4, "batch action fixtures indexed");
    const auto order = [&model] {
        QStringList paths;
        for (int i = 0; i < model.rowCount(); ++i) paths.append(model.pathAt(i));
        return paths;
    };
    check(order() == QStringList{two, three, ten, twenty}, "title sort uses natural digit order");
    model.setDifficultyMask((1 << 3) | (1 << 5));
    check(order() == QStringList{two, three, twenty}, "multiple difficulty filters match any selected slot");
    model.setQuery("Beta");
    check(order() == QStringList{two}, "difficulty filter combines with metadata search");
    model.setQuery({});
    model.openInEditor(twenty);
    check(host.document.currentDifficultyId() == 3, "filtered library opens the first matching difficulty");
    host.document.closeDocument();
    model.setQuery({});
    model.setDifficultyMask(1 << 2);
    check(model.rowCount() == 0, "unmatched difficulty hides all songs");
    model.setDifficultyMask(0);
    check(order() == QStringList{two, three, ten, twenty}, "clearing difficulty restores every song");
    model.setSortColumn(ChartLibraryModel::SortVersion);
    check(order() == QStringList{two, ten, three, twenty}, "ascending version order puts custom releases after official versions");
    model.setSortDescending(true);
    check(order() == QStringList{three, ten, two, twenty}, "descending treats custom versions as newest and keeps missing versions last");
    model.setSortDescending(false);
    model.setSortColumn(ChartLibraryModel::SortConstant);
    check(order() == QStringList{ten, two, twenty, three},
        "highest constant uses 13? as 13.0 and 13+ as 13.6 when explicit constants are missing");
    model.setSortColumn(ChartLibraryModel::SortDesigner);
    check(order().value(0) == three, "designer is selected using the highest chart constant, including lower slots");
    model.setSortColumn(ChartLibraryModel::SortBpm);
    check(order() == QStringList{ten, two, twenty, three}, "BPM sort prefers explicit track BPM and falls back to chart BPM");
    model.setGenre(model.uncategorized());
    check(order() == QStringList{twenty, three}, "uncategorized filter selects songs without a genre");
    model.setGenre({});
    check(model.genreSuggestions().contains("maimai") && model.versionSuggestions().contains("PRiSM")
        && !model.versionCategorySuggestions().contains("CiRCLE PLUS"), "official versions and custom library groups have separate suggestions");

    model.setSortColumn(ChartLibraryModel::SortTitle);
    model.toggleBatchRow(two, false);
    model.toggleBatchRow(ten, true);
    check(model.selectedCount() == 3, "Shift selection includes the anchor and intervening visible rows");
    QVariantMap queued;
    QObject::connect(&model, &ChartLibraryModel::renderQueuePrepared, &model,
        [&](const QVariantMap& charts) { queued = charts; });
    model.queueSelectedForRender({4, 5});
    check(settled(model) && queued.size() == 2 && queued.value(two).toList() == QVariantList{5}
        && queued.value(ten).toList() == QVariantList{4}, "render queue uses exact chart paths and skips missing audio and difficulties");
    model.selectVisible(false);
    model.selectPath(twenty, true);
    QString requestId;
    QObject::connect(&host.requests, &miacode::UiRequestService::noticeRequested, &host.requests,
        [&](const QString& id, const QVariantMap&) { requestId = id; });
    const auto beforeCleanup = get(twenty);
    model.prepareMetadataCleanup();
    check(settled(model) && model.proposals().size() == 1 && get(twenty) == beforeCleanup,
        "metadata cleanup stages every correction in one proposal without modifying the chart");
    model.applyPrepared();
    check(!requestId.isEmpty(), "applying metadata cleanup requests confirmation once");
    host.requests.submitNoticeResult(requestId, true);
    check(settled(model), "applied metadata cleanup refreshes the library");
    const auto cleaned = get(twenty);
    check(cleaned.contains("&wholebpm=172"), "batch BPM comes from the first chart tempo");
    check(cleaned.contains("&version=FESTiVAL"), "batch version detects the newest required chart syntax");
    check(cleaned.contains("&level_constant_4=13.6") && cleaned.contains("&lv_4=13+"),
        "batch decimal migration moves the value and derives a display level");
    check(cleaned.contains("&lv_5=13+") && cleaned.contains("&inote_5=(172){4}A1,E"),
        "batch cleanup fills a missing grade and preserves the chart body");
    check(cleaned.contains("&lv_6=14+\n&level_constant_6=14.5\n"), "batch cleanup preserves a hand-entered plus grade");
    check(cleaned.contains("&lv_7=13?\n&level_constant_7=13.8\n"), "batch cleanup preserves a hand-entered banquet grade");
    check(cleaned.contains("&lv_3=12.9\n&level_constant_3=12.8\n"), "batch cleanup preserves both conflicting decimal values");
    model.undoBatch();
    check(settled(model) && get(twenty) == beforeCleanup, "one undo restores every automatic metadata correction");

    const QDir output(library.filePath("exported"));
    check(put(output.filePath("Song 20.zip"), "previous ZIP"), "ZIP naming collision fixture created");
    QString picker;
    QObject::connect(&host.requests, &miacode::UiRequestService::fileRequested, &host.requests,
        [&](const QString& id, const QVariantMap&) { picker = id; });
    files::saveChartZipOptions({{"withoutPvCopy", true}, {"compressVideo", true}, {"basicMetadata", false}}, true);
    model.chooseSelectedZipOutput({{"basicMetadata", true}});
    host.requests.submitFileResult(picker, {});
    check(!files::chartZipOptions(false, true).value("basicMetadata").toBool(),
        "canceling the ZIP directory picker does not save changes");
    model.chooseSelectedZipOutput({{"withoutPvCopy", false}, {"compressVideo", false}, {"basicMetadata", true}});
    host.requests.submitFileResult(picker, QUrl::fromLocalFile(output.path()));
    const bool zipped = settled(model);
    const auto archive = output.filePath("Song 20 (2).zip");
    mz_zip_archive zip{};
    const bool opened = zipped && mz_zip_reader_init_file(&zip, archive.toUtf8().constData(), 0);
    QByteArray contents;
    if (opened) {
        size_t size = 0;
        void* data = mz_zip_reader_extract_file_to_heap(&zip, "maidata.txt", &size, 0);
        contents = QByteArray(static_cast<const char*>(data), qsizetype(size));
        mz_free(data);
        mz_zip_reader_end(&zip);
    }
    check(opened && SimaiDocument::fromText(QString::fromUtf8(contents)).difficultyIds() == QVector<int>{3, 4, 5, 6, 7}
        && get(output.filePath("Song 20.zip")) == "previous ZIP"
        && !QFile::exists(output.filePath("Song 20 (2)_noPV.zip")),
        "batch ZIP includes every difficulty and skips the companion for a song without PV");
    const auto restored = files::chartZipOptions(false, true);
    check(restored.value("basicMetadata").toBool() && restored.value("withoutPvCopy").toBool()
        && restored.value("compressVideo").toBool(), "PV-less batch only saves applicable settings");
    model.selectPath(two, true);
    QVariantMap mixed;
    QObject::connect(&model, &ChartLibraryModel::zipOptionsPrepared, &model,
        [&](const QString&, const QVariantMap& options) { mixed = options; });
    model.prepareZipOptions({}, false);
    check(settled(model) && mixed.value("hasPv").toBool() && mixed.value("withoutPvCopy").toBool(),
        "mixed selection enables PV settings");
    const QDir mixedOutput(QDir(base).filePath("mixed-zip"));
    check(QDir().mkpath(mixedOutput.path()), "prepare mixed ZIP output");
    model.chooseSelectedZipOutput({{"withoutPvCopy", true}, {"compressVideo", false}});
    host.requests.submitFileResult(picker, QUrl::fromLocalFile(mixedOutput.path()));
    check(settled(model) && mixedOutput.entryList({"*.zip"}, QDir::Files).size() == 3
        && QFile::exists(mixedOutput.filePath("Song 2_noPV.zip"))
        && !QFile::exists(mixedOutput.filePath("Song 20_noPV.zip"))
        && !files::chartZipOptions(false, true).value("compressVideo").toBool(),
        "mixed batch exports a companion only for the PV song and persists the revised choice");

    const auto bulkPath = [&](int index) {
        return library.filePath(QStringLiteral("bulk%1/maidata.txt").arg(index));
    };
    for (int index = 0; index < 125; ++index) {
        QByteArray bytes = "&title=Bulk " + QByteArray::number(index) + "\n";
        if (index == 0) bytes += "&bpm=155.5\n&metadata={\"version\":\"Pri+\"}\n";
        if (index == 1) bytes += "&inote_4=(180){4}1,E\n";
        bytes += "&inote_5=|| example (999)\n(144){4}1,E\n";
        check(put(bulkPath(index), bytes), "large batch song folder created");
    }
    model.refresh();
    check(settled(model), "large batch indexed");
    model.selectVisible(false);
    model.setQuery("Bulk");
    model.selectVisible(true);
    model.prepareMetadataCleanup();
    check(settled(model) && model.proposalCount() == 125, "all 125 selected charts have a single batch preview");
    requestId.clear();
    model.applyPrepared();
    host.requests.submitNoticeResult(requestId, true);
    const bool applied = settled(model) && model.canUndoBatch();
    if (!applied) QTextStream(stderr) << model.status() << Qt::endl;
    check(applied && get(bulkPath(0)).contains("&wholebpm=155.5\n")
        && get(bulkPath(0)).contains("&version=PRiSM PLUS\n"), "declared metadata takes precedence");
    check(!get(bulkPath(1)).contains("&wholebpm=") && get(bulkPath(124)).contains("&wholebpm=144\n"),
        "conflicting tempos stay unset and commented BPM examples are ignored");
    model.undoBatch();
    const bool undone = settled(model);
    if (model.canUndoBatch()) QTextStream(stderr) << model.status() << Qt::endl;
    check(undone && !get(bulkPath(0)).contains("&version=") && !get(bulkPath(124)).contains("&wholebpm="),
        "one undo restores the large batch");
}

void nestedLibrary(const QString& base)
{
    clearRecovery();
    const QDir root(QDir(base).filePath("nested-library"));
    const auto first = root.filePath("谱面/42/One/Twin!/maidata.txt");
    const auto second = root.filePath("谱面/42/Two/Twin!/maidata.txt");
    const auto silent = root.filePath("谱面/42/Three/Twin!/maidata.txt");
    const auto track = [](const QString& path) { return QFileInfo(path).dir().filePath("track.mp3"); };
    const auto shallow = root.filePath("Shallow/maidata.txt");
    const auto original = chart("Twin!");
    check(put(first, original) && put(second, original) && put(silent, original)
        && put(track(first), "first") && put(track(second), "second")
        && put(root.filePath("谱面/42/Three/track.mp3"), "wrong parent")
        && put(shallow, "&inote_5=(120){4}1,E\n")
        && put(root.filePath("Shallow/child/maidata.txt"), original)
        && put(root.filePath("a/b/c/d/e/maidata.txt"), original),
        "synthetic library has identical titles, matching IDs and independent media");
    for (const auto& folder : {"autosave", "AutoSave", ".autosave", ".hidden", "Cache", "node_modules", ".edits"})
        check(put(root.filePath(QStringLiteral("ignored/%1/Song/maidata.txt").arg(folder)), original),
            "excluded folder fixture created");
    const auto outside = QDir(base).filePath("outside-nested");
    check(put(QDir(outside).filePath("maidata.txt"), original), "link target is outside the selected folder");
    const auto link = root.filePath("linked");
#ifdef Q_OS_WIN
    const auto system = root.filePath("system");
    const auto hidden = root.filePath("hidden");
    check(put(QDir(system).filePath("maidata.txt"), original)
        && put(QDir(hidden).filePath("maidata.txt"), original)
        && SetFileAttributesW(reinterpret_cast<LPCWSTR>(system.utf16()), FILE_ATTRIBUTE_SYSTEM)
        && SetFileAttributesW(reinterpret_cast<LPCWSTR>(hidden.utf16()), FILE_ATTRIBUTE_HIDDEN),
        "system and hidden directory attributes set");
    QProcess junction;
    junction.setWorkingDirectory(root.path());
    junction.start("cmd.exe", {"/d", "/c", "mklink", "/J", "linked", "..\\outside-nested"});
    check(junction.waitForFinished() && junction.exitCode() == 0 && QFileInfo(link).isJunction(),
        "synthetic junction created");
#else
    check(QFile::link(outside, link), "synthetic directory symlink created");
#endif
    files::LibraryIndex snapshot;
    const auto rows = files::librarySongs(root.path(), nullptr, false, nullptr, {}, nullptr, &snapshot);
    check(rows.size() == 4 && snapshot.sourceByPath.contains(shallow)
        && snapshot.sourceByPath.contains(first) && snapshot.sourceByPath.contains(second)
        && snapshot.sourceByPath.contains(silent) && !snapshot.watchDirectories.contains(link)
        && !snapshot.watchDirectories.contains(root.filePath("Shallow/child"))
        && !snapshot.watchDirectories.contains(root.filePath("a/b/c/d/e")),
        "depth four is inclusive, links and caches are skipped, and song branches stop immediately");
    const auto selectedSong = files::librarySongs(QFileInfo(shallow).absolutePath());
    check(selectedSong.size() == 1 && selectedSong.first().path == shallow,
        "the selected folder itself is depth zero");
    std::atomic_bool stop{true};
    check(files::librarySongs(root.path(), nullptr, false, &stop, {}, nullptr, &snapshot).isEmpty()
        && snapshot.rows.size() == 4, "pre-canceled scan preserves the previous snapshot");
    stop = false;
    check(files::librarySongs(root.path(), nullptr, false, &stop, [&](int) { stop = true; }).isEmpty()
        && stop.load(), "cancel during resolution never publishes partial rows");

    Host host;
    auto& model = *host.library;
    check(model.setRoot(root.path()) && settled(model) && model.totalCount() == 4
        && model.reusedChartCount() == 0 && !QFileInfo::exists(files::librarySettingsFile(root.path())),
        "initial nested browse creates no catalog");
    const auto audio = [&](const QString& path) { return model.songDetails(path).value("track").toUrl().toLocalFile(); };
    check(model.songDetails(first).value("songId") == "42" && model.songDetails(second).value("songId") == "42"
        && audio(first) == track(first) && audio(second) == track(second) && audio(silent).isEmpty(),
        "same-ID versions use only their own track and never borrow from a parent or sibling");
    model.refresh();
    check(settled(model) && model.reusedChartCount() == 4, "unchanged nested refresh reuses every parsed entry");
    check(files::registerSong(root.path(), first, "First", false, &snapshot)
        && !files::unlinkSongs(root.path(), {second}, &snapshot),
        "catalog mutations reject a stale scan after another assignment");
    model.refresh();
    check(settled(model) && model.songDetails(first).value("pack") == "First"
        && model.songDetails(second).value("pack") != "First", "pack assignments are scoped by full path");
    model.selectPath(second, true);
    model.removeSelectedSongs();
    check(settled(model) && !model.hasSong(second) && model.hasSong(first)
        && get(second) == original && get(track(second)) == "second", "unlink hides only one version and preserves files");
    const auto settings = QJsonDocument::fromJson(get(files::librarySettingsFile(root.path()))).object();
    check(settings.value("folders").toObject().contains("谱面/42/One/Twin!")
        && settings.value("hidden").toArray().contains(root.relativeFilePath(second))
        && files::librarySongs(root.path()).size() == 3, "full relative keys persist on disk and survive a fresh scan");
    check(files::registerSong(root.path(), second, "Second"), "hidden nested source can be restored");
    model.refresh();
    model.cancel();
    check(settled(model) && model.totalCount() == 3 && !model.hasSong(second),
        "canceled rescan retains the last complete visible index");
    model.refresh();
    check(settled(model) && model.totalCount() == 4 && model.songDetails(second).value("pack") == "Second",
        "explicit refresh restores the re-registered version");
    const QDir output(QDir(base).filePath("nested-export"));
    QString exportError;
    const std::atomic_bool running{false};
    check(QDir().mkpath(output.path()), "synthetic export destination created");
    const auto exported = files::exportLibrary(root.path(), output.path(), running, {}, &exportError);
    QSet<QByteArray> tracks;
    if (!exported.isEmpty()) {
        for (const auto& song : files::librarySongs(exported)) {
            if (get(song.path) == original) tracks.insert(get(track(song.path)));
        }
    }
    check(!exported.isEmpty() && tracks == QSet<QByteArray>{"first", "second", ""},
        "same-title and same-ID exports retain separate chart and audio folders");
    check(put(second, chart("Changed version")), "one nested chart changes");
    model.refresh();
    check(settled(model) && model.reusedChartCount() == 3 && model.songDetails(second).value("fields").toMap().value("title") == "Changed version"
        && get(first) == original && get(track(first)) == "first", "refresh reparses only the changed version");
    const QDir incoming(QDir(base).filePath("nested-import"));
    check(put(incoming.filePath("a/b/c/d/e/alternate.simai"), chart("Deep import")),
        "import fixture is deeper than the ordinary browse limit");
    model.importFolders({incoming.path()});
    check(settled(model) && model.totalCount() == 5 && model.songDetails(first).value("songId") == "42"
        && model.songDetails(second).value("songId") == "42" && audio(first) == track(first)
        && audio(second) == track(second), "recursive import remains independent and preserves same-ID versions");
    check(model.deleteCollection("First", "First") && settled(model) && !model.hasSong(first)
        && model.hasSong(second) && get(first) == original && get(track(first)) == "first",
        "removing a nested pack never deletes an unowned version or hides its siblings");
}

void nestedBenchmark(const QString& base)
{
    clearRecovery();
    constexpr int count = 2100;
    const QDir root(QDir(base).filePath("nested-benchmark"));
    QString last;
    for (int i = 1; i <= count; ++i) {
        last = root.filePath(QStringLiteral("谱面/%1/Generation/Song/maidata.txt").arg(i));
        if (!put(last, chart(QStringLiteral("Generated %1").arg(i)))
            || !put(QFileInfo(last).dir().filePath("track.mp3"), "synthetic")) {
            check(false, "nested performance fixtures created");
            return;
        }
    }
    Host host;
    auto& model = *host.library;
    QElapsedTimer timer;
    timer.start();
    check(model.setRoot(root.path()) && settled(model, 120000) && model.totalCount() == count
        && model.reusedChartCount() == 0, "nested benchmark initial scan");
    const auto initial = timer.restart();
    model.refresh();
    check(settled(model, 120000) && model.totalCount() == count && model.reusedChartCount() == count,
        "nested benchmark cached scan reparses no charts");
    const auto cached = timer.restart();
    model.refresh();
    QTimer::singleShot(5, &model, &ChartLibraryModel::cancel);
    check(settled(model, 10000) && model.totalCount() == count, "cancel large nested scan without losing entries");
    const auto canceled = timer.elapsed();
    QTextStream(stdout) << "NESTED_BENCHMARK " << QJsonDocument(QJsonObject{{"files", count},
        {"initial_scan_ms", initial}, {"cached_refresh_ms", cached}, {"cancel_ms", canceled},
        {"reused_charts", model.reusedChartCount()}}).toJson(QJsonDocument::Compact) << Qt::endl;
    model.songDetails(last);
    check(put(last, chart("Active watch updated")) && QTest::qWaitFor([&] {
        if (model.busy()) return false;
        const auto row = model.rowForPath(last);
        return row >= 0 && model.data(model.index(row), ChartLibraryModel::TitleRole).toString() == "Active watch updated";
    }, 30000), "an active song beyond the file watch cap still refreshes automatically");
}

void benchmark(const QString& base)
{
    for (const int count : {1000, 10000}) {
        clearRecovery();
        const QString parent = QDir(base).filePath(QStringLiteral("benchmark_%1").arg(count));
        QDir().mkpath(parent);
        QString error;
        const QString root = createFixtureLibrary(parent, &error);
    // A pre-bundle library remains readable until its first catalog mutation.
    QFile::remove(files::librarySettingsFile(root));
    put(QDir(root).filePath("miacode-library.json"),R"({"format":"BetterMiacode.ChartLibrary","version":1})");

        check(!root.isEmpty(), "managed test library created");
        QElapsedTimer creation; creation.start();
        bool created = true;
        for (int i = 0; i < count; ++i)
            created = put(QDir(root).filePath(QStringLiteral("packs/Test/maidata_%1.txt").arg(i)), chart(QStringLiteral("Generated %1").arg(i))) && created;
        check(created, "performance fixtures contain generated charts only");
        const auto createMs = creation.elapsed();
        Host host;
        QElapsedTimer timer; timer.start();
        check(host.library->setRoot(root) && settled(*host.library, 120000) && host.library->totalCount() == count,
            "performance index count matches the synthetic directory");
        const auto initialMs = timer.restart();
        host.library->refresh(); check(settled(*host.library, 120000), "incremental performance refresh completes");
        const auto refreshMs = timer.restart();
        host.library->setQuery(QStringLiteral("Generated 987"));
        const auto filterMs = timer.elapsed();
        QTextStream(stdout) << "BENCHMARK " << QJsonDocument(QJsonObject{{"files",count},{"create_ms",createMs},
            {"initial_scan_ms",initialMs},{"cached_refresh_ms",refreshMs},{"filter_ms",filterMs}}).toJson(QJsonDocument::Compact) << Qt::endl;
    }
    clearRecovery();
}
}

int main(int argc, char** argv)
{
    qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    QGuiApplication app(argc, argv);
    QTranslator english;
    if (english.load(QStringLiteral(MIACODE_TEST_OUTPUT_ROOT "/en_US.qm"))) app.installTranslator(&english);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    QTemporaryDir fixtures(QStringLiteral(MIACODE_TEST_OUTPUT_ROOT "/chart-library-spec-XXXXXX"));
    if (!fixtures.isValid()) return 2;
    const QString runtime = fixtures.filePath("runtime");
    if (!QDir().mkpath(runtime)
        || !put(fixtures.filePath("StickingPackage.marker"), "MiaCodeSticking portable package v1")
        || !put(fixtures.filePath("app/MiaCode.exe"), "fixture")) return 2;
    qputenv("MIACODE_HAND_ORDER_RUNTIME_ROOT", runtime.toUtf8());
    QString runtimeError;
    if (!miacode::runtime_paths::initializeFromEnvironment(&runtimeError)
        || !miacode::runtime_paths::configureProcessEnvironment(&runtimeError)) {
        QTextStream(stderr) << runtimeError << Qt::endl;
        return 2;
    }
    auto preferences = PreferenceDocument::loadPreferencesObject();
    preferences.insert("ui", QJsonObject{{"auto_normalize_enabled",false}});
    PreferenceDocument::savePreferencesObject(preferences);
    if (app.arguments().contains("--zip-media")) {
        zipMediaOptions(fixtures.path());
        return failures ? 1 : 0;
    }
    if (app.arguments().contains("--hand-order-zip")) {
        handOrderZip(fixtures.path());
        return failures ? 1 : 0;
    }
    nestedLibrary(fixtures.path());
    if (app.arguments().contains("--performance")) nestedBenchmark(fixtures.path());
    if (app.arguments().contains("--nested-library")) return failures ? 1 : 0;
    clearRecovery();
    independentSongTabs(fixtures.path());
    encodingAndNormalization(fixtures.path());
    zipPreferences();
    zipExportOptions(fixtures.path());
    handOrderZip(fixtures.path());
    fileTransactions(fixtures.path());
    importPacks(fixtures.path());
    smartImport(fixtures.path());
    collectionLifecycle(fixtures.path());
    songManager(fixtures.path());
    indexAndBuffers(fixtures.path());
    folderAndCurrentChart(fixtures.path());
    batchLibraryActions(fixtures.path());
    QTranslator labels;
    if (labels.load(QStringLiteral(MIACODE_TEST_OUTPUT_ROOT "/zh_CN.qm"))) app.installTranslator(&labels);
    libraryListInteractions(fixtures.path());
    app.removeTranslator(&labels);
    recovery(fixtures.path());
    if (app.arguments().contains(QStringLiteral("--performance"))) benchmark(fixtures.path());
    QTextStream(stdout) << (failures ? "FAILED" : "ALL PASS") << " chart library specs: " << failures << " failures" << Qt::endl;
    return failures ? 1 : 0;
}
