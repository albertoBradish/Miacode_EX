#include "common/RuntimePaths.h"
#include "common/CrashRecovery.h"
#include "common/DebugLog.h"
#include "app/services/PreferenceDocument.h"
#include "app/runtime/settings/EncoderProbeCache.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>

namespace {
bool writeFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    using namespace miacode::runtime_paths;
    if (app.arguments().contains(QStringLiteral("--probe"))) {
        QString error;
        if (!initializeFromEnvironment(&error) || !configureProcessEnvironment(&error)) return 78;
        QTextStream(stdout) << rootDirectory();
        return 0;
    }
    bool ok = true;
    const auto expect = [&ok](bool condition, const char* message) {
        if (!condition) { QTextStream(stderr) << "FAIL: " << message << '\n'; ok = false; }
    };
    QTemporaryDir temporary(QDir(QStringLiteral(MIACODE_TEST_OUTPUT_ROOT))
        .filePath(QStringLiteral("sticking-runtime-spec-XXXXXX")));
    expect(temporary.isValid(), "workspace-scoped synthetic runtime owner");
    if (!temporary.isValid()) return 1;
    QString error;
    qputenv("MIACODE_HAND_ORDER_RUNTIME_ROOT", QByteArray());
    expect(!initializeFromEnvironment(&error), "empty root rejected");
    qputenv("MIACODE_HAND_ORDER_RUNTIME_ROOT", "runtime");
    expect(!initializeFromEnvironment(&error), "relative root rejected");
    const QString root = temporary.filePath(QStringLiteral("runtime/sticking_spec"));
    qputenv("MIACODE_HAND_ORDER_RUNTIME_ROOT", root.toUtf8());
    expect(!initializeFromEnvironment(&error), "unowned runtime parent rejected");
    expect(writeFile(temporary.filePath(QStringLiteral(".better-miacode-runtime")), "BetterMiacode.runtime.v1\n"), "foreign product marker fixture");
    expect(!initializeFromEnvironment(&error), "a Better runtime marker never grants Sticking ownership");
    expect(QDir().mkpath(temporary.filePath(QStringLiteral("source")))
        && writeFile(temporary.filePath(QStringLiteral("baseline.json")), "{}")
        && writeFile(temporary.filePath(QStringLiteral("source/AGENTS.md")), "synthetic fixture\n"), "synthetic Sticking workspace markers");
    expect(!initializeFromEnvironment(&error), "workspace alone cannot grant runtime ownership");
    expect(QDir().mkpath(root)
        && writeFile(QDir(root).filePath(QStringLiteral(".sticking-runtime")), "MiaCodeSticking.runtime.v1\n"),
        "synthetic Sticking runtime marker");
    qputenv("MIACODE_LOG_DIR", "must-not-be-used");
    qputenv("MIACODE_FATAL_LOG_PATH", "must-not-be-used.log");
    expect(initializeFromEnvironment(&error) && configureProcessEnvironment(&error), "Sticking root and process environment initialized");
    expect(rootDirectory() == root && workspaceDirectory() == temporary.path(), "internal runtime/workspace API preserved");
    expect(QCoreApplication::applicationName() == QStringLiteral("MiaCodeSticking"), "independent Qt identity");
    expect(qEnvironmentVariable("MIACODE_LOG_DIR") == logDirectory() && qEnvironmentVariableIsEmpty("MIACODE_FATAL_LOG_PATH"), "official log overrides removed");
    expect(QDir::tempPath() == tempDirectory(), "Qt temporary files isolated");
    expect(exportsDirectory() == temporary.filePath(QStringLiteral("exports")), "internal exports directory remains beside runtime");
    QSettings settings;
    settings.setValue(QStringLiteral("isolation/fixture"), true);
    settings.sync();
    expect(settings.fileName().startsWith(configDirectory() + '/'), "QSettings stays in Sticking runtime config");
    const QString preferences = QDir(configDirectory()).filePath(QStringLiteral("preferences_v2.json"));
    expect(PreferenceDocument::preferencesFilePath() == preferences, "preferences use the internal config API");
    const QString syntheticChart = temporary.filePath(QStringLiteral("synthetic-chart/maidata.txt"));
    const QString project = projectDirectoryForChart(syntheticChart);
    expect(project.startsWith(dataDirectory() + QStringLiteral("/projects/")), "internal runtime/data/projects namespace preserved");
    expect(project == projectDirectoryForChart(temporary.filePath(QStringLiteral("synthetic-chart/other.txt")))
        && project != projectDirectoryForChart(temporary.filePath(QStringLiteral("other-chart/maidata.txt"))), "stable per-directory project identity");
    expect(miacode::crash_recovery::crashRecoveryFilePath(syntheticChart)
        == QDir(project).filePath(QStringLiteral(".autosave/maidata.txt/maidata.txt.crash_recovery")), "crash recovery stays under the internal autosave tree");
    miacode::runtime::SettingsEncoderProbeCache encoder;
    encoder.rememberPreferredHardwareEncoder(QStringLiteral("synthetic_encoder"));
    expect(encoder.preferredHardwareEncoder() == QStringLiteral("synthetic_encoder")
        && QFileInfo::exists(QDir(cacheDirectory()).filePath(QStringLiteral("video_export_runtime.ini"))), "encoder cache isolated");
    miacode::runtime::SettingsEncoderProbeCache workerCache;
    workerCache.rememberPreferredHardwareEncoder(QStringLiteral("h264_nvenc"));
    encoder.invalidate();
    expect(encoder.preferredHardwareEncoder() == QStringLiteral("h264_nvenc"), "refresh worker encoder result");
    QProcess worker;
    worker.start(app.applicationFilePath(), {QStringLiteral("--probe")});
    expect(worker.waitForFinished(15000) && worker.exitStatus() == QProcess::NormalExit && worker.exitCode() == 0
        && QString::fromUtf8(worker.readAllStandardOutput()) == rootDirectory(), "worker inherits the exact Sticking runtime root");
    QProcess refusedWorker;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("MIACODE_HAND_ORDER_RUNTIME_ROOT"), QStringLiteral("relative-runtime"));
    refusedWorker.setProcessEnvironment(environment);
    refusedWorker.start(app.applicationFilePath(), {QStringLiteral("--probe")});
    expect(refusedWorker.waitForFinished(15000) && refusedWorker.exitCode() == 78, "worker refuses an invalid inherited root");
    miacode::debug_log::shutdownAsyncLogWriter();
    QTextStream(stdout) << (ok ? "Sticking runtime isolation contracts passed\n" : "Sticking runtime isolation contracts failed\n");
    return ok ? 0 : 1;
}
