#include "core/scene/PreviewSlideMotionLayerState.h"

#include "core/scene/PreviewAnimatedSpriteHelpers.h"
#include "core/scene/PreviewEffectArtwork.h"
#include "core/scene/PreviewHandOrderRendering.h"
#include "core/scene/PreviewMarkerDrawOrder.h"
#include "core/scene/PreviewOpacityCurves.h"
#include "core/scene/PreviewSceneConstants.h"
#include "core/scene/PreviewSceneMath.h"
#include "core/scene/PreviewSkinSelectors.h"
#include "core/scene/PreviewTrackShared.h"

#include <cmath>

#include <algorithm>

namespace {

qreal mirroredStarAngleDegrees(qreal angleDegrees)
{
    return 360.0 - angleDegrees;
}

QPointF interpolatePoint(const QVector<QPointF>& points, qreal proportion)
{
    if (points.isEmpty()) {
        return QPointF();
    }
    if (points.size() == 1 || proportion <= 0.0) {
        return points.constFirst();
    }
    if (proportion >= 1.0) {
        return points.constLast();
    }

    const qreal scaledIndex = qBound<qreal>(0.0, proportion, 1.0) * (points.size() - 1);
    const int startIndex = qFloor(scaledIndex);
    const int endIndex = qMin(points.size() - 1, startIndex + 1);
    const qreal localT = scaledIndex - startIndex;
    return points[startIndex] * (1.0 - localT) + points[endIndex] * localT;
}

qreal interpolateAngle(const QVector<double>& angles, qreal proportion)
{
    if (angles.isEmpty()) {
        return 0.0;
    }
    if (angles.size() == 1 || proportion <= 0.0) {
        return angles.constFirst();
    }
    if (proportion >= 1.0) {
        return angles.constLast();
    }

    const qreal scaledIndex = qBound<qreal>(0.0, proportion, 1.0) * (angles.size() - 1);
    const int startIndex = qFloor(scaledIndex);
    const int endIndex = qMin(angles.size() - 1, startIndex + 1);
    const qreal localT = scaledIndex - startIndex;
    const qreal startAngle = angles[startIndex];
    const qreal endAngle = angles[endIndex];
    const qreal delta = std::fmod(endAngle - startAngle + 540.0, 360.0) - 180.0;
    return startAngle + delta * localT;
}

}  // namespace

