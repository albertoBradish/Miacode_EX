#include "app/ui/export/ExportSession.h"
#include "app/runtime/document/WorkspacePageOwnership.h"
#include "app/ui/preview/PreviewSettingsModel.h"
#include "app/ui/media/MediaToolsModel.h"
#include "app/ui/dialogs/NativeFolderPicker.h"
#include "app/services/JobProgressService.h"
#include "app/services/PreferenceDocument.h"
#include "app/services/PreviewAppearanceState.h"
#include "app/services/ShellNotifications.h"
#include "app/services/UiRequestService.h"
#include "app/services/VideoExportPreferences.h"
#include "common/RuntimePaths.h"
#include "core/chart/document/SimaiDocument.h"
#include "export/video_export/VideoExportSettings.h"
#include "export/video_export/EncoderProbeCache.h"
#include "tools/ui/FakePreviewBackend.h"
#include <QFile>
#include <QJsonDocument>

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QTranslator>
#include <QtTest/QTest>

#include <functional>
#include <memory>

namespace {
class Engine final : public miacode::ExportEngine {
public:
    VideoExportTask task;
    VideoExportTask launchedTask;
    int launchedDifficulty = 0;
    miacode::preview_video::PreviewEffects sharedEffects;
    miacode::preview_video::PreviewEffects auditionEffects;
    bool launchSucceeds = false;
    bool batchLaunchSucceeds = false;
    BatchResult batchResult;
    int seeds = 0;
    std::function<void()> onStartAudition;
    VideoExportTask buildSeedTask(int, bool) override { ++seeds; return task; }
    QList<int> difficultyIds() const override { return {4, 5}; }
    QString difficultyChartText(int) const override { return QStringLiteral("(120){4}1,2,E"); }
    int lastOpenedDifficultyId() const override { return 5; }
    void applySharedTaskSettings(const VideoExportTask& requested) override { sharedEffects = requested.effects; }
    bool startAudition(int, const VideoExportTask& requested) override
    {
        auditionEffects = requested.effects;
        if (!onStartAudition) return false;
        onStartAudition();
        return true;
    }
    void clearAudition() override {}
    void stopAudition() override {}
    void setAuditionClockCountEnabled(int, bool) override {}
    bool launchVideoExport(const VideoExportTask& requested, int difficulty, QString*) override
    {
        launchedDifficulty = difficulty;
        launchedTask = requested;
        return launchSucceeds;
    }
    bool launchBatchExport(const VideoExportTask& requested, const QStringList&, const QList<int>&,
                          const QString&, BatchResult* result, const BatchCallbacks&, QString*) override
    {
        launchedTask = requested;
        *result = batchResult;
        return batchLaunchSucceeds;
    }
    void cancelVideoExport() override {}
    MuriRenderOptions muriRenderOptions() const override { return {}; }
    double currentAudioClockSecond() const override { return 0; }
    void refreshIntroState() override {}
    void setIntroAuditionPlaying(bool) override {}
    bool introAuditionPlaying() const override { return false; }
};
}

// Legacy picker history is confined to the marked Sticking runtime. Preserve
// that isolated test store; never read or alter the standard app registry.
class LegacyBatchHistoryGuard
{
public:
    LegacyBatchHistoryGuard()
    {
        for (const QString& key : keys()) {
            if (store_.contains(key)) saved_.insert(key, store_.value(key));
            store_.remove(key);
        }
    }
    ~LegacyBatchHistoryGuard()
    {
        for (const QString& key : keys()) {
            if (saved_.contains(key)) store_.setValue(key, saved_.value(key));
            else store_.remove(key);
        }
        store_.sync();
    }
    QString value(const QString& key) { store_.sync(); return store_.value(key).toString(); }
    void setValue(const QString& key, const QString& value) { store_.setValue(key, value); store_.sync(); }

private:
    static QStringList keys()
    {
        return {QStringLiteral("batch_video_export_dialog/last_chart_directory"),
                QStringLiteral("batch_video_export_dialog/last_output_directory")};
    }
    QSettings store_{miacode::runtime_paths::configFile("export-session.ini"), QSettings::IniFormat};
    QHash<QString, QVariant> saved_;
};

