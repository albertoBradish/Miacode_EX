#include "tools/RenderSpecPlatform.h"
#include "app/services/AnalysisService.h"
#include "core/scene/AudioSpectrum.h"
#include "core/video/ChartPairLayout.h"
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
        stage.render.backgroundPolicy = BackgroundPolicy::Normal;
        stage.media.stageMediaAvailable = true;
        QImage field(64, 64, QImage::Format_RGBA8888);
        field.fill(QColor(102, 156, 190));
        renderer.setLayerFlags(BackdropLayer | HeadLayer | HudLayer);
        renderer.setFrameState(stage);
        renderer.setBackgroundFrame(field, true, false, 1.0);
        for (const auto& sample : samples) {
            const auto name = label + "-stage-" + QString::fromLatin1(sample.name) + ".png";
            const auto image = draw(sample.second);
            ok &= check(!image.isNull() && image.save(QDir(output).filePath(name)), name + " " + error);
        }
        if (stage.render.videoHudVersion) {
            stage.render.backgroundPolicy = BackgroundPolicy::OpaqueBlack;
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

bool verifyEdges(PreviewQuickExportSession& renderer, const PreviewFrameState& source, const QString& output)
{
    // Feed a flat synthetic media frame through the production background item.
    // No HUD, notes or outline in this pass: measure the vignette alone.
    PreviewFrameState marked;
    marked.vig = source.vig;
    marked.timingPoints = source.timingPoints;
    marked.render.backgroundBrightnessInner = marked.render.backgroundBrightnessOuter = 1.0;
    marked.media.stageMediaAvailable = true;
    QImage media(64, 64, QImage::Format_RGBA8888);
    media.fill(QColor(220, 200, 184));
    renderer.setLayerFlags(BackdropLayer);
    QString error;
    bool ok = true;
    const auto draw = [&](double t, const QString& name = {}) {
        renderer.applyExportFrameTick(t, false, false, true, 0, 60);
        const auto image = renderer.renderFrame(&error);
        ok &= check(!image.isNull(), name + " " + error);
        if (!output.isEmpty() && !name.isEmpty())
            ok &= check(image.save(QDir(output).filePath(name + ".png")), name + " write");
        return image;
    };
    auto plain = marked;
    plain.vig = {};
    for (const QSize size : {QSize(540, 540), QSize(960, 540), QSize(1260, 540)}) {
        const QString prefix = QStringLiteral("edges-%1-").arg(size.width());
        renderer.setFrameSize(size);
        renderer.setFrameState(plain);
        renderer.setBackgroundFrame(media, true, false, 1.0);
        const auto baseline = draw(1.625);
        renderer.setFrameState(marked);
        renderer.setBackgroundFrame(media, true, false, 1.0);
        const auto cut = draw(1.625); // A partial export may start fully focused.
        const auto normal = draw(0.625, prefix + "before");
        const auto half = draw(1.0, prefix + "half-in");
        const auto full = draw(1.625, prefix + "full");
        const auto returning = draw(3.0, prefix + "half-out");
        const auto restored = draw(3.375, prefix + "restored");
        if (!ok) return false;
        ok &= check(baseline == normal && restored == normal && full == cut && half == returning
                    && full == draw(1.625), prefix + "seeking, cuts and recovery are deterministic");
        const int x = size.width() / 2, y = size.height() / 2;
        const int r = size.width() - 2, b = size.height() - 2;
        const QRect center(x - x / 5, y - y / 5, 2 * (x / 5), 2 * (y / 5));
        ok &= check(normal.pixelColor(x, y).red() > 190 && full.copy(center) == normal.copy(center)
                    && half.copy(center) == normal.copy(center), prefix + "central pixels unchanged");
        for (const auto p : {QPoint(1, y), QPoint(r, y), QPoint(x, 1), QPoint(x, b),
                             QPoint(1, 1), QPoint(r, 1), QPoint(1, b), QPoint(r, b)}) {
            const int base = normal.pixelColor(p).red();
            const int dim = full.pixelColor(p).red();
            const int mid = half.pixelColor(p).red();
            ok &= check(base > 190 && dim < base / 5 && dim > 0 && qAbs(2 * mid - base - dim) <= 4,
                        prefix + "smooth attenuation at each edge and corner");
        }
        for (int i = x + 1; i < size.width(); ++i) {
            const int delta = full.pixelColor(i - 1, y).red() - full.pixelColor(i, y).red();
            if (delta < -1 || delta > 4) {
                ok &= check(false, prefix + "abrupt edge in radial ramp");
                break;
            }
        }
        QTextStream(stdout) << prefix << "right " << normal.pixelColor(r, y).red() << " / "
            << half.pixelColor(r, y).red() << " / " << full.pixelColor(r, y).red()
            << " center " << full.pixelColor(x, y).red() << Qt::endl;
    }

    renderer.setFrameSize({960, 540});
    auto effects = marked;
    auto spectrum = std::make_shared<AudioSpectrum>();
    spectrum->durationSeconds = 4.0;
    AudioSpectrum::Bands bands;
    bands.fill(0.9f);
    spectrum->frames.assign(4 * AudioSpectrum::kFramesPerSecond, bands);
    effects.spectrum = spectrum;
    effects.beatDrops = {{1.5, 3.5}};
    effects.render.effects.dropSpectrum = {true, 0, 100};
    effects.render.effects.dropFlash = {true, 0, 100};
    effects.render.effects.beat = {true, 2, 100};
    renderer.setFrameState(effects);
    renderer.setBackgroundFrame(media, true, false, 1.0);
    const auto subdued = draw(1.625, "edges-effects-full");
    effects.vig = {};
    renderer.setFrameState(effects);
    renderer.setBackgroundFrame(media, true, false, 1.0);
    const auto bright = draw(1.625, "edges-effects-unmarked");
    if (!ok) return false;
    const QRect corner(0, 0, 96, 20);
    ok &= check(bright.pixelColor(4, 2) != media.pixelColor(0, 0)
                && measure(subdued.copy(corner)).total < measure(bright.copy(corner)).total * 0.1
                && subdued.pixel(480, 270) == bright.pixel(480, 270),
                "the vignette covers bright background effects but leaves the center clear");

    marked.media.stageMediaAvailable = false;
    renderer.setFrameState(marked);
    renderer.setBackgroundFrame({}, false, false, 1.0);
    const auto empty = draw(0.625);
    const auto focused = draw(1.625, "edges-no-media");
    if (!ok) return false;
    ok &= check(focused.pixelColor(1, 1).blue() < empty.pixelColor(1, 1).blue()
                && focused.pixel(480, 270) == empty.pixel(480, 270),
                "no-media stage retains its central disc and darkens the surrounding fill");
    auto transparent = marked;
    transparent.render.backgroundPolicy = BackgroundPolicy::Transparent;
    renderer.setFrameState(transparent);
    const auto alpha = draw(1.625);
    if (!ok) return false;
    ok &= check(alpha.pixelColor(1, 1).alpha() == 0 && alpha.pixelColor(480, 270).alpha() == 0,
                "transparent chart-only rendering remains transparent");

    // Each chart samples the same media, with its own local center and cue list.
    marked.media.stageMediaAvailable = true;
    for (const QSize size : {QSize(961, 540), QSize(540, 961)}) {
        const auto [a, b] = miacode::video_export::chartPairLayout(size, false);
        renderer.setFrameSize(size);
        renderer.setSecondFrameState(plain);
        renderer.setFrameState(marked);
        renderer.setBackgroundFrame(media, true, false, 1.0);
        const auto pair = draw(1.625, QStringLiteral("edges-pair-%1").arg(size.width()));
        if (!ok) return false;
        ok &= check(pair.pixelColor(a.center()).red() > 190 && pair.pixelColor(a.bottomRight()).red() < 30
                    && pair.pixelColor(b.topLeft()).red() > 190 && pair.pixelColor(b.center()).red() > 190,
                    "only A is focused, right up to the split");
        renderer.setSecondFrameState(marked);
        renderer.setFrameState(plain);
        renderer.setBackgroundFrame(media, true, false, 1.0);
        const auto reversed = draw(1.625);
        if (!ok) return false;
        ok &= check(reversed.pixelColor(a.bottomRight()).red() > 190
                    && reversed.pixelColor(b.topLeft()).red() < 30 && reversed.pixelColor(b.center()).red() > 190,
                    "only B is focused after reversing the pair");
    }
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
        if (paired) ok &= verifyEdges(renderer, frame, output);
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