namespace miacode::preview::scene {

namespace {

qreal wifiProgress(const TimelineNoteMarker& marker, double second)
{
    const double duration = marker.slideSegmentDurations.isEmpty()
        ? marker.endSecond - marker.slideTraceSecond : marker.slideSegmentDurations.constFirst();
    if (marker.slideSegmentDurations.isEmpty() && duration <= 0.0) return 0.0;
    return qBound<qreal>(0.0, (second - marker.slideTraceSecond) / qMax<qreal>(kRenderDurationEpsilon, duration), 1.0);
}

void appendStarTrail(PreviewSpriteDescriptors& trails, const PreviewFrameState& state,
                     const TimelineNoteMarker& marker, bool slide, const QImage* star, const QRectF& rect)
{
    using namespace effect_art;
    const auto& setting = state.render.effects.trail;
    const bool ghosts = setting.style == 2;
    const bool particles = setting.style == 1;
    const bool hands = state.render.showHandOrderAnnotations;
    const bool split = !slide && hands && marker.handOrderWifiMode == HandOrderWifiMode::Split;
    const QPointF firstNormal = split ? previewWifiSectorNormal(marker, 0) : QPointF();
    const qreal strength = setting.strength();
    const qreal unit = rect.width() / 1080.0;
    const qreal scale = rect.width() / kLogicalCanvasSize;
    const double now = state.playheadSeconds;
    const int count = ghosts ? 3 : particles ? 18 : 62;
    const double stamp = std::floor(now * 100.0);
    const int lanes = slide ? 1 : marker.wifiLanePoints.size();
    if (trails.isEmpty()) trails.reserve(count * (lanes + int(split)) * (particles ? 4 : 1));
    for (int i = count; i > 0; --i) {
        // Anchor particle births to chart time so seeking and different frame rates agree.
        const double second = particles ? (stamp - i + 1) * 0.01 : now - (ghosts ? 0.043 * i : 0.125 * i / 63.0);
        if (second < marker.slideTraceSecond || second > marker.endSecond) continue;
        int segment = 0;
        qreal progress = 0.0;
        if (slide)
            previewSlideStarSegment(marker, second, marker.slideSegmentPoints.size(), &segment, &progress);
        else
            progress = wifiProgress(marker, second);
        for (int lane = 0; lane < lanes; ++lane) {
            const auto& points = slide ? marker.slideSegmentPoints.at(segment) : marker.wifiLanePoints.at(lane);
            if (points.isEmpty()) continue;
            const QPointF center = rect.center() + interpolatePoint(points, progress) * scale;
            const bool clipped = split && lane == 1;
            const int first = lane == 2 ? 1 : 0;
            for (int sector = first; sector <= (clipped ? 1 : first); ++sector) {
                HandOrderHand hand = HandOrderHand::Unspecified;
                if (hands && (!slide || !marker.handOrderTrackStops.isEmpty())) {
                    hand = slide ? previewHandOrderAtProgress(marker.handOrderTrackStops,
                                       previewSlideMovementProgress(marker, segment, progress))
                                 : previewWifiHandAtProgress(marker, sector, progress);
                }
                const auto start = trails.size();
                if (ghosts) {
                    const auto& angles = slide ? marker.slideSegmentAngles.value(segment) : marker.wifiLaneAngles.value(lane);
                    PreviewSpriteDescriptor ghost;
                    ghost.image = star;
                    ghost.center = center;
                    ghost.rotationDegrees = mirroredStarAngleDegrees(interpolateAngle(angles, progress));
                    const qreal size = scale * kStarAssetScale * (1.0 - i * 0.11);
                    ghost.width = star->width() * size;
                    ghost.height = star->height() * size;
                    ghost.opacity = (0.46 - 0.10 * i) * strength;
                    ghost.handOrderHand = hand;
                    trails.append(ghost);
                } else if (particles) {
                    const double age = (now - second) / kPreviewTrailLifetimeSeconds;
                    for (int k = 0; k < 2; ++k) {
                        const double seed = (stamp - i + 1) * 27.314 + k * 103.1 + lane * 7.3;
                        const QPointF drift(std::sin(seed * 3.7), std::cos(seed * 9.3));
                        const QPointF pos = center + drift * (unit * (12 + age * 68));
                        const double size = (21 + 13 * std::sin(seed)) * (1 - 0.46 * age) * unit;
                        append(trails, Shape::Ribbon, handInk(hand), pos, size * 1.55, strength * 0.7 * (1 - age));
                        append(trails, Shape::Glint, k ? handInk(hand) : Ink::White, pos, size,
                               strength * (1 - age * age), 22 * std::sin(seed + age));
                    }
                } else {
                    const double fade = std::pow(1 - i / 63.0, 0.72);
                    append(trails, Shape::Ribbon, handInk(hand), center, unit * (14 + 66 * fade), strength * fade);
                }
                if (clipped) {
                    const auto normal = sector == 0 ? firstNormal : -firstNormal;
                    for (auto j = start; j < trails.size(); ++j) {
                        trails[j].handOrderClipOrigin = center;
                        trails[j].handOrderClipNormal = normal;
                    }
                }
            }
        }
    }
}

}  // namespace

PreviewSlideMotionLayerState buildPreviewSlideMotionLayerState(
    const PreviewFrameState& state,
    const PreviewActiveMarkerView& markers,
    const QRectF& playfieldRect
)
{
    PreviewSlideMotionLayerState layerState;
    PreviewSpriteDescriptors trails;
    const bool showTrail = state.render.effects.trail.active();
    layerState.sprites.reserve(markers.size() * 8);

    const bool usesPreparedDrawOrder = markers.usesPreparedLayer() && !markers.preparedDrawOrder().isEmpty();
    QVector<int> orderedPreparedIndices;
    QVector<int> orderedMarkerViewIndices;
    if (usesPreparedDrawOrder) {
        orderedPreparedIndices = markers.activePreparedIndices();
        std::stable_sort(orderedPreparedIndices.begin(), orderedPreparedIndices.end(), [&markers](int a, int b) {
            return markers.preparedDrawRank(a) < markers.preparedDrawRank(b);
        });
    } else {
        orderedMarkerViewIndices.reserve(markers.size());
        for (int markerViewIndex = 0; markerViewIndex < markers.size(); ++markerViewIndex) {
            const TimelineNoteMarker& marker = markers.markerAt(markerViewIndex);
            if (marker.type == QLatin1String("slide") || marker.type == QLatin1String("wifi")) {
                orderedMarkerViewIndices.append(markerViewIndex);
            }
        }
        sortPreviewMarkerViewIndicesForDraw(
            markers,
            &orderedMarkerViewIndices,
            state.render.slideEarlierSecondAndTextOnTop
        );
    }

    const qreal canvasScale = playfieldRect.width() / kLogicalCanvasSize;
    const auto appendSprite = [&layerState, &playfieldRect, canvasScale](
                                  const QImage* image,
                                  const QPointF& logicalPoint,
                                  qreal angleDegrees,
                                  qreal imageScale,
                                  qreal imageOpacity,
                                  PreviewAnimatedSpriteEffect effect,
                                  bool cacheable,
                                  HandOrderHand handOrderHand
                              ) {
        if (image == nullptr || image->isNull() || imageOpacity <= 0.0 || imageScale <= 0.0) {
            return;
        }
        PreviewSpriteDescriptor sprite;
        sprite.image = image;
        sprite.center = mapLogicalPointToRect(
            QPointF(kLogicalCanvasCenter + logicalPoint.x(), kLogicalCanvasCenter + logicalPoint.y()),
            playfieldRect
        );
        sprite.width = qMax<qreal>(1.0, qRound(image->width() * canvasScale * imageScale));
        sprite.height = qMax<qreal>(1.0, qRound(image->height() * canvasScale * imageScale));
        sprite.rotationDegrees = angleDegrees;
        sprite.opacity = imageOpacity;
        sprite.effect = effect;
        sprite.handOrderHand = handOrderHand;
        sprite.cacheable = cacheable;
        layerState.sprites.append(sprite);
    };

    const int orderedCount = usesPreparedDrawOrder ? orderedPreparedIndices.size() : orderedMarkerViewIndices.size();
    for (int orderIndex = 0; orderIndex < orderedCount; ++orderIndex) {
        const int preparedIndex = usesPreparedDrawOrder ? orderedPreparedIndices.at(orderIndex) : -1;
        const int markerViewIndex = usesPreparedDrawOrder ? -1 : orderedMarkerViewIndices.at(orderIndex);
        const TimelineNoteMarker& marker = usesPreparedDrawOrder
            ? markers.markerForPreparedIndex(preparedIndex)
            : markers.markerAt(markerViewIndex);
        if (marker.type != QLatin1String("slide") && marker.type != QLatin1String("wifi")) {
            continue;
        }
        // A slide with no wait (`[0##...]`) starts moving the moment its head is
        // hit, so its trace may start at its own second.
        if (marker.slideTraceSecond < marker.second) {
            continue;
        }
        const bool slideMarker = marker.type == QLatin1String("slide");
        if ((slideMarker && marker.slideSegmentPoints.isEmpty()) || (!slideMarker && marker.wifiLanePoints.isEmpty())) {
            continue;
        }
        if (state.playheadSeconds < marker.second
            || state.playheadSeconds > marker.endSecond + (showTrail ? kPreviewTrailLifetimeSeconds : 0.0)) {
            continue;
        }

        const QImage* baseImage = selectSlideMovingStarImage(state.skin, marker, state.render.useMineSkin);
        if (baseImage == nullptr || baseImage->isNull()) {
            continue;
        }
        const QImage* renderImage = baseImage;
        if (showTrail && state.playheadSeconds >= marker.slideTraceSecond && marker.endSecond > marker.slideTraceSecond) {
            appendStarTrail(trails, state, marker, slideMarker, renderImage, playfieldRect);
        }
        if (state.playheadSeconds > marker.endSecond) continue;
        const PreviewAnimatedSpriteEffect effect = marker.trackBreak
            ? PreviewAnimatedSpriteEffect::BreakAnimate
            : PreviewAnimatedSpriteEffect::None;
        const bool cacheable = true;

        if (slideMarker) {
            qreal angle = 0.0;
            QPointF logicalPoint;
            qreal imageScale = kStarAssetScale;
            qreal imageOpacity = 1.0;
            qreal movementProgress = 0.0;

            if (state.playheadSeconds < marker.slideTraceSecond) {
                const QVector<QPointF>& points = marker.slideSegmentPoints.constFirst();
                const QVector<double>& angles = marker.slideSegmentAngles.constFirst();
                if (points.isEmpty()) {
                    continue;
                }
                logicalPoint = points.constFirst();
                angle = angles.isEmpty() ? 0.0 : angles.constFirst();
                if (!marker.headlessImmediate) {
                    const qreal waitDuration = qMax<qreal>(kRenderDurationEpsilon, static_cast<qreal>(marker.slideTraceSecond - marker.second));
                    const qreal waitT = qBound<qreal>(
                        0.0,
                        static_cast<qreal>((state.playheadSeconds - marker.second) / waitDuration),
                        1.0
                    );
                    const qreal startScale = slideStartupStarInitialScale(state.skin, *renderImage);
                    imageScale = startScale + (kStarAssetScale - startScale) * waitT;
                    imageOpacity = waitingStarOpacity(waitT, kObjectWaitStateStartOpacity, kObjectWaitStateOpacityDelta);
                }
            } else {
                // Shared with the track layer so a track erasure keyed to the
                // star cannot drift away from where the star is drawn.
                int segmentIndex = 0;
                qreal proportion = 1.0;
                previewSlideStarSegment(
                    marker,
                    state.playheadSeconds,
                    marker.slideSegmentPoints.size(),
                    &segmentIndex,
                    &proportion
                );
                const QVector<QPointF>& points = marker.slideSegmentPoints[segmentIndex];
                const QVector<double>& angles = marker.slideSegmentAngles.value(segmentIndex);
                if (points.isEmpty()) {
                    continue;
                }
                logicalPoint = interpolatePoint(points, proportion);
                angle = interpolateAngle(angles, proportion);
                movementProgress = previewSlideMovementProgress(marker, segmentIndex, proportion);
            }

            const HandOrderHand hand = state.render.showHandOrderAnnotations
                ? previewHandOrderAtProgress(marker.handOrderTrackStops, movementProgress)
                : HandOrderHand::Unspecified;

            appendSprite(
                renderImage,
                logicalPoint,
                mirroredStarAngleDegrees(angle),
                imageScale,
                imageOpacity,
                effect,
                cacheable,
                hand
            );
            continue;
        }

        qreal imageScale = kStarAssetScale;
        qreal imageOpacity = 1.0;
        qreal proportion = 0.0;
        const bool waiting = state.playheadSeconds < marker.slideTraceSecond;
        if (waiting) {
            if (!marker.headlessImmediate) {
                const qreal waitDuration = qMax<qreal>(kRenderDurationEpsilon, static_cast<qreal>(marker.slideTraceSecond - marker.second));
                const qreal waitT = qBound<qreal>(
                    0.0,
                    static_cast<qreal>((state.playheadSeconds - marker.second) / waitDuration),
                    1.0
                );
                const qreal startScale = slideStartupStarInitialScale(state.skin, *renderImage);
                imageScale = startScale + (kStarAssetScale - startScale) * waitT;
                imageOpacity = waitingStarOpacity(waitT, kObjectWaitStateStartOpacity, kObjectWaitStateOpacityDelta);
            }
        } else {
            proportion = wifiProgress(marker, state.playheadSeconds);
        }

        for (int laneIndex = 0; laneIndex < marker.wifiLanePoints.size(); ++laneIndex) {
            const QVector<QPointF>& points = marker.wifiLanePoints[laneIndex];
            const QVector<double>& angles = marker.wifiLaneAngles.value(laneIndex);
            if (points.isEmpty()) {
                continue;
            }
            const QPointF logicalPoint = waiting ? points.constFirst() : interpolatePoint(points, proportion);
            const qreal angle = waiting
                ? (angles.isEmpty() ? 0.0 : angles.constFirst())
                : interpolateAngle(angles, proportion);
            const bool split = state.render.showHandOrderAnnotations && marker.handOrderWifiMode == HandOrderWifiMode::Split;
            const int firstSector = laneIndex == 2 ? 1 : 0;
            const int lastSector = split && laneIndex == 1 ? 1 : firstSector;
            for (int sector = firstSector; sector <= lastSector; ++sector) {
                const HandOrderHand wifiHand = state.render.showHandOrderAnnotations
                    ? previewWifiHandAtProgress(marker, sector, proportion) : HandOrderHand::Unspecified;
                appendSprite(
                    renderImage,
                    logicalPoint,
                    mirroredStarAngleDegrees(angle),
                    imageScale,
                    imageOpacity,
                    effect,
                    cacheable,
                    wifiHand
                );
                if (split && laneIndex == 1) {
                    auto& sprite = layerState.sprites.last();
                    sprite.handOrderClipOrigin = sprite.center;
                    sprite.handOrderClipNormal = previewWifiSectorNormal(marker, sector);
                }
            }
            if (state.render.showHandOrderAnnotations && marker.handOrderWifiMode == HandOrderWifiMode::Single
                && laneIndex == 1) {
                appendSprite(previewWifiSingleBadgeImage(), logicalPoint + QPointF(0, -24), 0.0,
                    1.0, imageOpacity, PreviewAnimatedSpriteEffect::None, true, HandOrderHand::Unspecified);
            }
        }
    }

    if (!trails.isEmpty()) {
        trails += layerState.sprites;
        layerState.sprites.swap(trails);
    }
    applyHandOrderSkinArtwork(state.skin, &layerState.sprites);
    return layerState;
}

}  // namespace miacode::preview::scene
