#include "core/scene/PreviewProgressStatsCache.h"
#include "core/chart/IntroConfig.h"
#include "core/scene/PreviewPreparedSceneCache.h"
#include "core/scene/PreviewHeadLayerState.h"
#include "core/video/PreviewFrameRatePolicy.h"
#include "preview/quick_scene/PreviewSwapCadence.h"
#include "preview/runtime/PreviewPresentPacing.h"
#include "preview/runtime/PreviewRuntime.h"

#include <QGuiApplication>
#include <QTextStream>

#include <limits>

using miacode::preview::scene::PreviewPreparedSceneCache;

namespace {

bool require(bool condition, const QString& message, QTextStream& err)
{
    if (!condition) {
        err << "FAIL: " << message << Qt::endl;
    }
    return condition;
}

QVector<TimelineNoteMarker> tapMarkers(int count)
{
    QVector<TimelineNoteMarker> markers;
    for (int index = 0; index < count; ++index) {
        TimelineNoteMarker marker;
        marker.type = QStringLiteral("tap");
        marker.second = 1.0 + index * 0.5;
        marker.lane = 1 + index % 8;
        marker.endLane = marker.lane;
        markers.append(marker);
    }
    return markers;
}

// Issue #48: each PreviewQuickSceneRoot keeps its own prepared cache keyed on
// (sceneContentRevision, sceneStorageGeneration). A root that cached an empty
// marker set must rebuild once the runtime publishes a chart, even when a
// non-releasing reset() sits between the two revisions.
bool verifyResetNeverReplaysACachedRevision(QTextStream& err)
{
    PreviewRuntime runtime;
    PreviewPreparedSceneCache rootCache;

    runtime.setNoteMarkers({});
    rootCache.sync(*runtime.frameStateSnapshot());
    bool ok = require(rootCache.headLayer().entries.isEmpty(),
                      QStringLiteral("root caches the empty marker set"), err);

    const quint64 revisionBeforeReset = runtime.frameState().sceneContentRevision;
    const quint64 generationBeforeReset = runtime.frameState().sceneStorageGeneration;
    runtime.reset(false);
    ok &= require(runtime.frameState().sceneStorageGeneration == generationBeforeReset,
                  QStringLiteral("non-releasing reset keeps the storage generation"), err);
    ok &= require(runtime.frameState().sceneContentRevision > revisionBeforeReset,
                  QStringLiteral("reset advances the scene revision instead of rewinding it (%1 -> %2)")
                      .arg(revisionBeforeReset)
                      .arg(runtime.frameState().sceneContentRevision), err);

    runtime.setNoteMarkers(tapMarkers(3));
    ok &= require(rootCache.sync(*runtime.frameStateSnapshot()),
                  QStringLiteral("root cache rebuilds for the chart published after reset"), err);
    ok &= require(rootCache.headLayer().entries.size() == 3,
                  QStringLiteral("rebuilt head layer holds the new chart's notes (got %1)")
                      .arg(rootCache.headLayer().entries.size()), err);
    return ok;
}

bool verifySetPlayheadIgnoresNonFiniteSeconds(QTextStream& err)
{
    PreviewRuntime runtime;
    runtime.setPlayheadSeconds(12.5);
    bool ok = true;
    for (double value : {std::numeric_limits<double>::quiet_NaN(),
                         std::numeric_limits<double>::infinity(),
                         -std::numeric_limits<double>::infinity()}) {
        runtime.setPlayheadSeconds(value);
        ok &= require(runtime.frameState().playheadSeconds == 12.5,
                      QStringLiteral("live playhead keeps its last finite value after %1").arg(value), err);
        runtime.setPlayheadSeconds(value, false);
        ok &= require(runtime.frameStateSnapshot()->playheadSeconds == 12.5,
                      QStringLiteral("published playhead keeps its last finite value after %1").arg(value), err);
    }
    runtime.setPlayheadSeconds(13.0);
    ok &= require(runtime.frameStateSnapshot()->playheadSeconds == 13.0,
                  QStringLiteral("finite playhead updates still apply"), err);
    return ok;
}

bool verifyPreviewCadence(QTextStream& err)
{
    using namespace miacode::preview::scene;
    bool ok = true;
    QVector<QPointF> reference;
    for (int fps : {0, 24, 30, 60}) {
        PreviewRuntime runtime;
        runtime.setTapFlowSpeed(1.0);
        runtime.setNoteMarkers(tapMarkers(1));
        PreviewRuntime::ExternalStageMediaState pv;
        pv.mediaType = PreviewExternalStageMediaType::Video;
        pv.hasVideoMedia = pv.videoPlaybackActive = true;
        miacode::preview_video::FrameRateGate gate;
        miacode::preview::PreviewSwapCadence cadence;
        PreviewPreparedSceneCache cache;
        PreviewLayerWindowCursor cursor;
        QVector<QPointF> centers;
        QImage tap(32, 32, QImage::Format_ARGB32_Premultiplied);
        tap.fill(Qt::white);
        for (int i = 0; i < 120; ++i) {
            const double now = i / 120.0;
            runtime.noteTickForProfiling();
            runtime.setPlayheadSeconds(now, false);
            const auto scene = runtime.sceneFrameStateSnapshot();
            if (fps && i % (120 / fps) == 0 && gate.accept(now, 0, 1, false)) {
                pv.playbackSecond = now;
                ++pv.videoFrameCountTotal;
                runtime.setExternalStageMediaState(pv, false);
            }
            runtime.requestFramePresentation();
            if (!require(scene && scene == runtime.sceneFrameStateSnapshot()
                    && scene->playheadSeconds == now && scene->tickCount == i + 1,
                    QStringLiteral("PV and presentation updates preserve the tick snapshot"), err)) return false;
            auto frame = *scene;
            frame.skin.tapImage = tap;
            if (cache.sync(frame)) cursor.reset();
            syncPreviewLayerWindowCursor(cache.headLayer(), now, &cursor);
            const PreviewActiveMarkerView active(frame.noteMarkers, cache.headLayer(), cursor);
            const auto heads = buildPreviewHeadLayerState(frame, active, QRectF(0, 0, 720, 720));
            if (!require(!heads.sprites.isEmpty(), QStringLiteral("tap is in flight"), err)) return false;
            const auto center = heads.sprites.first().center;
            ok &= require(centers.isEmpty() || center != centers.last(), QStringLiteral("tap advances every tick"), err);
            centers.append(center);
            cadence.stage(scene->playheadSeconds);
            cadence.recordSwap(i * 1'000'000'000LL / 120);
        }
        const auto window = cadence.takeWindow();
        ok &= require(pv.videoFrameCountTotal == fps && window.swaps == 120 && window.builds == 120
            && window.advances == 119 && !window.repeats && window.maxChartGapMs < 8.34,
            QStringLiteral("independent PV and 120 Hz chart cadence"), err);
        if (!fps) reference = centers;
        else ok &= require(centers == reference, QStringLiteral("PV cadence does not alter note positions"), err);
    }

    miacode::preview::PreviewSwapCadence cadence;
    cadence.stage(1.0);
    cadence.recordSwap(0);
    cadence.takeWindow();
    cadence.recordSwap(8'000'000);
    cadence.stage(1.0);
    cadence.recordSwap(16'000'000);
    cadence.stage(1.01);
    cadence.stage(1.05);
    cadence.recordSwap(50'000'000);
    cadence.stage(.2);
    cadence.recordSwap(58'000'000);
    const auto mixed = cadence.takeWindow();
    return require(mixed.swaps == 4 && mixed.builds == 3 && mixed.repeats == 1
        && mixed.advances == 1 && mixed.backwards == 1 && mixed.maxSwapGapMs == 34
        && mixed.maxChartGapMs == 50 && qAbs(mixed.maxStepMs - 50) < 1e-6,
        QStringLiteral("reuse, repeats, coalescing, stalls and seeks remain distinct across windows"), err) && ok;
}

bool verifyPresentPacing(QTextStream& err)
{
    constexpr qint64 slot = 4'166'667;
    miacode::preview::PreviewPresentPacing pacing(slot);
    qint64 now = 0;
    auto swap = [&](qint64 delta) {
        now += delta;
        pacing.presented(now);
    };
    for (int i = 0; i < 360; ++i) swap(i == 50 ? 3 * slot : slot);
    bool ok = require(!pacing.intervalNs() && !pacing.nextWaitNs(now),
        QStringLiteral("a single hitch must not cap healthy playback"), err);
    for (int i = 0; i < 240; ++i) swap(2 * slot);
    ok &= require(!pacing.intervalNs(), QStringLiteral("steady lower rate is not a burst"), err);
    for (int i = 0; i < 240; ++i) swap(i % 2 ? 8'000'000 : 2'000'000);
    const auto interval = pacing.intervalNs();
    ok &= require(interval > slot && interval <= 1'000'000'000 / 120,
        QStringLiteral("bound the response to repeated short and long swaps"), err);
    ok &= require(pacing.nextWaitNs(now) == 0
        && pacing.nextWaitNs(now + slot) == interval - slot
        && pacing.nextWaitNs(now + interval * 4) == 0,
        QStringLiteral("phase deadlines never chase a missed slot"), err);
    for (int i = 0; i < 9000; ++i) swap(pacing.intervalNs() ? pacing.intervalNs() : slot);
    ok &= require(!pacing.intervalNs(), QStringLiteral("recover full refresh when stable"), err);
    for (int i = 0; i < 240; ++i) swap(i % 2 ? 8'000'000 : 2'000'000);
    swap(100'000'000);
    return require(!pacing.intervalNs() && !pacing.nextWaitNs(now),
        QStringLiteral("a discontinuity releases presentation pacing"), err) && ok;
}

bool verifyPartnerPreview(QTextStream& err)
{
    using namespace miacode::preview::scene;
    PreviewRuntime runtime;
    runtime.setNoteMarkers(tapMarkers(3));
    auto firstStats = std::make_shared<PreviewProgressStatsCache>();
    firstStats->rebuild(runtime.frameState().noteMarkers);
    runtime.setProgressStatsCache(firstStats);
    auto b = std::make_shared<PreviewFrameState>();
    b->noteMarkers = tapMarkers(4);
    auto secondStats = std::make_shared<PreviewProgressStatsCache>();
    secondStats->rebuild(b->noteMarkers);
    b->progressStatsCache = secondStats;
    runtime.setExportPartner(b, QSize(854, 480), true);
    runtime.setPlayheadSeconds(3.0);
    const auto first = runtime.frameStateSnapshot();
    const auto second = runtime.partnerFrameSnapshot();
    bool ok = require(second && first->noteMarkers.size() == 3 && second->noteMarkers.size() == 4
        && runtime.audioNotes(first->noteMarkers).size() == 7 && second->playheadSeconds == 3.0
        && first->hudStatsSnapshot.combinedAchievement == combinedDuoAchievement(
            first->hudStatsSnapshot, second->hudStatsSnapshot), QStringLiteral("paired transport and combined score"), err);
    const auto intro = runtime.exportPairRects(runtime.exportPairSize(), true);
    ok &= require(intro.at(0).toRect() == QRect(427, 0, 427, 240)
        && intro.at(1).toRect() == QRect(427, 240, 427, 240), QStringLiteral("intro reserves the banner column"), err);
    runtime.setExportPartner(b, QSize(720, 720), false);
    runtime.setPlayheadSeconds(1.2);
    ok &= require(runtime.partnerFrameSnapshot()->playheadSeconds == 1.2
        && runtime.partnerFrameSnapshot()->render.duoAchievement == DuoAchievementMode::Separate
        && !runtime.frameStateSnapshot()->hudStatsSnapshot.combinedAchievement, QStringLiteral("seek and separate scores"), err);
    runtime.setExportPartner({});
    return require(!runtime.partnerFrameSnapshot() && runtime.audioNotes(first->noteMarkers).size() == 3
        && runtime.frameStateSnapshot()->render.duoAchievement == DuoAchievementMode::Off,
        QStringLiteral("single preview restored without partner sounds"), err) && ok;
}

bool verifyChartIntroInnerBrightness(QTextStream& err)
{
    PreviewRuntime runtime;
    runtime.setBackgroundBrightnessOuter(0.4);
    runtime.setShowTimestamp(true);
    runtime.setShowChartInfoHud(true);
    miacode::preview_video::PreviewEffects effects;
    effects.dropSpectrum.enabled = true;
    effects.dropFlash.enabled = true;
    runtime.setEffects(effects);
    runtime.setBeatDrops({{0.0, 1.0}});
    runtime.setIntroOverlayData({}, {}, {}, {}, {{QStringLiteral("chartPreviewMode"), true}});
    runtime.setIntroOverlayFrame(miacode::intro::kPvPreviewCoveredFrame - 1, true);

    bool ok = require(runtime.frameStateSnapshot()->render.effects == effects,
        QStringLiteral("moving chart intro keeps both Drop effects"), err);
    for (double inner : {0.0, 1.0, 0.2}) {
        runtime.setBackgroundBrightnessInner(inner);
        ok &= require(runtime.frameStateSnapshot()->render.backgroundBrightnessInner == inner,
                      QStringLiteral("chart intro hold applies live inner brightness %1").arg(inner), err);
    }
    runtime.setIntroOverlayFrame(miacode::intro::kPvPreviewCoveredFrame, true);
    const auto cycleTwo = runtime.frameStateSnapshot();
    ok &= require(!cycleTwo->render.effects.hasDropEffects() && runtime.frameState().render.effects == effects,
                  QStringLiteral("parked intro frame cannot hold a Drop flash over the wipe"), err);
    ok &= require(cycleTwo->render.backgroundBrightnessInner == 0.2
                  && cycleTwo->render.backgroundBrightnessOuter == 0.4,
                  QStringLiteral("chart intro transition uses the configured brightness"), err);
    runtime.setIntroOverlayFrame(miacode::intro::kChartPreviewHudRevealFrame - 1, true);
    const auto covered = runtime.frameStateSnapshot();
    ok &= require(!covered->render.showTimestamp && !covered->render.showChartInfoHud,
                  QStringLiteral("gameplay HUD stays hidden before the reveal"), err);
    runtime.setIntroOverlayFrame(miacode::intro::kChartPreviewHudRevealFrame, true);
    const auto reveal = runtime.frameStateSnapshot();
    ok &= require(runtime.introOverlayActive() && reveal->render.showTimestamp && reveal->render.showChartInfoHud,
                  QStringLiteral("gameplay HUD returns while the intro wipe is still active"), err);
    runtime.clearIntroOverlay();
    const auto body = runtime.frameStateSnapshot();
    ok &= require(body->render.effects == effects, QStringLiteral("body restores Drop effects"), err);
    ok &= require(body->render.backgroundBrightnessInner == 0.2
                  && body->render.backgroundBrightnessOuter == 0.4,
                  QStringLiteral("leaving the intro preserves the gameplay brightness"), err);
    return ok;
}

}  // namespace

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QTextStream err(stderr);
    bool ok = verifyResetNeverReplaysACachedRevision(err);
    ok &= verifySetPlayheadIgnoresNonFiniteSeconds(err);
    ok &= verifyChartIntroInnerBrightness(err);
    ok &= verifyPreviewCadence(err);
    ok &= verifyPresentPacing(err);
    ok &= verifyPartnerPreview(err);
    if (!ok) {
        return 1;
    }
    QTextStream(stdout) << "preview_runtime_frame_state_spec ok" << Qt::endl;
    return 0;
}
