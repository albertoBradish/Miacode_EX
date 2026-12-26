#include "tools/RenderSpecPlatform.h"
#include "core/scene/AudioSpectrum.h"
#include "core/scene/BeatEvents.h"
#include "core/scene/PreviewLayerOrder.h"
#include "export/session/ExportQuickChartPair.h"
#include "export/session/PreviewQuickD3D11ExportSession.h"
#include "export/session/PreviewQuickExportSession.h"
#include "export/video_export/VideoExportQuickRenderBackend.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTextStream>
#include <QTemporaryDir>
#include <cmath>
#include <functional>
#include <memory>

namespace {

using Step = std::function<bool(QImage*, bool*, bool, QString*)>;

bool require(bool condition, const QString& message)
{
    if (!condition) QTextStream(stderr) << "FAIL: " << message << Qt::endl;
    return condition;
}

bool verifyBackgroundResolution()
{
    QTemporaryDir fixture(QDir::current().filePath(QStringLiteral("video-background-spec-XXXXXX")));
    if (!fixture.isValid()) return false;
    QImage skin(8, 8, QImage::Format_RGBA8888);
    skin.fill(Qt::white);
    for (const QString& name : {QStringLiteral("tap.png"), QStringLiteral("hold.png"), QStringLiteral("star.png")}) {
        if (!skin.save(fixture.filePath(name))) return false;
    }
    const QString badPvPath = fixture.filePath(QStringLiteral("pv.mp4"));
    QFile badPv(badPvPath);
    if (!badPv.open(QIODevice::WriteOnly) || badPv.write("corrupt PV") != 10) return false;
    badPv.close();

    VideoExportTask task;
    task.skinDirectory = fixture.path();
    task.chartPath = fixture.filePath(QStringLiteral("maidata.txt"));
    task.outlineVariant = PreviewOutlineVariant::None;
    const QSize size(96, 64);
    VideoExportQuickRenderBackend backend;
    QString error;
    bool ok = require(!backend.bootstrap(task, badPvPath, {}, {}, size, &error) && !error.isEmpty(),
        QStringLiteral("the invalid PV fails when the decoder opens it"));
    task.muriRenderOptions.renderMode = RenderMode::Debug;
    ok &= require(backend.bootstrap(task, badPvPath, {}, {}, size, &error),
        QStringLiteral("debug mode does not open the invalid PV: %1").arg(error));
    task.muriRenderOptions.renderMode = RenderMode::Native;
    task.encoding.mode = miacode::video_export::VideoRateMode::FileSize;
    task.encoding.sizeLimitMb = 30;
    task.includePv = false;
    ok &= require(backend.bootstrap(task, badPvPath, {}, {}, size, &error),
        QStringLiteral("the PV checkbox independently suppresses decoding at 30 MB: %1").arg(error));
    return ok;
}

bool verifiesTransparentPixels(const QImage& frame)
{
    if (frame.isNull() || frame.format() != QImage::Format_RGBA8888_Premultiplied) return false;
    const int x = frame.width() / 2;
    const auto* pixel = frame.constScanLine(frame.height() / 2) + x * 4;
    // Half-opacity red is stored premultiplied exactly once.
    return frame.pixelColor(0, 0).alpha() == 0
        && std::abs(pixel[0] - 110) <= 2 && std::abs(pixel[1] - 16) <= 2
        && std::abs(pixel[2] - 8) <= 2 && std::abs(pixel[3] - 128) <= 1;
}

template <typename Session>
bool verify(Session& session, const Step& step, bool pipelined)
{
    const QSize size(96, 64);
    session.setFrameSize(size);
    session.setLayerFlags(miacode::preview::scene::BackdropLayer);
    miacode::preview::scene::PreviewFrameState state;
    QImage sprite(8, 8, QImage::Format_RGBA8888_Premultiplied);
    sprite.fill(QColor(220, 32, 16, 128));
    state.assets.outlineImage = sprite;
    state.render.backgroundPolicy = BackgroundPolicy::Transparent;
    state.media.stageMediaAvailable = true;
    session.setFrameState(state);

    QImage background(size, QImage::Format_RGBA8888);
    background.fill(Qt::green);
    session.setBackgroundFrame(background, true, false, 1.0);
    QString error;
    const QImage transparent = session.renderFrame(&error);
    bool ok = require(verifiesTransparentPixels(transparent),
        QStringLiteral("the transparent framebuffer ignores stage media and keeps premultiplied pixels: %1").arg(error));
    if (pipelined) {
        QImage completed;
        bool ready = false;
        bool completedOk = step(&completed, &ready, false, &error);
        for (int n = 0; n < 4 && completedOk && !ready; ++n) {
            completedOk = step(&completed, &ready, true, &error);
        }
        ok &= require(completedOk && ready && verifiesTransparentPixels(completed),
            QStringLiteral("pipelined readback preserves alpha and premultiplication: %1").arg(error));
    }

    state.render.backgroundPolicy = BackgroundPolicy::OpaqueBlack;
    session.setFrameState(state);
    session.setBackgroundFrame(background, true, false, 1.0);
    const QImage black = session.renderFrame(&error);
    if (!require(!black.isNull(), QStringLiteral("the opaque framebuffer renders: %1").arg(error))) return false;
    const QColor composite = black.pixelColor(black.width() / 2, black.height() / 2);
    ok &= require(black.pixelColor(0, 0) == QColor(Qt::black) && composite.alpha() == 255
            && std::abs(composite.red() - 110) <= 2 && std::abs(composite.green() - 16) <= 2,
        QStringLiteral("debug black is opaque, discards media and composites the chart layer once"));

    // A translucent skin exposes even a faint leak through the judgement ring.
    const QSize beatSize(512, 360);
    session.setFrameSize(beatSize);
    auto beatState = state;
    beatState.timingPoints = {{0.0, 0.0, 120.0}, {0.5, 1.0, 60.0}};
    beatState.playheadSeconds = 0.55;
    beatState.render.layoutSquareScale = 0.9;
    using namespace miacode::chart_version;
    beatState.render.videoHudVersion = Version{Family::Festival, false};
    const auto renderBeat = [&] {
        session.setFrameState(beatState);
        return session.renderFrame(&error);
    };
    const auto plain = renderBeat();
    if (!require(plain.size() == beatSize, error)) return false;
    using miacode::preview::scene::AudioSpectrum;
    using miacode::preview_video::PreviewEffects;
    auto& effects = beatState.render.effects;
    effects.beat = {true, 2, 100};
    ok &= require(renderBeat() == plain, QStringLiteral("no spectrum means no bars even on a chart beat"));
    auto spectrum = std::make_shared<AudioSpectrum>();
    spectrum->durationSeconds = 1.0;
    spectrum->frames.resize(AudioSpectrum::kFramesPerSecond);
    for (int i = 20; i < 35; ++i) spectrum->frames[i].fill(0.8f);
    beatState.spectrum = spectrum;
    effects.beatTrigger = PreviewEffects::Continuous;
    for (int style : {0, 1, 2}) {
        beatState.render.effects.beat = {true, style, 100};
        const auto pulse = renderBeat();
        if (!require(pulse.size() == beatSize && pulse != plain,
            QStringLiteral("beat style %1 draws in the outer background").arg(style))) return false;
        for (int y = 0; y < beatSize.height(); ++y) {
            for (int x = 0; x < beatSize.width(); ++x) {
                const double dx = x + 0.5 - beatSize.width() * 0.5;
                const double dy = y + 0.5 - beatSize.height() * 0.5;
                if (dx * dx + dy * dy <= 163 * 163 && pulse.pixel(x, y) != plain.pixel(x, y))
                    return require(false, QStringLiteral("beat affected the skin or its AA fringe"));
            }
        }
        beatState.playheadSeconds = 0.95;
        const auto offBeat = renderBeat();
        beatState.playheadSeconds = 0.55;
        ok &= require(!offBeat.isNull() && offBeat != pulse && renderBeat() == pulse,
            QStringLiteral("beat animation follows chart time and is seek-stable"));
        beatState.render.videoHudVersion = Version{Family::Prism, false};
        const auto differentVersion = renderBeat();
        ok &= require(!differentVersion.isNull() && differentVersion != pulse,
            QStringLiteral("beat colors follow the EX version palette"));
        beatState.render.videoHudVersion = Version{Family::Festival, false};
        beatState.render.effects.beat.intensity = 0;
        ok &= require(renderBeat() == plain, QStringLiteral("zero beat strength restores every pixel"));
    }

    effects.beat = {true, 2, 100};
    const auto bars = renderBeat();
    effects.beatTrigger = PreviewEffects::Drop;
    effects.beatInterval = 4;
    beatState.timingPoints.clear();
    ok &= require(!bars.isNull() && bars != plain && renderBeat() == bars,
        QStringLiteral("spectrum ignores BPM, Drop and beat interval"));
    effects.beat.intensity = 35;
    const auto dim = renderBeat();
    ok &= require(!dim.isNull() && dim != bars && dim != plain, QStringLiteral("spectrum obeys effect strength"));
    beatState.playheadSeconds = 0.95;
    ok &= require(renderBeat() == plain, QStringLiteral("silent spectrum frames leave no residual bars"));
    auto single = std::make_shared<AudioSpectrum>();
    single->durationSeconds = 1;
    single->frames.resize(1);
    single->frames.front()[27] = 1;
    beatState.spectrum = single;
    effects.beat.intensity = 100;
    const auto mirrored = renderBeat();
    if (!require(mirrored.size() == beatSize, error)) return false;
    QRect barLeft, barRight;
    for (int y = 0; y < beatSize.height(); ++y) {
        for (int x = 0; x < beatSize.width(); ++x) {
            if (mirrored.pixel(x, y) == plain.pixel(x, y)) continue;
            if (x < beatSize.width() / 2) barLeft |= QRect(x, y, 1, 1);
            else barRight |= QRect(beatSize.width() - 1 - x, y, 1, 1);
        }
    }
    ok &= require(!barLeft.isEmpty() && !barRight.isEmpty() && barLeft.height() <= 4 && barRight.height() <= 4
        && (barLeft.center() - barRight.center()).manhattanLength() <= 2,
        QStringLiteral("a single band draws exactly one mirrored pair"));

    TimelineNoteMarker hit;
    hit.type = QStringLiteral("tap");
    hit.second = 0.55;
    hit.isBreak = true;
    beatState.beatEvents = miacode::preview::scene::buildBeatEvents({hit});
    beatState.spectrum.reset();
    beatState.timingPoints = {{0, 0, 120}};
    for (int style : {0, 1}) {
        effects.beat.style = style;
        for (int trigger : {PreviewEffects::Break, PreviewEffects::Drop, PreviewEffects::Chart, PreviewEffects::Smart}) {
            effects.beatTrigger = trigger;
            beatState.beatDrops = {{0.55, 0.85}, {2.0, 2.5}};
            beatState.playheadSeconds = 0.55;
            const auto active = renderBeat();
            beatState.playheadSeconds = 0.54;
            ok &= require(active.size() == beatSize && active != plain && renderBeat() == plain,
                QStringLiteral("event/Drop onset is inclusive with no preceding light"));
            beatState.playheadSeconds = 1.25;
            ok &= require(renderBeat() == plain, QStringLiteral("event/Drop effect stops in blank sections"));
            beatState.playheadSeconds = 0.55;
            ok &= require(renderBeat() == active, QStringLiteral("backward seek restores the event frame"));
        }
    }

    effects = {};
    effects.dropFlash = {true, 0, 100};
    beatState.beatDrops = {{0.4, 0.8}, {1.5, 2.2}};
    beatState.playheadSeconds = 0.4;
    const auto entry = renderBeat();
    beatState.playheadSeconds = 0.79;
    ok &= require(!entry.isNull() && entry != plain && renderBeat() == plain,
        QStringLiteral("entry flash decays once without needing audio"));
    beatState.playheadSeconds = 1.5;
    ok &= require(renderBeat() == entry, QStringLiteral("second Drop restarts the same entry envelope"));
    effects.dropFlash.enabled = false;
    effects.dropSpectrum = {true, 0, 100};
    beatState.playheadSeconds = 0.55;
    ok &= require(renderBeat() == plain, QStringLiteral("missing audio never generates synthetic Drop bars"));
    beatState.spectrum = spectrum;
    const auto edges = renderBeat();
    effects.dropSpectrum.style = PreviewEffects::Ribbon;
    const auto ribbon = renderBeat();
    effects.dropSpectrum.style = PreviewEffects::Peaks;
    const auto peaks = renderBeat();
    if (!require(edges.size() == beatSize && entry.size() == beatSize && ribbon.size() == beatSize
        && peaks.size() == beatSize && ribbon != plain && peaks != plain && peaks != edges
        && ribbon != edges && ribbon != peaks, QStringLiteral("three Drop styles have distinct silhouettes"))) return false;
    effects.dropSpectrum.style = PreviewEffects::Bars;
    bool top = false, bottom = false;
    for (int y = 0; y < beatSize.height(); ++y) {
        for (int x = 0; x < beatSize.width(); ++x) {
            const bool bar = edges.pixel(x, y) != plain.pixel(x, y);
            top |= bar && y < 10;
            bottom |= bar && y >= beatSize.height() - 10;
            const double dx = x + 0.5 - beatSize.width() / 2.0;
            const double dy = y + 0.5 - beatSize.height() / 2.0;
            if (dx * dx + dy * dy <= 163 * 163 && (bar || entry.pixel(x, y) != plain.pixel(x, y)
                || ribbon.pixel(x, y) != plain.pixel(x, y) || peaks.pixel(x, y) != plain.pixel(x, y)))
                return require(false, QStringLiteral("Drop overlay leaked into the playfield"));
        }
    }
    beatState.playheadSeconds = 0.8;
    ok &= require(top && bottom && renderBeat() == plain, QStringLiteral("top and bottom bars stop at Drop end"));
    beatState.playheadSeconds = 0.55;
    ok &= require(renderBeat() == edges, QStringLiteral("Drop spectrum is identical after a seek"));

    // The flash has a blue channel of 255, so its blue on black measures its opacity.
    beatState.playheadSeconds = 0.5;
    const auto barsOnly = renderBeat();
    effects.dropSpectrum.enabled = false;
    effects.dropFlash.enabled = true;
    const auto flashOnly = renderBeat();
    effects.dropSpectrum.enabled = true;
    const auto combinedDrop = renderBeat();
    if (!require(!barsOnly.isNull() && !flashOnly.isNull() && !combinedDrop.isNull(), error)) return false;
    const int flashBlue = flashOnly.pixelColor(2, 1).blue();
    const int barBlue = barsOnly.pixelColor(2, 1).blue();
    ok &= require(flashBlue > 20 && barBlue > 10 && std::abs(combinedDrop.pixelColor(2, 1).blue()
        - (flashBlue + barBlue * (1.0 - flashBlue / 255.0))) <= 3,
        QStringLiteral("entry flash composites over spectrum, not under it"));
    effects.dropFlash.enabled = false;
    beatState.render.videoHudVersion.reset();
    const auto defaultBars = renderBeat();
    ok &= require(!defaultBars.isNull() && defaultBars != barsOnly && defaultBars != plain,
        QStringLiteral("default palette and EX both render Drop bars without a PV"));
    beatState.render.backgroundPolicy = BackgroundPolicy::Normal;
    beatState.assets.outlineImage.fill(Qt::red);
    session.setFrameState(beatState);
    session.setBackgroundFrame(background, true, true, 1.0);
    const auto overMedia = session.renderFrame(&error);
    if (!require(!overMedia.isNull(), error)) return false;
    const auto mixed = overMedia.pixelColor(2, 1);
    ok &= require(mixed.red() > 10 && mixed.green() >= 120 && mixed.green() < 255
        && overMedia.pixelColor(98, 20) == QColor(Qt::red),
        QStringLiteral("Drop is translucent above green media and below the opaque skin"));

    // Exercise the same slot as IntroOverlay without loading banner assets.
    QTemporaryDir fixture(QDir::current().filePath(QStringLiteral("drop-overlay-spec-XXXXXX")));
    if (!fixture.isValid()) return false;
    QFile overlay(fixture.filePath(QStringLiteral("Intro.qml")));
    if (!overlay.open(QIODevice::WriteOnly)) return false;
    overlay.write(R"(import QtQuick
Item {
    property int frame: 0
    property bool chartPreviewMode: false
    property bool stagePreviewHold: frame < 10
    property size dropViewport
    Item {
        objectName: "introDropSlot"
        anchors.centerIn: parent
        width: parent.dropViewport.width
        height: parent.dropViewport.height
        visible: parent.stagePreviewHold && !parent.chartPreviewMode
    }
})");
    overlay.close();
    if (!require(session.setupIntroOverlay(QUrl::fromLocalFile(overlay.fileName()), &error), error)) return false;
    session.setIntroBannerData({}, {}, {}, {}, {{"chartPreviewMode", true}});
    for (const QSize output : {QSize(960, 540), QSize(480, 480)}) {
        session.setFrameSize(output);
        auto intro = beatState;
        intro.assets.outlineImage = {};
        intro.render.layoutSquareScale = 0.95;
        intro.render.effects = {};
        intro.render.effects.dropFlash = {true, 0, 100};
        intro.render.effects.dropSpectrum = {true, PreviewEffects::Ribbon, 100};
        const auto draw = [&](double second) {
            intro.playheadSeconds = second;
            session.setFrameState(intro);
            session.setBackgroundFrame(background, true, true, 1.0);
            return session.renderFrame(&error);
        };
        session.setIntroFrame(2, true);
        const auto clear = draw(0.2);
        const auto flash = draw(0.4);
        intro.render.effects.dropFlash.enabled = false;
        const auto wave = draw(0.55);
        if (!require(clear.size() == output && flash.size() == output && wave.size() == output, error)) return false;
        const int w = output.width(), h = output.height();
        for (int y : {1, h - 2}) {
            for (int x : {2, w / 4, w / 2 - 2, w / 2 + 2, w - 3}) {
                ok &= require(flash.pixel(x, y) != clear.pixel(x, y) && wave.pixel(x, y) != clear.pixel(x, y),
                    QStringLiteral("chart intro Drop reaches both edges across the card and chart"));
            }
        }
        const int radius = qRound(w * 0.95 / 4);
        for (int y : {h / 2 - radius + 1, h / 2 + radius - 2}) {
            const int x = 3 * w / 4;
            ok &= require(flash.pixel(x, y) == clear.pixel(x, y) && wave.pixel(x, y) == clear.pixel(x, y),
                QStringLiteral("the intro protects the actual right-hand ring"));
        }
        intro.render.effects = {};
        intro.vig = miacode::preview::scene::PreviewVig({{0, true}, {4, false}});
        const auto dark = draw(0.55);
        ok &= require(!dark.isNull() && dark.pixelColor(1, h / 2).green() < 60
            && dark.pixelColor(w / 2, h / 2) == clear.pixelColor(w / 2, h / 2),
            QStringLiteral("intro Vig uses the full background without a center seam"));
        session.setIntroFrame(10, true);
        const auto full = draw(0.55);
        ok &= require(!full.isNull() && full.pixelColor(1, h / 2).green() < 60
            && full.pixelColor(w / 2, h / 2).green() > 150,
            QStringLiteral("the wipe restores the main playfield geometry"));
    }
    session.setIntroFrame(0, false);
    session.setIntroBannerData({}, {}, {}, {}, {{"chartPreviewMode", false}});
    session.setBackgroundFrame({}, false, false, 1.0);

    // Distinct synthetic outlines expose duplicated, stretched or misaligned panels.
    state.assets.outlineImage.fill(Qt::red);
    state.render.layoutSquareScale = 0.8;
    session.setFrameState(state);
    auto second = state;
    second.assets.outlineImage.fill(Qt::blue);
    session.setSecondFrameState(second);
    using miacode::video_export::chartPairLayout;
    for (const QSize output : {QSize(360, 360), QSize(480, 360), QSize(854, 480), QSize(360, 640)}) {
        session.setFrameSize(output);
        const auto [a, b] = chartPairLayout(output, false);
        const auto intro = chartPairLayout(output, true);
        ok &= require(!a.intersects(b) && a.united(b) == QRect(QPoint(), output)
            && !intro.first.intersects(intro.second)
            && intro.first.united(intro.second) == QRect(output.width() / 2, 0, output.width() / 2, output.height()),
            QStringLiteral("both charts partition the whole stage or the intro's right half"));
        const auto frame = session.renderFrame(&error);
        if (!require(frame.size() == output, QStringLiteral("paired render size: %1").arg(error))) return false;
        const int side = qMin(a.width(), a.height());
        const auto squareAt = [&](QPoint center, QColor color) {
            return frame.pixelColor(center) == color
                && frame.pixelColor(center + QPoint(side / 3, 0)) == color
                && frame.pixelColor(center + QPoint(0, side / 3)) == color
                && frame.pixelColor(center + QPoint(side * 45 / 100, 0)) == QColor(Qt::black)
                && frame.pixelColor(center + QPoint(0, side * 45 / 100)) == QColor(Qt::black);
        };
        ok &= require(squareAt(a.center(), Qt::red) && squareAt(b.center(), Qt::blue),
            QStringLiteral("paired playfields remain centered and square at %1x%2")
                .arg(output.width()).arg(output.height()));
    }
    {
        auto a = beatState;
        a.render.backgroundPolicy = BackgroundPolicy::OpaqueBlack;
        a.render.effects.dropSpectrum.style = PreviewEffects::Ribbon;
        auto b = a;
        b.beatDrops.clear();
        session.setFrameSize(QSize(854, 480));
        session.setSecondFrameState(b);
        session.setFrameState(a);
        session.setBackgroundFrame({}, false, false, 1.0);
        const auto duo = session.renderFrame(&error);
        if (!require(duo.size() == QSize(854, 480), error)) return false;
        ok &= require(duo.pixelColor(3, 1) != QColor(Qt::black) && duo.pixelColor(430, 1) == QColor(Qt::black),
            QStringLiteral("two charts share audio without sharing the active Drop interval"));
    }
    // Use different scene and HUD times. The two HUDs must both honor the
    // override, in the same local coordinates, with either information style.
    session.setFrameSize(QSize(854, 480));
    session.setLayerFlags(miacode::preview::scene::HudLayer);
    for (const QString& style : {QStringLiteral("default"), QStringLiteral("auto")}) {
        state.render.videoHudVersion = miacode::chart_version::resolveVideoHudStyle(style, {});
        session.setFrameState(state);
        session.setSecondFrameState(state);
        session.applyExportFrameTick(3.0, true, false, true, 0, 0.0, 1.25);
        const auto before = session.renderFrame(&error);
        session.applyExportFrameTick(3.0, true, false, true, 0, 0.0, 8.75);
        const auto after = session.renderFrame(&error);
        if (!require(!before.isNull() && !after.isNull(), error)) return false;
        const auto changes = [&](const QRect& region) {
            QRect bounds;
            for (int y = 0; y < region.height(); ++y) {
                for (int x = 0; x < region.width(); ++x) {
                    const QPoint point = region.topLeft() + QPoint(x, y);
                    if (before.pixel(point) != after.pixel(point)) bounds |= QRect(x, y, 1, 1);
                }
            }
            return bounds;
        };
        const auto [left, right] = chartPairLayout(before.size(), false);
        const auto leftChanges = changes(left);
        const auto rightChanges = changes(right);
        ok &= require(!leftChanges.isEmpty() && !rightChanges.isEmpty()
            && (leftChanges.center() - rightChanges.center()).manhattanLength() <= 2,
            QStringLiteral("both %1 HUD clocks advance in the same local position").arg(style));
    }
    session.setChartLayersVisible(false);
    state.render.backgroundPolicy = BackgroundPolicy::Normal;
    session.setFrameState(state);
    session.setBackgroundFrame(background, true, true, 1.0);
    const auto pv = session.renderFrame(&error);
    ok &= require(!pv.isNull() && pv.pixelColor(1, 1) == QColor(Qt::green)
        && pv.pixelColor(pv.width() - 2, pv.height() - 2) == QColor(Qt::green),
        QStringLiteral("one full-frame intro background replaces both playfields"));

    state.render.effects.dropFlash = {true, 0, 100};
    state.render.effects.dropSpectrum = {true, PreviewEffects::Ribbon, 100};
    state.spectrum = spectrum;
    state.beatDrops = {{0.4, 0.8}};
    session.setFrameState(state);
    session.setBackgroundFrame(background, true, true, 1.0);
    session.setIntroFrame(2, true);
    session.applyExportFrameTick(0.2, false, false, true, 0, 0.0);
    const auto beforeDrop = session.renderFrame(&error);
    session.applyExportFrameTick(0.4, false, false, true, 0, 0.0);
    const auto entered = session.renderFrame(&error);
    session.applyExportFrameTick(0.6, false, false, true, 0, 0.0);
    const auto withRibbon = session.renderFrame(&error);
    state.render.effects.dropSpectrum.style = PreviewEffects::Peaks;
    state.playheadSeconds = 0.6;
    session.setFrameState(state);
    session.setBackgroundFrame(background, true, true, 1.0);
    const auto withPeaks = session.renderFrame(&error);
    ok &= require(!withRibbon.isNull() && !withPeaks.isNull() && withRibbon != withPeaks,
        QStringLiteral("PV intro follows the selected Drop style while the chart layers are hidden"));
    session.setIntroFrame(10, true);
    const auto covered = session.renderFrame(&error);
    ok &= require(!beforeDrop.isNull() && !entered.isNull() && entered != beforeDrop && covered == beforeDrop,
        QStringLiteral("PV intro shows a Drop under the card and clears it at the wipe"));
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    if (!miacode::testing::prepareRenderPlatform(false)) return 2;
    QQuickWindow::setDefaultAlphaBuffer(true);
    QGuiApplication app(argc, argv);
    QString error;
    bool ok = false;
    bool testedPipeline = false;
    if (app.arguments().contains(QStringLiteral("--d3d11"))) {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        PreviewQuickD3D11ExportSession session;
        if (!require(session.initialize(&error), error)) return 1;
        testedPipeline = session.supportsPipelinedReadback();
        ok = verify(session, [&](QImage* frame, bool* ready, bool drain, QString* detail) {
            return session.renderFramePipelinedStep(frame, ready, drain, detail);
        }, testedPipeline);
    } else {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
        PreviewQuickExportSession session;
        if (!require(session.initialize({}, nullptr, &error), error)) return 1;
        testedPipeline = session.supportsOffscreenPboReadback();
        ok = verify(session, [&](QImage* frame, bool* ready, bool drain, QString* detail) {
            return session.renderFramePboStep(frame, ready, drain, detail);
        }, testedPipeline);
    }
    ok &= verifyBackgroundResolution();
    if (ok) QTextStream(stdout) << "video_export_background_policy_spec ok; pipelined readback: "
        << (testedPipeline ? "tested" : "unsupported") << Qt::endl;
    return ok ? 0 : 1;
}
