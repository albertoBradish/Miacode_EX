#include "tools/RenderSpecPlatform.h"
#include "app/services/AnalysisService.h"
#include "core/scene/AudioSpectrum.h"
#include "export/session/PreviewQuickExportSession.h"
#include "export/video_export/VideoExportQuickRenderBackend.h"
#include "export/video_export/VideoExportSnapshot.h"
#include "preview/quick_scene/PreviewQuickHudLayer.h"
#include "preview/runtime/PreviewRuntime.h"
#include "preview/runtime/PreviewSceneAssetLoader.h"

#include <QDir>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTest>
#include <QTextStream>
#include <array>
#include <cmath>

using namespace miacode::preview::scene;
using miacode::preview_gameplay::CenterDisplayMode;

namespace {

bool check(bool ok, const QString& message)
{
    if (!ok) QTextStream(stderr) << "FAIL: " << message << Qt::endl;
    return ok;
}

// Match the reported line numbers and subdivision, with synthetic notes.
QString chart(const QString& enter, const QString& leave)
{
    return QStringLiteral("(120){16}1,,,,\n") + QStringLiteral("|| padding\n").repeated(59)
        + enter + QStringLiteral("\n{16}2,,,,\n||Drop\n{16}3,,,,\n\n{16}4,,,,\n\n{16}5,,,,\n\n|| cue\n")
        + leave + QStringLiteral("\n{16}6,,,,\n||Drop\n{16}7,,,,\nE");
}

// The black canvas contains just the real center node and the two HUD margins.
// Compare each region against its own unmarked frame at the same playhead.
struct Brightness { double panel = 0; double center = 0; double total = 0; };
Brightness measure(const QImage& image)
{
    const auto rgb = image.convertToFormat(QImage::Format_RGB32);
    Brightness result;
    for (int y = 0; y < rgb.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
        for (int x = 0; x < rgb.width(); ++x) {
            const int light = qRed(row[x]) + qGreen(row[x]) + qBlue(row[x]);
            result.total += light;
            const int dx = qAbs(x - rgb.width() / 2);
            if (dx > rgb.width() / 4) result.panel += light;
            if (dx < rgb.width() / 7 && qAbs(y - rgb.height() / 2) < rgb.height() / 6)
                result.center += light;
        }
    }
    return result;
}

bool verifyFrames(PreviewQuickExportSession& renderer, PreviewRuntime& live,
                  PreviewFrameState frame, const QString& label, const QString& output)
{
    struct Sample { double second; double alpha; const char* name; };
    constexpr std::array samples{
        Sample{0.625, 1, "before"}, Sample{1.0, 0.5, "half-in"}, Sample{1.625, 0, "hidden"},
        Sample{3.0, 0.5, "half-out"}, Sample{3.375, 1, "restored"}, Sample{1.625, 0, "seek-back"}};
    frame.render.backgroundPolicy = BackgroundPolicy::OpaqueBlack;
    renderer.setLayerFlags(HudLayer);
    auto reference = frame;
    reference.vig = {};
    renderer.setFrameState(reference);
    QString error;
    const auto draw = [&](double t) {
        renderer.applyExportFrameTick(t, true, true, true, 0, 60);
        return renderer.renderFrame(&error);
    };
    std::array<Brightness, samples.size()> full;
    for (size_t i = 0; i < samples.size(); ++i) {
        full[i] = measure(draw(samples[i].second));
        if (!check(full[i].panel > 10000 && full[i].center > 10000,
                   label + " unmarked panel and center must both be visible " + error)) return false;
    }
    PreviewQuickHudLayer hud;
    hud.setRuntime(&live);
    renderer.setFrameState(frame);
    bool ok = true;
    for (size_t i = 0; i < samples.size(); ++i) {
        const auto& sample = samples[i];
        const QString name = label + "-" + QString::fromLatin1(sample.name);
        live.setPlayheadSeconds(sample.second);
        const auto image = draw(sample.second);
        if (!check(!image.isNull(), name + " " + error)) return false;
        if (!output.isEmpty()) ok &= check(image.save(QDir(output).filePath(name + ".png")), name + " write");
        const auto seen = measure(image);
        const double panel = seen.panel / full[i].panel;
        const double center = seen.center / full[i].center;
        QTextStream(stdout) << name << " panel=" << panel << " center=" << center << Qt::endl;
        ok &= check(qAbs(panel - sample.alpha) < 0.04 && qAbs(center - sample.alpha) < 0.04
            && qAbs(hud.vigOpacity() - sample.alpha) < 1e-6
            && qAbs(live.sceneFrameStateSnapshot()->vigOpacity() - sample.alpha) < 1e-6,
            name + " live and rendered HUD/center must track the same beat");
    }

    auto marked = frame;
    marked.render.showHandOrderWatermark = true;
    renderer.setFrameState(marked);
    const auto watermark = draw(1.625);
    renderer.setLayerFlags(0);
    const auto watermarkOnly = draw(1.625);
    ok &= check(!watermark.isNull() && watermark == watermarkOnly && measure(watermark).total > 1000,
                label + " a shared HUD texture keeps only its watermark during focus");

    // At 1.625 s the next tap is 125 ms from the line. Only auxiliaries disappear.
    const auto assets = miacode::preview::runtime::PreviewSceneAssetLoader::load(
        QStringLiteral(MIACODE_SOURCE_ROOT "/assets/skin/skinSD"), PreviewOutlineVariant::Line);
    frame.skin = assets.skinAssets;
    frame.assets = assets.assetState;
    ++frame.sceneContentRevision;
    if (!output.isEmpty()) {
        // Keep the isolated measurements above separate from the full gameplay samples.
        auto stage = frame;
        stage.render.showHandOrderWatermark = true;
        renderer.setLayerFlags(BackdropLayer | HeadLayer | HudLayer);
        renderer.setFrameState(stage);
        for (const auto& sample : samples) {
            const auto name = label + "-stage-" + QString::fromLatin1(sample.name) + ".png";
            const auto image = draw(sample.second);
            ok &= check(!image.isNull() && image.save(QDir(output).filePath(name)), name + " " + error);
        }
        if (stage.render.videoHudVersion) {
            // Use the same synthetic band levels, chart and time for each style.
            auto spectrum = std::make_shared<AudioSpectrum>();
            spectrum->durationSeconds = 4.0;
            AudioSpectrum::Bands levels;
            for (int i = 0; i < AudioSpectrum::kBands; ++i)
                levels[i] = 0.5f + 0.28f * std::sin(i * 0.4f) + 0.18f * std::cos(i * 1.1f);
            spectrum->frames.assign(4 * AudioSpectrum::kFramesPerSecond, levels);
            stage.spectrum = spectrum;
            stage.beatDrops = {{0.25, 3.5}};
            stage.render.showHandOrderWatermark = false;
            stage.render.layoutSquareScale = 0.90;
            const std::array names{"bars", "ribbon", "peaks"};
            for (int style = 0; style < int(names.size()); ++style) {
                stage.render.effects.dropSpectrum = {true, style, 100};
                renderer.setFrameState(stage);
                const auto image = draw(0.625);
                const auto name = QStringLiteral("spectrum-%1.png").arg(QLatin1String(names[style]));
                ok &= check(!image.isNull() && image.save(QDir(output).filePath(name)), name + " " + error);
            }
        }
    }
    renderer.setFrameState(frame);
    renderer.setLayerFlags(BackdropLayer | HeadLayer | HudLayer);
    const QImage focus = draw(1.625);
    frame.vig = {};
    frame.render.centerDisplayMode = CenterDisplayMode::Off;
    renderer.setFrameState(frame);
    renderer.setLayerFlags(BackdropLayer | HeadLayer);
    const QImage gameplay = draw(1.625);
    renderer.setLayerFlags(BackdropLayer);
    const QImage ring = draw(1.625);
    ok &= check(!focus.isNull() && !ring.isNull() && focus == gameplay && gameplay != ring
                && measure(ring).total > 10000,
                label + " focus preserves the rendered tap and judgement line " + error);
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    if (!miacode::testing::prepareRenderPlatform()) return 2;
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QGuiApplication app(argc, argv);
    Q_INIT_RESOURCE(fonts);
    const QString output = app.arguments().value(1);
    if (!output.isEmpty() && !QDir().mkpath(output)) return 1;
    miacode::ChartWorkspace workspace;
    miacode::AnalysisService analysis(workspace);
    analysis.setDiagnosticsDeferred(true);
    const auto waitForParse = [&] {
        const auto id = workspace.snapshot();
        return check(QTest::qWaitFor([&] {
            const auto& parsed = analysis.parsedSnapshot();
            return parsed.available && parsed.revision == id.revision
                && parsed.documentOpenGeneration == id.documentOpenGeneration
                && parsed.difficultyId == id.activeDifficultyId;
        }, 10000), "fast parse of the active unsaved revision");
    };
    const auto plain = chart("|| before", "|| after");
    if (!workspace.openSource(QStringLiteral("&title=Vig\n&first=0.25\n&lv_5=12\n&inote_5=") + plain
            + QStringLiteral("\n&lv_6=13\n&inote_6=(120){4}\n||Vig\n1,2,\nE\n"), {}, 5).accepted
        || !waitForParse()) return 1;
    const auto original = analysis.parsedSnapshot();
    PreviewRuntime live;
    live.setNoteMarkers(original.previewState.shiftedNoteMarkers);
    auto stats = std::make_shared<PreviewProgressStatsCache>();
    stats->rebuild(original.previewState.shiftedNoteMarkers);
    live.setProgressStatsCache(stats);
    live.setVisualAidChartTiming(original.parseResult, 4, original.firstSeconds);
    live.setShowChartInfoHud(true);
    live.setShowObjectStatsHud(true);
    live.setChartInfo("Vig", "Artist", "MAS 12", "Designer");
    live.setCenterDisplayMode(CenterDisplayMode::AchievementDxPlus);
    PreviewQuickExportSession renderer;
    renderer.setFrameSize({960, 540});
    QString error;
    if (!renderer.initialize(QSurfaceFormat(), nullptr, &error)) {
        check(false, error);
        return 1;
    }
    bool ok = true;
    for (bool paired : {false, true}) {
        const auto edited = paired ? chart("||Vig", "||Vig") : chart("||VIG IN", "||VIG OUT");
        if (!workspace.replaceActiveDifficultyChart(edited).accepted || !waitForParse()) return 1;
        const auto parsed = analysis.parsedSnapshot();
        ok &= check(workspace.snapshot().dirty && parsed.chartText == edited
                    && parsed.parseResult.vigCues.size() == 2
                    && parsed.previewState.shiftedNoteMarkers.size() == 7
                    && parsed.previewState.noteMarkerSignature == original.previewState.noteMarkerSignature,
                    "comment-only edit changes the cues without moving any note");
        live.refreshPlayingVig(parsed.parseResult, parsed.firstSeconds);
        live.setPlayheadSeconds(1.625);
        ok &= check(live.frameStateSnapshot()->vigOpacity() == 0, "cue edit reaches active playback");
        live.setVisualAidChartTiming(parsed.parseResult, 4, parsed.firstSeconds);
        auto frame = *live.frameStateSnapshot();
        if (paired) {
            VideoExportSnapshot snapshot;
            snapshot.chartTextUtf8 = workspace.document().toText();
            snapshot.difficultyId = 5;
            snapshot.outputPath = QStringLiteral("vig.mp4");
            snapshot.contentDurationSeconds = 4.0;
            VideoExportTask task;
            if (!buildVideoExportTaskFromSnapshot(snapshot, &task, &error)) {
                check(false, error);
                return 1;
            }
            applyVideoExportChartData(frame, task, task.infoStyle, task.noteMarkers, {});
            frame.render.videoHudVersion = miacode::chart_version::Version{miacode::chart_version::Family::Prism, true};
            live.setVideoHudVersion(frame.render.videoHudVersion);
            frame.videoHudLogo = live.frameStateSnapshot()->videoHudLogo;
        }
        ok &= verifyFrames(renderer, live, frame, paired ? "paired-ex" : "legacy-normal", output);
        live.refreshPlayingVig(original.parseResult, original.firstSeconds + 0.5);
        ok &= check(live.frameStateSnapshot()->vigOpacity() == 0, "a changed offset waits for the next full install");
        live.refreshPlayingVig(original.parseResult, original.firstSeconds);
        ok &= check(live.frameStateSnapshot()->vigOpacity() == 1, "removing cues restores the current live frame");
    }
    if (!workspace.selectDifficulty(6) || !waitForParse()) return 1;
    const auto& next = analysis.parsedSnapshot();
    live.setVisualAidChartTiming(next.parseResult, 4, next.firstSeconds);
    ok &= check(next.parseResult.vigCues.isEmpty() && live.frameStateSnapshot()->vigOpacity() == 1,
                "a lone Vig on another difficulty stays inactive");
    renderer.invalidate();
    return ok ? 0 : 1;
}
