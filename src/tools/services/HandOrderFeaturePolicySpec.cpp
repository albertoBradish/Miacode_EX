#include "app/services/HandOrderFeaturePreferences.h"
#include "app/services/StickingChartCopy.h"
#include "common/RuntimePaths.h"
#include "export/video_export/VideoExportSnapshot.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTextStream>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir fixture(QDir(QStringLiteral(MIACODE_TEST_OUTPUT_ROOT)).filePath("hand-order-features-XXXXXX"));
    if (!fixture.isValid()) return 1;
    const auto write = [](const QString& path, const QByteArray& bytes) {
        QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    const QString runtime = fixture.filePath("runtime/features");
    if (!QDir().mkpath(fixture.filePath("source")) || !QDir().mkpath(runtime)
        || !write(fixture.filePath("baseline.json"), "{}")
        || !write(fixture.filePath("source/AGENTS.md"), "synthetic fixture")
        || !write(QDir(runtime).filePath(".sticking-runtime"), "MiaCodeSticking.runtime.v1\n")) return 1;
    qputenv("MIACODE_HAND_ORDER_RUNTIME_ROOT", runtime.toUtf8());
    QString error;
    if (!miacode::runtime_paths::initializeFromEnvironment(&error)
        || !miacode::runtime_paths::configureProcessEnvironment(&error)) return 1;
    namespace features = miacode::hand_order_features;
    bool ok = true;
    const auto check = [&](bool pass, const char* label) {
        QTextStream(pass ? stdout : stderr) << (pass ? "PASS: " : "FAIL: ") << label << '\n'; ok &= pass;
    };
    check(features::enabled() && !features::watermark(), "tools available without enabling a watermark");
    const QString chart = fixture.filePath("maidata.txt");
    const QByteArray original = "&title=Feature fixture\n&lv_5=12\n&inote_5=(120){4}1~l,5~r,E\n";
    if (!write(chart, original)) return 1;
    check(miacode::sticking::chartPathForOpen(chart) == chart
        && !QFile::exists(fixture.filePath("maidata_sticking.txt")), "opening a folder uses original without creating a Sticking copy");
    VideoExportTask task;
    task.showHandOrderAnnotations = true;
    task.showHandOrderWatermark = true;
    task.muriRenderOptions.renderMode = RenderMode::SimulatedPlay;
    features::applyExportPolicy(task);
    check(task.showHandOrderAnnotations && !task.showHandOrderWatermark
        && task.muriRenderOptions.renderMode == RenderMode::SimulatedPlay,
        "simulated play needs no grant");
    auto preferences = PreferenceDocument::loadPreferencesObject();
    auto values = preferences.value("app").toObject();
    values.insert("hand_order_features_enabled", false);
    preferences.insert("app", values);
    check(PreferenceDocument::savePreferencesObject(preferences) && features::enabled(),
        "legacy opt-out does not hide the commands");
    const QString copyPath = fixture.filePath("maidata_sticking.txt");
    check(miacode::sticking::chartPathForOpen(chart) == chart && !QFile::exists(copyPath),
        "opt-in leaves the ordinary chart path and project files alone");
    check(miacode::sticking::chartCopyPath(chart) == copyPath
        && miacode::sticking::createChartCopy(copyPath, original)
        && !miacode::sticking::createChartCopy(copyPath, "Overwrite"),
        "explicit copy creation protects an existing Sticking chart");
    values.insert("hand_order_watermark_enabled", true); preferences.insert("app", values);
    check(PreferenceDocument::savePreferencesObject(preferences), "watermark selection persists independently");
    features::applyExportPolicy(task);
    check(task.showHandOrderAnnotations && task.showHandOrderWatermark, "watermark requires explicit selection");
    task.allowHandOrderWatermark = false;
    features::applyExportPolicy(task);
    check(task.showHandOrderAnnotations && !task.showHandOrderWatermark && features::watermark(),
        "a template can suppress the watermark for this export without changing preferences");
    VideoExportSnapshot snapshot;
    snapshot.chartTextUtf8 = QString::fromUtf8(original); snapshot.difficultyId = 5;
    snapshot.outputPath = fixture.filePath("unused.mp4"); snapshot.showHandOrderWatermark = true;
    VideoExportSnapshot roundtrip;
    check(VideoExportSnapshot::fromJson(snapshot.toJson(), &roundtrip, &error) && roundtrip.showHandOrderWatermark,
        "watermark survives worker snapshot transport");
    snapshot.allowHandOrderWatermark = false;
    check(VideoExportSnapshot::fromJson(snapshot.toJson(), &roundtrip, &error) && !roundtrip.allowHandOrderWatermark,
        "the export template watermark choice reaches the worker");
    features::applyExportPolicy(roundtrip);
    check(!roundtrip.showHandOrderWatermark && roundtrip.showHandOrderAnnotations,
        "worker policy respects an explicit template opt-out");
    snapshot.allowHandOrderWatermark = true;
    auto legacy = snapshot.toJson(); auto render = legacy.value("render").toObject();
    render.remove("show_hand_order_watermark"); legacy.insert("render", render);
    check(VideoExportSnapshot::fromJson(legacy, &roundtrip, &error) && !roundtrip.showHandOrderWatermark,
        "old snapshots never implicitly enable watermark");
    task.showHandOrderAnnotations = false;
    task.allowHandOrderWatermark = true;
    task.muriRenderOptions.renderMode = RenderMode::Native;
    features::applyExportPolicy(task);
    QFile kept(chart);
    if (!kept.open(QIODevice::ReadOnly)) return 1;
    check(!task.showHandOrderAnnotations && task.showHandOrderWatermark && kept.readAll() == original,
        "native rendering can use the built-in watermark without changing the chart");
    return ok ? 0 : 1;
}