int main(int argc, char** argv)
{
    const bool native = argc > 1 && QByteArray(argv[1]) == "--native";
    if (!native) qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QGuiApplication app(argc, argv);
    app.setApplicationName(native ? QStringLiteral("MiaCodeNativeFolderPickerSpec")
                                  : QStringLiteral("MiaCodeExportFilePickerSpec"));
    QTranslator translator;
    if (translator.load(QStringLiteral(":/i18n/zh_CN.qm"))) app.installTranslator(&translator);
    QTextStream err(stderr);
    bool ok = true;
    const auto expect = [&](bool condition, const char* message) {
        if (!condition) { err << "FAIL: " << message << Qt::endl; ok = false; }
    };
    // These scenarios reset preferences and seed old picker history. Give
    // each invocation its own workspace and product marker beside the spec.
    QTemporaryDir runtimeOwner(QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("sticking-export-picker-XXXXXX")));
    const QDir ownerDir(runtimeOwner.path());
    const QString runtime = ownerDir.filePath(QStringLiteral("runtime/sticking_export_picker"));
    const auto writeFixture = [](const QString& path, const QByteArray& contents) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
    };
    if (!runtimeOwner.isValid() || !ownerDir.mkpath(QStringLiteral("source"))
        || !ownerDir.mkpath(QStringLiteral("fixtures")) || !QDir().mkpath(runtime)
        || !writeFixture(ownerDir.filePath(QStringLiteral("baseline.json")), "{}")
        || !writeFixture(ownerDir.filePath(QStringLiteral("source/AGENTS.md")), "Synthetic test workspace.\n")
        || !writeFixture(QDir(runtime).filePath(QStringLiteral(".sticking-runtime")), "MiaCodeSticking.runtime.v1\n")
        || !qputenv("MIACODE_HAND_ORDER_RUNTIME_ROOT", runtime.toUtf8())) {
        err << "FAIL: could not create the isolated export picker runtime" << Qt::endl;
        return 1;
    }
    QString runtimeError;
    if (!miacode::runtime_paths::initializeFromEnvironment(&runtimeError)
        || !miacode::runtime_paths::configureProcessEnvironment(&runtimeError)) {
        err << "FAIL: " << runtimeError << Qt::endl;
        return 1;
    }
    QTemporaryDir scratch(QDir(miacode::runtime_paths::tempDirectory())
                              .filePath(QStringLiteral("MiaCode picker #XXXXXX")));
    expect(scratch.isValid(), "scratch directory exists");
    QDir parent(scratch.path());
    parent.mkdir(QStringLiteral("Song #1"));
    parent.mkdir(QStringLiteral("中文 Song 2"));
    const QList<QUrl> selected{
        QUrl::fromLocalFile(parent.filePath(QStringLiteral("Song #1"))),
        QUrl::fromLocalFile(parent.filePath(QStringLiteral("中文 Song 2"))),
    };
    const QStringList expected{
        QFileInfo(selected.first().toLocalFile()).canonicalFilePath(),
        QFileInfo(selected.last().toLocalFile()).canonicalFilePath(),
    };
    PreferenceDocument::savePreferencesObject({});
    miacode::app_preferences::saveDialogPreferences({
        {QStringLiteral("last_batch_chart_directory"), scratch.path()},
        {QStringLiteral("unrelated_setting"), 42},
    });

    miacode::UiRequestService requests;
    miacode::UiRequestService::NativeFolderResult finish;
    QPointer<QObject> owner;
    QPointer<QObject> pickerLifetime;
    QUrl startFolder;
    QString pickerTitle;
    int opens = 0;
    requests.setNativeFolderPicker([&](QObject* lifetime, QObject* parentWindow, const QString& title,
                                      const QUrl& folder, auto callback) {
        pickerLifetime = lifetime;
        owner = parentWindow;
        startFolder = folder;
        pickerTitle = title;
        finish = std::move(callback);
        ++opens;
    });
    if (native) miacode::ui::installNativeFolderPicker(requests);
    miacode::ShellNotifications notifications;
    miacode::JobProgressService progress;
    miacode::PreviewAppearanceState appearance;
    miacode::ExportEngine* exportEngine = nullptr;
    miacode::PreviewSurface* preview = nullptr;
    QSignalSpy requested(&requests, &miacode::UiRequestService::fileRequested);
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral(MIACODE_QML_SPEC_IMPORT_ROOT));
    engine.rootContext()->setContextProperty(QStringLiteral("pickerRequests"), &requests);
    QQmlComponent component(&engine);
    component.setData(R"QML(
import QtQuick
import QtQuick.Controls
import MiaCode.UI
ApplicationWindow {
    width: 900; height: 700; visible: true
    title: "MiaCode native folder selection verification"
    UiRequestHost { requests: pickerRequests }
}
)QML", QUrl(QStringLiteral("qrc:/FilePickerSpec.qml")));
    std::unique_ptr<QObject> window(component.create());
    if (!window) { err << component.errorString(); return 1; }
    const auto wait = [&] { QCoreApplication::processEvents(); QTest::qWait(20); };
    if (native) {
        miacode::ui::ExportSession session(notifications, requests, progress, appearance, exportEngine, preview);
        int stage = 0;
        QTimer check;
        check.setInterval(200);
        QObject::connect(&check, &QTimer::timeout, &app, [&] {
            if (requests.pendingFileRequestCount() != 0) return;
            auto actual = session.chartDirectories();
            auto sortedExpected = expected;
            actual.sort();
            sortedExpected.sort();
            expect(actual == sortedExpected, "native picker returns both selected directories");
            if (!ok) { app.exit(1); return; }
            if (stage++ == 0) {
                QTextStream(stdout) << "native selection ok; reopening for cancellation" << Qt::endl;
                session.addChartDirectories();
            } else {
                QTextStream(stdout) << "native selection, remembered location and cancellation ok" << Qt::endl;
                app.exit(0);
            }
        });
        check.start();
        QTimer::singleShot(120000, &app, [&] { app.exit(2); });
        QTextStream(stdout) << "Native fixture: " << scratch.path() << Qt::endl;
        session.addChartDirectories();
        return app.exec();
    }
    {
        miacode::ui::ExportSession session(notifications, requests, progress, appearance, exportEngine, preview);
        session.addChartDirectories();
        wait();
        expect(requested.last().at(1).toMap().value("selectMultiple").toBool(), "batch export requests multiple folders");
        expect(opens == 1 && owner == window.get() && pickerLifetime,
               "the QML shell opens the system picker with the owning window and lifetime");
        expect(startFolder.toLocalFile() == scratch.path(), "native picker receives the persisted location");
        expect(pickerTitle == qtTrId("dialog.batch_export.select_charts"), "native picker receives the translated title");
        finish(selected, {});
        expect(!pickerLifetime && session.chartDirectories() == expected, "all native paths are added and the picker lifetime ends");
        session.addChartDirectories();
        wait();
        expect(startFolder.toLocalFile() == scratch.path(), "reopening starts at the selected folders' parent");
        finish(selected, {});
        expect(session.chartDirectories() == expected, "adding the same folders again does not duplicate jobs");
        session.clearChartDirectories();
        session.addChartDirectories();
        wait();
        finish({}, {});
        expect(session.chartDirectories().isEmpty(), "native cancellation does not add a folder");
    }
    PreferenceDocument::Repository disk(PreferenceDocument::preferencesFilePath());
    const auto stored = disk.snapshot().value("app").toObject().value("video_export").toObject();
    expect(stored.value("last_batch_chart_directory").toString() == scratch.path(), "parent location survives on disk and cancellation");
    expect(stored.value("unrelated_setting").toInt() == 42, "remembering a folder preserves other export settings");
    {
        miacode::ui::ExportSession reopened(notifications, requests, progress, appearance, exportEngine, preview);
        reopened.addChartDirectories();
        wait();
        expect(startFolder.toLocalFile() == scratch.path(), "new export sessions restore the location after clearing the queue");
        finish({}, {});
        auto prefs = miacode::app_preferences::loadDialogPreferences();
        prefs.insert("last_batch_chart_directory", parent.filePath("deleted"));
        miacode::app_preferences::saveDialogPreferences(prefs);
        reopened.addChartDirectories();
        wait();
        expect(QDir(startFolder.toLocalFile()).exists(), "deleted remembered folders fall back to an existing location");
        finish({}, {});
    }
    // Caller policy: exercise real models without opening a platform window.
    miacode::UiRequestService historyRequests;
    QString historyId;
    QVariantMap historyRequest;
    QObject::connect(&historyRequests, &miacode::UiRequestService::fileRequested,
                     [&](const QString& id, const QVariantMap& value) { historyId = id; historyRequest = value; });
    const auto chosen = [&](const QString& name) {
        parent.mkpath(name);
        return parent.filePath(name);
    };
    const QString introSource = chosen("intro-source");
    const QString fontSource = chosen("font-source");
    const QString hudSource = chosen("hud-source");
    const QString pvRoot = chosen("pv-root");
    const auto folder = [&] { return historyRequest.value("startFolder").toUrl().toLocalFile(); };
    Engine seed;
    const QString seedDirectory = chosen("Song #1");
    seed.task.chartPath = QDir(seedDirectory).filePath(QStringLiteral("maidata.txt"));
    seed.task.outputPath = QStringLiteral("test_MAS.mp4");
    miacode::ExportEngine* seedSlot = &seed;
    {
        miacode::ui::ExportSession session(notifications, historyRequests, progress, appearance, seedSlot, preview);
        session.enter(5);
        wait();
        session.setOutputModeIndex(0);
        session.setDuoEnabled(true);
        expect(session.duoEnabled() && session.duoDifficulty() == 4 && session.duoChartPath().isEmpty(),
               "the same document offers the other chart only");
        const QString partnerPath = QDir(seedDirectory).filePath(QStringLiteral("B.txt"));
        const double originalEstimate = session.estimatedSizeBytes();
        QFile partner(partnerPath);
        expect(partner.open(QIODevice::WriteOnly), "partner file is writable");
        partner.write("&title=B\n&first=15\n&lv_7=14\n&inote_7=(180){4}5,6,E\n");
        partner.close();
        session.browseDuoChart();
        historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(partnerPath));
        expect(session.duoDifficulty() == 7 && session.duoChartPath() == partnerPath,
               "a separate partner file uses its own difficulty list");
        expect(session.estimatedSizeBytes() > originalEstimate, "a longer partner extends the full export estimate");
        const auto multiPath = QDir(seedDirectory).filePath(QStringLiteral("B-multi.txt"));
        QFile multiple(multiPath);
        expect(multiple.open(QIODevice::WriteOnly), "multi-difficulty partner is writable");
        multiple.write("&title=AB\n&inote_3=\n&inote_4=(120){4}4,4,E\n&inote_5=(120){4}5,5,E\n");
        multiple.close();
        QSignalSpy choices(&historyRequests, &miacode::UiRequestService::choiceRequested);
        const auto pick = [&](const QString& answer) {
            session.browseDuoChart();
            historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(multiPath));
            expect(choices.size() == 1 && session.duoDifficulty() == 7 && session.duoChartPath() == partnerPath,
                "multiple playable slots request a choice without replacing B");
            if (choices.isEmpty()) return;
            const auto offer = choices.takeFirst();
            expect(offer.at(1).toMap().value("choices").toList().size() == 3,
                "only playable slots and cancel are offered");
            historyRequests.submitChoiceResult(offer.first().toString(), answer);
        };
        pick(QStringLiteral("cancel"));
        expect(session.duoDifficulty() == 7 && session.duoChartPath() == partnerPath,
            "cancelling a difficulty choice preserves the previous file and slot");
        pick(QStringLiteral("4"));
        expect(session.selectedDifficultyId() == 5 && session.duoDifficulty() == 4
            && session.duoChartPath() == multiPath && !session.combineDuoAchievement(),
            "A keeps its difficulty and B uses the chosen slot even when it also offers A's difficulty");
        session.setCombineDuoAchievement(true);
        session.startExport();
        expect(seed.launchedDifficulty == 5 && seed.launchedTask.secondDifficultyId == 4
            && seed.launchedTask.secondChartPath == multiPath && seed.launchedTask.combineDuoAchievement,
            "the selected B difficulty and combined rate reach the launch together");
        session.browseDuoChart();
        session.setDuoEnabled(false);
        historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(partnerPath));
        expect(!session.duoEnabled() && session.duoChartPath().isEmpty() && !session.duoDifficulty()
               && !session.combineDuoAchievement(),
               "disabling the pair rejects a late file result");
        session.browseOutputPath();
        expect(folder() == QFileInfo(seed.task.chartPath).absolutePath(), "relative video output starts beside the chart");
        historyRequests.cancelFileRequest(historyId);
        expect(session.batchOutputDirectory() == seedDirectory, "batch output defaults to the chart working directory");
        session.browseBatchOutputDirectory();
        expect(folder() == seedDirectory && session.batchOutputDirectory() == seedDirectory,
               "the batch output picker opens in the chart working directory");
        historyRequests.cancelFileRequest(historyId);
        expect(session.batchOutputDirectory() == seedDirectory, "cancelling preserves the current output directory");
        session.browseBatchOutputDirectory();
        historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(fontSource));
        expect(session.batchOutputDirectory() == fontSource, "an explicit output directory is retained");
        session.browseBatchOutputDirectory();
        expect(folder() == fontSource, "the output picker restores the explicit choice");
        historyRequests.cancelFileRequest(historyId);
        session.setBatchOutputDirectory({});
        session.leave();
        session.enter(5);
        wait();
        expect(session.batchOutputDirectory().isEmpty(), "a cleared output remains empty after reseeding");
        session.importIntroSound();
        historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(introSource + "/sound.wav"));
        session.importIntroFont();
        historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(fontSource + "/font.ttf"));
    }
    {
        miacode::ui::ExportSession session(notifications, historyRequests, progress, appearance, seedSlot, preview);
        session.importIntroSound();
        expect(folder() == introSource, "intro sound restores its source after session recreation");
        historyRequests.cancelFileRequest(historyId);
        session.importIntroFont();
        expect(folder() == fontSource, "intro font has an independent source directory");
        historyRequests.cancelFileRequest(historyId);
    }
    {
        miacode::ui::PreviewSettingsModel settings(notifications, historyRequests, appearance, preview);
        settings.importHudFont();
        historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(hudSource + "/hud.ttf"));
    }
    {
        miacode::ui::PreviewSettingsModel settings(notifications, historyRequests, appearance, preview);
        settings.importHudFont();
        expect(folder() == hudSource, "HUD font restores its own source after model recreation");
        historyRequests.cancelFileRequest(historyId);
    }
    miacode::MediaToolsEngine* media = nullptr;
    {
        miacode::ui::MediaToolsModel tools(historyRequests, progress, media);
        tools.chooseBatchDirectory();
        historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(pvRoot));
    }
    {
        miacode::ui::MediaToolsModel tools(historyRequests, progress, media);
        tools.chooseBatchDirectory();
        expect(folder() == pvRoot, "PV root survives model recreation");
        historyRequests.cancelFileRequest(historyId);
        expect(tools.batchDirectory() == pvRoot, "cancelling PV selection preserves the root");
    }
    const QString chartRoot = chosen("chart-root");
    const QString chartFolder = chosen("chart-root/song");
    auto withoutNewHistory = miacode::app_preferences::loadDialogPreferences();
    withoutNewHistory.remove("last_batch_chart_directory");
    miacode::app_preferences::saveDialogPreferences(withoutNewHistory);
    {
        miacode::ui::ExportSession session(notifications, historyRequests, progress, appearance, seedSlot, preview);
        session.addChartDirectories();
        expect(folder() == QDir(miacode::runtime_paths::workspaceDirectory()).filePath(QStringLiteral("fixtures")),
               "missing chart history starts in workspace fixtures");
        historyRequests.cancelFileRequest(historyId);
        expect(miacode::app_preferences::loadDialogPreferences().value("last_batch_chart_directory").toString().isEmpty(),
               "cancelling a browse does not create selection history");
        session.addChartDirectories();
        historyRequests.submitFileResults(historyId, {QUrl::fromLocalFile(chartFolder)});
        expect(miacode::app_preferences::loadDialogPreferences().value("last_batch_chart_directory").toString() == chartRoot,
               "an accepted selection persists its parent directory");
        auto current = miacode::app_preferences::loadDialogPreferences();
        current.insert("last_batch_chart_directory", fontSource);
        miacode::app_preferences::saveDialogPreferences(current);
        session.addChartDirectories();
        expect(folder() == fontSource, "batch input history restores its own location");
        historyRequests.cancelFileRequest(historyId);
        current.insert("last_batch_chart_directory", parent.filePath("deleted-current"));
        miacode::app_preferences::saveDialogPreferences(current);
        session.addChartDirectories();
        expect(folder() == QDir(miacode::runtime_paths::workspaceDirectory()).filePath(QStringLiteral("fixtures")),
               "deleted chart history falls back to workspace fixtures");
        historyRequests.cancelFileRequest(historyId);
    }
    const QString legacyRoot = chosen(QStringLiteral("legacy-chart-root"));
    const QString legacyOutputKey = QStringLiteral("batch_video_export_dialog/last_output_directory");
    LegacyBatchHistoryGuard legacy;
    legacy.setValue(legacyOutputKey, legacyRoot);
    auto withoutOutputHistory = miacode::app_preferences::loadDialogPreferences();
    withoutOutputHistory.remove("last_batch_output_directory");
    miacode::app_preferences::saveDialogPreferences(withoutOutputHistory);
    {
        miacode::ui::ExportSession session(notifications, historyRequests, progress, appearance, seedSlot, preview);
        session.enter(5);
        wait();
        expect(session.batchOutputDirectory() == seedDirectory, "current chart directory overrides old output history");
        session.setBatchOutputDirectory(fontSource);
        expect(session.batchOutputDirectory() == fontSource, "the current session keeps an explicit directory choice");
        session.leave();
        seed.task.chartPath = QDir(legacyRoot).filePath(QStringLiteral("maidata.txt"));
        session.enter(5);
        wait();
        expect(session.batchOutputDirectory() == legacyRoot, "switching charts reinitializes to the new working directory");
        session.leave();
        seed.task.chartPath.clear();
        session.enter(5);
        wait();
        expect(session.batchOutputDirectory().isEmpty(), "unsaved charts must choose an output directory");
        session.leave();
        seed.task.chartPath = QDir(seedDirectory).filePath(QStringLiteral("maidata.txt"));
        session.enter(5);
        wait();
        expect(legacy.value(legacyOutputKey) == legacyRoot,
               "the new batch output choice leaves the legacy fixture unchanged");
        session.setBatchOutputDirectory({});
        session.leave();
        session.enter(5);
        wait();
        expect(session.batchOutputDirectory().isEmpty(), "a cleared output remains empty after reseeding");
    }
    {
        miacode::ui::ExportSession session(notifications, historyRequests, progress, appearance, seedSlot, preview);
        seed.task.contentDurationSeconds = 60;
        const auto originalSeed = seed.task;
        seed.task.fireworkStyle = PreviewFireworkStyle::Modern;
        seed.task.fireworkBrightness = 0.75;
        seed.task.judgeEffectStyle = PreviewJudgeEffectStyle::Starry;
        seed.task.muriRenderOptions.showChartReviewTapJudgeOverlay = true;
        seed.task.effects.trail = {true, 2, 81};
        seed.task.effects.judge = {true, 1, 38};
        seed.task.effects.beat = {false, 2, 25};
        const auto templateEffects = seed.task.effects;
        session.enter(5); wait();
        seed.task = originalSeed;
        session.setCoverPresetChecked(QStringLiteral("builtin:card"), true, false);
        session.setCoverPresetChecked(QStringLiteral("builtin:pure_chart_frame"), true, false);
        session.setCoverPresetChecked(QStringLiteral("builtin:card"), true, false);
        expect(session.singleCoverPresets().size() == 2, "multiple covers are selected without duplicates");
        session.setCoverPresetChecked(QStringLiteral("builtin:dual_chart_frames"), true, true);
        const auto coversBefore = session.singleCoverPresets();
        const auto batchBefore = session.batchCoverPresets();
        session.setCompanionCoversEnabled(false, false);
        expect(session.singleCoverPresets().isEmpty() && session.batchCoverPresets() == batchBefore,
               "disabling companion covers only clears the active export mode");
        session.setCompanionCoversEnabled(true, false);
        expect(session.singleCoverPresets() == coversBefore, "re-enabling restores selected cover layouts");
        const int widescreen = 5;
        session.setResolutionIndex(widescreen);
        session.setIntroStyleIndex(2);
        session.setIncludePv(true);
        session.setRateModeIndex(1);
        session.setSizeLimitMb(30);
        expect(session.sizeLimitMb() == 30 && session.resolutionIndex() == widescreen
            && session.introStyleIndex() == 2 && session.includePv(),
            "file-size strategy preserves selected resolution, PV and chart preview");
        session.setResolutionIndex(8);
        expect(session.outputHeight() == 1440, "30 MB lets the user override the suggested size");
        session.setRateModeIndex(2);
        session.setVideoBitrateMbps(6.25);
        session.setIncludePv(false);
        expect(session.rateModeIndex() == 2 && session.estimatedSizeBytes() > 48000000.0,
            "custom size estimation includes the bitrate, audio and intro duration");
        session.setResolutionIndex(20);
        session.setShowCpsHud(true);
        session.saveVideoTemplate(QStringLiteral("Review 4K"));
        auto templates = miacode::app_preferences::loadDialogPreferences().value("templates").toObject();
        const auto saved = templates.value("Review 4K").toObject();
        expect(saved.value("effects").toObject() == templateEffects.toJson(),
            "named templates retain style and intensity even for disabled effects");
        expect(saved.value("fireworkStyle").toInt(-1) == 1 && saved.value("fireworkBrightness").toDouble() == 0.75
            && saved.value("judgeEffectStyle").toInt(-1) == 1 && saved.value("judgeEffectTap").toBool(),
            "named templates save both skin effects, brightness and judgement switches");
        expect(saved.value("resolution_width").toInt() == 3840 && saved.value("showCpsHud").toBool()
            && !saved.contains("outputPath") && !saved.contains("chartPath") && !saved.contains("exportStartSeconds"),
            "templates retain display and encoding settings while excluding chart, range and destination");
        session.setOutputPath(QStringLiteral("keep-this-output.mp4"));
        session.setExportRangeSeconds(10, 25);
        const double rangeStart = session.exportStartSeconds(), rangeEnd = session.exportEndSeconds();
        session.setResolutionIndex(0);
        session.setCoverPresetChecked({}, false, false);
        session.applyVideoTemplate(QStringLiteral("Review 4K"));
        expect(session.outputWidth() == 3840 && session.singleCoverPresets().size() == 2
            && session.outputPath() == QLatin1String("keep-this-output.mp4")
            && session.exportStartSeconds() == rangeStart && session.exportEndSeconds() == rangeEnd,
            "applying a template preserves output and range while restoring multiple covers");
        session.renameVideoTemplate(QStringLiteral("Review 4K"), QStringLiteral("Archive 4K"));
        expect(session.videoTemplates().last().toMap().value("name").toString() == QLatin1String("Archive 4K"), "template rename persists");
        const QString templatePath = parent.filePath(QStringLiteral("portable.miatemplate"));
        session.exportVideoTemplate();
        historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(parent.filePath(QStringLiteral("portable"))));
        QFile portable(templatePath); expect(portable.open(QIODevice::ReadOnly), "template file is written");
        const auto wrapper = QJsonDocument::fromJson(portable.readAll()).object(); portable.close();
        expect(wrapper.value("version").toInt() == 1 && wrapper.value("kind").toString() == QLatin1String("better-miacode-video-template"), "template file has an explicit format and version");
        expect(wrapper.value("settings").toObject().value("fireworkStyle").toInt(-1) == 1,
            "the portable wrapper retains the named template's firework style");
        for (const QString& name : {QStringLiteral("double.miatemplate.json"), QStringLiteral("reverse.json.miatemplate")}) {
            session.exportVideoTemplate();
            historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(parent.filePath(name)));
            const QString canonical = name.startsWith(QLatin1String("double"))
                ? QStringLiteral("double.miatemplate") : QStringLiteral("reverse.miatemplate");
            QFile savedTemplate(parent.filePath(canonical));
            expect(savedTemplate.open(QIODevice::ReadOnly)
                   && QJsonDocument::fromJson(savedTemplate.readAll()).object() == wrapper
                   && !QFileInfo::exists(parent.filePath(name)),
                   "video templates remove legacy JSON suffixes without changing their content");
        }
        session.leave();
        session.enter(5); wait();
        session.setResolutionIndex(0);
        seed.sharedEffects = {};
        expect(seed.auditionEffects == originalSeed.effects, "the new audition starts with the current preview choices");
        session.importVideoTemplate(); historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(templatePath));
        const auto imported = miacode::app_preferences::loadDialogPreferences()
            .value("templates").toObject().value("portable").toObject();
        expect(imported.value("effects").toObject() == templateEffects.toJson()
            && seed.sharedEffects == templateEffects && seed.auditionEffects == templateEffects,
            "a portable template updates shared settings and the audition before its named copy is saved");
        expect(imported.value("fireworkStyle").toInt(-1) == 1 && imported.value("fireworkBrightness").toDouble() == 0.75
            && imported.value("judgeEffectStyle").toInt(-1) == 1 && imported.value("judgeEffectTap").toBool(),
            "import applies the effect settings before saving the named copy");
        expect(session.outputWidth() == 3840 && session.videoTemplates().size() >= 2
            && session.rateModeIndex() == 2 && session.videoBitrateMbps() == 6.25 && !session.includePv()
            && session.introStyleIndex() == 2,
            "the portable template restores the custom bitrate, independent PV and intro style");
        const auto importFixture = [&](const QString& name, const QJsonObject& settings) {
            auto fixture = wrapper;
            fixture.insert("settings", settings);
            const QByteArray data = QJsonDocument(fixture).toJson();
            QFile file(parent.filePath(name));
            expect(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "template fixture is written");
            file.close();
            session.importVideoTemplate();
            historyRequests.submitFileResult(historyId, QUrl::fromLocalFile(file.fileName()));
        };
        auto fixtureSettings = wrapper.value("settings").toObject();
        fixtureSettings.insert("effects", QJsonObject{{"judge", QJsonObject{{"style", -1}}}});
        session.setResolutionIndex(0);
        importFixture("broken.miatemplate", fixtureSettings);
        expect(session.resolutionIndex() == 0 && seed.sharedEffects == templateEffects
            && seed.auditionEffects == templateEffects
            && !miacode::app_preferences::loadDialogPreferences().value("templates").toObject().contains("broken"),
            "invalid effects leave the current session, audition and saved templates untouched");
        fixtureSettings.remove("effects");
        importFixture("portable-legacy.json", fixtureSettings);
        expect(session.outputWidth() == 3840 && seed.sharedEffects == originalSeed.effects
            && seed.auditionEffects == originalSeed.effects, "legacy JSON templates clear optional effects in both views");
        auto displayTask = seed.task;
        for (const auto choice : {CompletionDisplay::Automatic, CompletionDisplay::Standard,
                                  CompletionDisplay::Modern, CompletionDisplay::Both}) {
            displayTask.completionDisplay = choice;
            displayTask.outlineAutomatic = choice == CompletionDisplay::Automatic;
            const auto settings = miacode::video_export::videoExportTemplateSettings(displayTask);
            auto restored = seed.task;
            expect(miacode::video_export::applyVideoExportTemplateSettings(settings, &restored)
                && restored.completionDisplay == choice && restored.outlineAutomatic == displayTask.outlineAutomatic,
                "completion display and outline detection round-trip in portable templates");
        }
        auto oldSettings = saved;
        displayTask.intro.enabled = false;
        displayTask.allowHandOrderWatermark = false;
        const auto annotatedTemplate = miacode::video_export::videoExportTemplateSettings(displayTask);
        auto restoredHandOrderTask = seed.task;
        expect(miacode::video_export::applyVideoExportTemplateSettings(annotatedTemplate, &restoredHandOrderTask)
            && !restoredHandOrderTask.intro.enabled && !restoredHandOrderTask.allowHandOrderWatermark,
            "a portable template can omit its intro and its hand-order watermark");
        oldSettings.remove("intro_enabled");
        oldSettings.remove("allow_hand_order_watermark");
        oldSettings.remove("completionDisplay");
        oldSettings.remove("outlineAutomatic");
        expect(miacode::video_export::applyVideoExportTemplateSettings(oldSettings, &displayTask)
            && displayTask.completionDisplay == CompletionDisplay::Both && !displayTask.outlineAutomatic
            && displayTask.intro.enabled && displayTask.allowHandOrderWatermark,
            "legacy templates retain both rates and the concrete outline variant");
        auto invalid = saved; invalid.insert("outlineVariant", 99);
        auto task = seed.task;
        expect(!miacode::video_export::applyVideoExportTemplateSettings(invalid, &task), "invalid enum values cannot enter a template task");
        session.removeVideoTemplate(QStringLiteral("Archive 4K"));
        expect(!miacode::app_preferences::loadDialogPreferences().value("templates").toObject().contains("Archive 4K"), "template deletion persists");
        for (const auto& row : session.singleCoverPresetOptions())
            expect(row.toMap().value("label").toString() != QLatin1String("dialog.batch_export.cover_none"), "cover-off label is translated");
    }
    {
        seed.task.contentDurationSeconds = 120.0;
        auto document = SimaiDocument::fromText(QStringLiteral(
            "&title=Preview ranges\n&demo_seek=4\n&demo_len=6\n&first=10\n&inote_5=(120){4}\n"
            "||Drop\n1%1\n||Drop\n%2\n||Drop\n2%3\n||Drop\nE\n")
            .arg(QString(15, u','), QString(25, u','), QString(7, u',')));
        using namespace miacode::chart_preview;
        miacode::ui::ExportSession session(notifications, historyRequests, progress, appearance, seedSlot, preview);
        session.setChartPreviewContextProvider([&](int) {
            return miacode::ui::ExportSession::ChartPreviewContext{
                seed.task.chartPath, 1, &document, 120.0, readDropRegions(document, 5).ranges};
        });
        bool revisionPublished = false;
        seed.onStartAudition = [&] {
            // Enter has opened the export session and queued its first seed.
            // Auto-normalization publishes a workspace revision before the
            // backend sets the audition-active flag.
            if (!miacode::runtime::document_detail::exportPageOwnsWorkspaceRevision(
                    u"export", &session, /*documentIdentityChanged=*/false)) {
                session.leave();
            }
            revisionPublished = true;
            emit notifications.documentRevisionChanged(2);
            session.chartPreviewContextChanged();
        };
        session.enter(5); wait();
        seed.onStartAudition = {};
        expect(revisionPublished && session.pageSessionActive() && session.rangePreviewAvailable()
            && session.dropAvailable(),
            "the first audition can publish a workspace revision without disabling the drop range controls");
        expect(!miacode::runtime::document_detail::exportPageOwnsWorkspaceRevision(
            u"export", &session, /*documentIdentityChanged=*/true),
            "a new document does not inherit the export-entry guard");
        session.setIntroStyleIndex(2);
        expect(session.previewIntroSpec().previewWindowSource == IntroWindowSource::Demo
            && session.introPvStartSeconds() == 4.0 && session.introPvSegmentSeconds() == 6.0,
            "the existing chart demo supplies the automatic intro window");
        session.setIntroWindowModeIndex(1);
        expect(session.previewIntroSpec().previewWindowSource == IntroWindowSource::Drop
            && session.introPvStartSeconds() == 30.0 && session.introPvSegmentSeconds() == 3.5,
            "following drop bypasses the existing demo and keeps the short range");
        session.setIntroPvStartSeconds(12.0);
        expect(session.previewIntroSpec().previewWindowSource == IntroWindowSource::Explicit,
            "a custom start overrides the chosen automatic mode");
        session.clearIntroWindowOverride();
        expect(session.introPvStartSeconds() == 30.0, "clearing the override follows drop again");
        expect(session.exportStartSeconds() == 0.0 && session.dropAvailable(),
            "showing a drop does not replace the selected export range");
        session.adoptDropRange(0);
        expect(session.dropRanges().size() == 2 && session.exportStartSeconds() == 10.0
            && session.exportEndSeconds() == 17.5, "the export picker can adopt an earlier pair explicitly");
        session.adoptDropRange();
        expect(session.exportStartSeconds() == 30.0 && session.exportEndSeconds() == 33.5,
            "the drop shortcut adopts both endpoints even below the usual five-second minimum");
        document.ensureDifficulty(5).chart.remove(QStringLiteral("||Drop"));
        session.chartPreviewContextChanged();
        expect(!session.dropAvailable() && session.dropRanges().isEmpty()
            && session.previewIntroSpec().previewWindowSource == IntroWindowSource::Default,
            "deleting all markers also clears the explicit follow source");
        session.setIntroWindowModeIndex(0);
        expect(session.introPvStartSeconds() == 4.0 && session.introPvSegmentSeconds() == 6.0,
            "the independent demo survives removing the last pair");
        session.leave();
    }
    {
        auto preferences = miacode::app_preferences::loadDialogPreferences();
        preferences.insert("add_intro", false);
        preferences.insert("intro_style", "pv_preview");
        preferences.insert("intro_pv_brightness", 0.35);
        miacode::app_preferences::saveDialogPreferences(preferences);
        seed.task.contentDurationSeconds = 120.0;
        miacode::test::FakeBackendRate live;
        miacode::test::FakeSurface surface(live);
        miacode::PreviewSurface* livePreview = &surface;
        miacode::ui::ExportSession session(notifications, historyRequests, progress, appearance, seedSlot, livePreview);
        session.enter(5);
        wait();
        miacode::preview_video::PreviewEffects effects;
        effects.beat = {true, 2, 49};
        effects.dropSpectrum = {true, miacode::preview_video::PreviewEffects::Peaks, 61};
        live.renderSettings.insert("effects", effects.toJson().toVariantMap());
        emit notifications.previewRenderSettingsChanged();
        expect(session.introEnabled() && session.introStyleIndex() == 1
                   && session.introPvStartSeconds() == 0.0,
               "a new export restores the saved PV style and resolves its own range");
        session.setIntroStyleIndex(2);
        session.setIntroPvStartSeconds(42.5);
        session.selectDifficulty(4);
        expect(seed.auditionEffects == effects, "difficulty changes retain effects edited after entering export");
        expect(session.introEnabled() && session.introStyleIndex() == 2 && session.introPvStartSeconds() == 42.5,
               "changing difficulty preserves the pending intro selection");
        session.startExport();
        expect(session.introStyleIndex() == 2 && session.introPvStartSeconds() == 42.5,
               "launch failure preserves the intro selection for retry");
        seed.launchSucceeds = true;
        session.setDuoEnabled(true);
        session.startExport();
        expect(seed.launchedTask.secondChartPath == seed.task.chartPath && seed.launchedTask.secondDifficultyId == 5,
               "the pair reaches the video launch with the selected chart and difficulty");
        expect(seed.launchedTask.effects == effects, "paired video launch freezes the selected effects");
        expect(seed.launchedTask.intro.enabled && seed.launchedTask.intro.chartPreview
                   && seed.launchedTask.intro.pvPreviewStartSeconds == 42.5,
               "export receives the selected intro and PV segment");
        emit notifications.videoExportWorkerRunningChanged(false);
        session.setDuoEnabled(false);
        expect(session.introPvStartSeconds() == 42.5
                   && miacode::app_preferences::loadDialogPreferences().value("intro_style").toString() == "pv_preview",
               "an unsuccessful worker retains the previous successful style in preferences");
        session.startExport();
        session.setIntroStyleIndex(0);
        emit notifications.videoExportCompleted();
        emit notifications.videoExportWorkerRunningChanged(false);
        expect(session.introEnabled() && session.introStyleIndex() == 2 && session.introPvStartSeconds() == 0.0,
               "successful export stores the launched style and releases the manual range");
        expect(qAbs(session.introPvBrightness() - 0.35) < 1e-6,
               "successful export retains PV brightness");
        session.setIntroStyleIndex(1);
        session.setIntroPvStartSeconds(23);
        session.replaceDocument(5);
        expect(session.introStyleIndex() == 2 && session.introPvStartSeconds() == 0.0,
               "replacing the chart restores the last exported style and resolves the new chart range");
        session.leave();
        session.enter(5);
        wait();
        expect(session.introStyleIndex() == 2, "reopening export restores the successfully exported style");
        session.setIntroEnabled(false);
        session.startExport();
        expect(!seed.launchedTask.intro.enabled, "intro can still be disabled for the current export");
        emit notifications.videoExportCompleted();
        emit notifications.videoExportWorkerRunningChanged(false);
        expect(session.introEnabled(), "successful export re-enables a manually disabled intro");

        session.setActiveTab("batch");
        seed.batchLaunchSucceeds = true;
        seed.batchResult.canceled = true;
        session.setIntroStyleIndex(1);
        session.setIntroPvStartSeconds(42.5);
        session.startExport();
        expect(session.introEnabled() && session.introPvStartSeconds() == 42.5
                   && miacode::app_preferences::loadDialogPreferences().value("intro_style").toString() == "chart_preview",
               "batch cancellation before any success does not replace the saved style");
        seed.batchResult.canceled = false;
        seed.batchResult.successCount = 2;
        effects.trail = {true, 1, 61};
        live.renderSettings.insert("effects", effects.toJson().toVariantMap());
        session.startExport();
        expect(seed.launchedTask.effects == effects, "a batch freezes the live effects at launch");
        expect(seed.launchedTask.intro.pvPreviewStartSeconds == 42.5
                   && session.introEnabled() && session.introStyleIndex() == 1
                   && session.introPvStartSeconds() == 0.0,
               "successful batch remembers its style and resets its segment override");
        const auto saved = miacode::app_preferences::loadDialogPreferences();
        expect(!saved.contains("add_intro") && saved.value("intro_style").toString() == "pv_preview",
               "the last successful style is persistent and the enable switch remains per export");
    }
    {
        using namespace miacode::video_export;
        struct Cache final : EncoderProbeCache {
            QString codec = QStringLiteral("libx264");
            QString preferredHardwareEncoder() const override { return codec; }
            void rememberPreferredHardwareEncoder(const QString& value) override { codec = value; }
            void invalidate() override { codec = QStringLiteral("h264_nvenc"); }
        };
        const auto oldCache = encoderProbeCache();
        installEncoderProbeCache(std::make_shared<Cache>());
        seed.task = VideoExportTask{};
        seed.task.contentDurationSeconds = 18;
        seed.task.backgroundMediaPath = QStringLiteral("pv.mp4");
        for (int i = 0; i < 144; ++i) {
            TimelineNoteMarker tap;
            tap.type = QStringLiteral("tap");
            tap.second = i / 8.0;
            seed.task.noteMarkers.append(tap);
        }
        miacode::ui::ExportSession session(notifications, historyRequests, progress, appearance, seedSlot, preview);
        session.enter(5);
        wait();
        session.setResolutionIndex(3);
        session.setFps(60);
        session.setIntroEnabled(false);
        session.setRateModeIndex(0);
        session.setQualityLevelIndex(0);
        session.setIncludePv(false);
        const double software = session.estimatedSizeBytes();
        QSignalSpy refreshed(&session, &miacode::ui::ExportSession::estimateChanged);
        emit notifications.videoExportWorkerRunningChanged(false);
        const double nvenc = session.estimatedSizeBytes();
        expect(!refreshed.isEmpty() && nvenc > software * 1.5, "worker probe refreshes the live size estimate");
        session.setIncludePv(true);
        expect(session.estimatedSizeBytes() > nvenc, "PV changes the NVENC quality estimate");
        session.setIncludePv(false);
        session.setQualityLevelIndex(1);
        expect(session.estimatedSizeBytes() < nvenc, "standard estimates fewer bytes than high");
        installEncoderProbeCache(oldCache);
    }
    miacode::FileRequest save;
    save.saveMode = true;
    save.startPath = parent.filePath(QStringLiteral("out #2.mp4"));
    QString savedPath;
    requests.requestFile(save, [&](const QString& path) { savedPath = path; });
    wait();
    auto* fileDialog = window->findChild<QObject*>(QStringLiteral("uiRequestFileDialog"));
    expect(fileDialog && fileDialog->property("selectedFile").toUrl().toLocalFile() == save.startPath,
           "single-file save dialogs still receive the proposed local file URL");
    if (fileDialog) {
        QMetaObject::invokeMethod(fileDialog, "accepted");
        QMetaObject::invokeMethod(fileDialog, "close");
    }
    expect(savedPath == save.startPath && requests.pendingFileRequestCount() == 0,
           "single-file results retain their existing callback contract");
    if (ok) QTextStream(stdout) << "export_file_picker_spec ok" << Qt::endl;
    return ok ? 0 : 1;
}
