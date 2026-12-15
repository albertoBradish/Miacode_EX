#include "core/scene/PreviewMaimuriDxJudgeLayerState.h"

#include "core/scene/PreviewJudgeOverlayShared.h"
#include "core/scene/PreviewOpacityCurves.h"

#include <QHash>

namespace {
using namespace miacode::preview::scene;

const PreviewJudgeTextSprite& simulatedJudgeText(
    const PreviewJudgeSimpleTextAssets& assets, MuriSimpleJudgeEffect effect, bool isBreak)
{
    switch (effect) {
    case MuriSimpleJudgeEffect::Critical:
        if (isBreak && !assets.breakText.image.isNull()) return assets.breakText;
        return assets.cPerfect.image.isNull() ? assets.normal : assets.cPerfect;
    case MuriSimpleJudgeEffect::Perfect:
        return assets.perfect.image.isNull() ? assets.normal : assets.perfect;
    case MuriSimpleJudgeEffect::Great:
        return assets.great;
    case MuriSimpleJudgeEffect::Good:
        return assets.good;
    case MuriSimpleJudgeEffect::Miss:
        return assets.miss;
    }
    Q_UNREACHABLE_RETURN(assets.normal);
}

const PreviewJudgeDirectionalSpriteSet& slideJudgeSprites(
    const PreviewJudgeOverlayAssets& assets, const MuriJudgeSpriteEvent& event, bool simulated)
{
    if (!simulated) return assets.fastGood;
    const bool late = event.timing == MuriJudgeTiming::Late;
    switch (event.simpleEffect) {
    case MuriSimpleJudgeEffect::Critical:
    case MuriSimpleJudgeEffect::Perfect:
        return assets.neutral;
    case MuriSimpleJudgeEffect::Great:
        return late ? assets.lateGreat : assets.fastGreat;
    case MuriSimpleJudgeEffect::Good:
        return late ? assets.lateGood : assets.fastGood;
    case MuriSimpleJudgeEffect::Miss:
        return assets.miss;
    }
    Q_UNREACHABLE_RETURN(assets.neutral);
}

}  // namespace

