#include "export/cover_export/CoverFrameSelection.h"

#include "core/scene/PreviewOpacityCurves.h"
#include "core/scene/PreviewPreparedSceneCache.h"

#include <algorithm>

namespace miacode::cover_export {

CoverFrameSelection densestCoverFrame(const preview::scene::PreviewFrameState& state,
                                      double timelineOffsetSeconds, double durationSeconds)
{
    using namespace preview::scene;
    PreviewPreparedSceneCache cache;
    cache.sync(state);

    using Interval = QPair<double, double>;
    QVector<QVector<Interval>> windows(state.noteMarkers.size());
    const auto collect = [&](const auto& layer, const auto& visibleLead) {
        for (const auto& entry : layer.entries) {
            const auto& marker = state.noteMarkers.at(entry.markerIndex);
            const double start = qMax(0.0, entry.activeStart + visibleLead(marker) + timelineOffsetSeconds);
            const double end = qMin(durationSeconds, entry.activeEnd + timelineOffsetSeconds);
            if (end > start) windows[entry.markerIndex].append({start, end});
        }
    };
    // Discount the dim part of each object's appearance, as in the publishing workflow.
    collect(cache.headLayer(), [&](const auto& marker) {
        return 0.7 * previewTapTimingForEffectiveFlowSpeed(
            state.render.tapFlowSpeed * marker.hsMultiplier).spawnDurationSeconds;
    });
    collect(cache.slideLikeLayer(), [&](const auto& marker) {
        const auto timing = previewSlideTrackTimingForMarker(marker, state.render.tapFlowSpeed, state.render.starFadeTiming);
        return 0.5 * qMax<qreal>(0, timing.appearLeadInSeconds - timing.fullBrightLeadInSeconds);
    });
    const auto touchLead = [&](const auto& marker) {
        return 0.5 * previewTouchTimingForEffectiveFlowSpeed(
            state.render.touchFlowSpeed * qAbs(marker.hsMultiplier)).showDurationSeconds;
    };
    collect(cache.touchLayer(), touchLead);
    collect(cache.touchHoldLayer(), touchLead);

    // A slide head and its track can overlap. Count their marker only once.
    QVector<QPair<double, int>> events;
    const auto appendInterval = [&](const Interval& interval) {
        events.append({interval.first, 1});
        events.append({interval.second, -1});
    };
    for (auto& ranges : windows) {
        if (ranges.isEmpty()) continue;
        std::sort(ranges.begin(), ranges.end());
        Interval merged = ranges.first();
        for (qsizetype i = 1; i < ranges.size(); ++i) {
            const auto& range = ranges.at(i);
            if (range.first > merged.second) {
                appendInterval(merged);
                merged = range;
            } else {
                merged.second = qMax(merged.second, range.second);
            }
        }
        appendInterval(merged);
    }

    std::sort(events.begin(), events.end());
    CoverFrameSelection best;
    int count = 0;
    for (qsizetype i = 0; i < events.size();) {
        const double time = events.at(i).first;
        do {
            count += events.at(i++).second;
        } while (i < events.size() && events.at(i).first == time);
        if (i < events.size() && count > best.visibleObjects) {
            best = {(time + events.at(i).first) / 2.0, count};
        }
    }
    return best;
}

} // namespace miacode::cover_export