namespace miacode::preview::scene {

PreviewSpriteDescriptors buildPreviewMaimuriDxJudgeLayerSprites(
    const PreviewFrameState& state,
    const PreviewActiveMarkerView& markers,
    const QVector<MuriJudgeSpriteEvent>& activeEvents,
    const QRectF& playfieldRect,
    SlideJudgeRenderGroup group
)
{
    PreviewSpriteDescriptors sprites;
    if (!renderModeUsesMaimuri(state.muriRenderOptions.renderMode) || activeEvents.isEmpty()) {
        return sprites;
    }

    QHash<QString, const TimelineNoteMarker*> markerByKey;
    markerByKey.reserve(markers.size());

    QHash<QString, bool> simpleBreakByKey;
    simpleBreakByKey.reserve(markers.size() * 2);

    for (int markerIndex = 0; markerIndex < markers.size(); ++markerIndex) {
        const TimelineNoteMarker& marker = markers.markerAt(markerIndex);
        const QString markerKey = makeMarkerAnalysisKey(marker);
        markerByKey.insert(markerKey, &marker);
        simpleBreakByKey.insert(markerKey, marker.isBreak);
        if ((marker.type == QLatin1String("slide") || marker.type == QLatin1String("wifi")) && marker.hasHeadStar) {
            simpleBreakByKey.insert(slideHeadEventKey(marker), marker.headBreak);
        }
    }

    sprites.reserve(activeEvents.size());
    const bool simulated = state.muriRenderOptions.renderMode == RenderMode::SimulatedPlay
        && state.render.showHandOrderAnnotations;
    for (const MuriJudgeSpriteEvent& event : activeEvents) {
        const bool isJudgeText = event.kind == MuriJudgeSpriteKind::Simple;
        if ((group == SlideJudgeRenderGroup::JudgeTextOnly && !isJudgeText)
            || (group == SlideJudgeRenderGroup::SlideShapeOnly && isJudgeText)) {
            continue;
        }

        if (state.playheadSeconds + 1e-6 < event.spawnSecond) {
            continue;
        }

        const qreal elapsedSeconds = static_cast<qreal>(state.playheadSeconds - event.second);
        if (elapsedSeconds < 0.0 || elapsedSeconds > kMaimuriDxJudgeMaxLifetimeSeconds) {
            continue;
        }

        PreviewJudgeOverlayPlacement placement;
        const QImage* image = nullptr;
        qreal alpha = 0.0;
        qreal simpleScale = 1.0;

        switch (event.kind) {
        case MuriJudgeSpriteKind::Simple: {
            const auto distance = simulated ? state.render.tapJudgeTextDistance : PreviewTapJudgeTextDistance::Outer;
            if (!buildJudgeOverlaySimplePlacement(event.pad, distance, &placement)) {
                continue;
            }
            if (simulated) {
                const auto& text = simulatedJudgeText(state.judgeOverlay.simpleText, event.simpleEffect, event.isBreak);
                // All grades share a skin canvas. Its transparent margins preserve
                // the intended dimensions of short labels such as MISS.
                image = &text.image;
            } else if (event.simpleEffect == MuriSimpleJudgeEffect::Perfect) {
                const bool isBreak = simpleBreakByKey.value(event.markerKey, false);
                image = (isBreak && !state.judgeOverlay.simpleText.breakText.image.isNull())
                    ? &state.judgeOverlay.simpleText.breakText.image
                    : &state.judgeOverlay.simpleText.normal.image;
                if ((image == nullptr || image->isNull()) && !state.judgeOverlay.simpleText.breakText.image.isNull()) {
                    image = &state.judgeOverlay.simpleText.breakText.image;
                }
                if (image == nullptr || image->isNull()) {
                    image = &state.judgeOverlay.simpleText.good.image;
                }
            } else {
                image = !state.judgeOverlay.simpleText.good.image.isNull()
                    ? &state.judgeOverlay.simpleText.good.image
                    : &state.judgeOverlay.simpleText.normal.image;
            }
            const bool usesBreakText = simulated
                ? event.isBreak && event.simpleEffect == MuriSimpleJudgeEffect::Critical
                : event.simpleEffect == MuriSimpleJudgeEffect::Perfect && simpleBreakByKey.value(event.markerKey, false);
            alpha = maimuriDxSimpleJudgeAlpha(
                elapsedSeconds,
                kMaimuriDxJudgeLifetimeSeconds,
                kMaimuriDxSimpleJudgeFadeInSeconds,
                usesBreakText ? kMaimuriDxBreakJudgeFadeOutStartSeconds : kMaimuriDxJudgeFadeOutStartSeconds,
                kMaimuriDxSimpleJudgeFadeOutEndSeconds
            );
            simpleScale = maimuriDxSimpleJudgeScale(
                elapsedSeconds,
                kMaimuriDxSimpleJudgeScalePopStartScale,
                kMaimuriDxSimpleJudgeScalePopEndScale,
                kMaimuriDxSimpleJudgeScalePopEndSeconds
            );
            if (usesBreakText) {
                alpha *= maimuriDxSimpleJudgeBreakFlash(
                    elapsedSeconds,
                    kMaimuriDxSimpleJudgeBreakFlashPeriodSeconds,
                    kMaimuriDxSimpleJudgeBreakFlashEndSeconds,
                    kMaimuriDxSimpleJudgeBreakFlashFloor
                );
            }
            if (simulated && event.timing != MuriJudgeTiming::OnTime
                && event.simpleEffect != MuriSimpleJudgeEffect::Miss) {
                const auto& timingText = event.timing == MuriJudgeTiming::Fast
                    ? state.judgeOverlay.simpleText.fast : state.judgeOverlay.simpleText.late;
                auto timingPlacement = placement;
                const QPointF direction = event.pad == QLatin1String("C")
                    ? QPointF(0.0, 1.0) : padUnitVectorForToken(event.pad);
                timingPlacement.logicalCenter -= direction * placement.logicalWidth * 0.34;
                const auto timingSprite = buildJudgeOverlaySpriteDescriptor(
                    &timingText.image, QRectF(), timingPlacement, alpha, playfieldRect, simpleScale);
                if (timingSprite.image != nullptr) sprites.append(timingSprite);
            }
            break;
        }
        case MuriJudgeSpriteKind::SlideStraight: {
            const TimelineNoteMarker* marker = markerByKey.value(event.markerKey, nullptr);
            bool useRightImage = false;
            if (marker == nullptr || !buildJudgeOverlayStraightPlacement(*marker, &placement, &useRightImage)) {
                continue;
            }
            const auto& slide = slideJudgeSprites(state.judgeOverlay, event, simulated);
            image = useRightImage
                ? &slide.straightRightImage
                : &slide.straightLeftImage;
            break;
        }
        case MuriJudgeSpriteKind::SlideCircleCcw:
            placement = buildJudgeOverlayCircleCcwPlacement(event.lane);
            image = &slideJudgeSprites(state.judgeOverlay, event, simulated).circleLeftImage;
            break;
        case MuriJudgeSpriteKind::SlideCircleCw:
            placement = buildJudgeOverlayCircleCwPlacement(event.lane);
            image = &slideJudgeSprites(state.judgeOverlay, event, simulated).circleRightImage;
            break;
        case MuriJudgeSpriteKind::WifiUp:
            placement = buildJudgeOverlayWifiPlacement(event.lane, true);
            image = &slideJudgeSprites(state.judgeOverlay, event, simulated).wifiUpImage;
            break;
        case MuriJudgeSpriteKind::WifiDown:
            placement = buildJudgeOverlayWifiPlacement(event.lane, false);
            image = &slideJudgeSprites(state.judgeOverlay, event, simulated).wifiDownImage;
            break;
        }
        if (!isJudgeText) {
            alpha = maimuriDxSlideJudgeAlpha(
                elapsedSeconds,
                kMaimuriDxSlideJudgeLifetimeSeconds,
                kMaimuriDxSlideJudgeFadeInEndSeconds,
                kMaimuriDxSlideJudgeFadeOutStartSeconds,
                kMaimuriDxSlideJudgeFadeOutEndSeconds
            );
        }

        const PreviewSpriteDescriptor sprite =
            buildJudgeOverlaySpriteDescriptor(image, QRectF(), placement, alpha, playfieldRect, simpleScale);
        if (sprite.image != nullptr) {
            sprites.append(sprite);
        }
    }

    return sprites;
}

}  // namespace miacode::preview::scene
