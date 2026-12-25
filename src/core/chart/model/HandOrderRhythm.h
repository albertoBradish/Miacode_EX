#pragma once

#include "core/chart/model/TimelineData.h"
#include <cmath>

namespace miacode::chart {
// A real-time ceiling for a soft alternation prior, not a nominal Simai
// denominator or a hard player-ability limit.
inline constexpr double handOrderMaximumInteractionGapSeconds = 0.2;
inline constexpr double handOrderFastRepeatGapSeconds = 0.13;
inline constexpr double handOrderMaximumReboundGapSeconds = 0.43;

// An Each is unordered. Give the incoming and outgoing tap runs their
// nearest endpoints, independently of slash order. Only reorder the
// solver's local view, retaining parseOrder and every source offset.
template<typename Items, typename Marker>
void orderHandOrderTapPairs(Items& items, Marker marker)
{
    for (int i = 1; i < items.size(); ++i) {
        const auto* a = marker(items.at(i - 1));
        const auto* b = marker(items.at(i));
        if (!a || !b || a->second != b->second || a->type != "tap" || b->type != "tap"
            || a->isMine || b->isMine || a->lane == b->lane) continue;
        const auto* before = i >= 2 ? marker(items.at(i - 2)) : nullptr;
        const auto* after = i + 1 < items.size() ? marker(items.at(i + 1)) : nullptr;
        if ((before && before->second == a->second) || (after && after->second == a->second)) continue;
        const auto hasGesture = [&](const TimelineNoteMarker* m) {
            return m && m->type != "tap" && std::abs(m->second - a->second) <= handOrderMaximumInteractionGapSeconds;
        };
        if (hasGesture(before) || hasGesture(after)) continue;
        const auto proximity = [&](const TimelineNoteMarker* neighbour) {
            if (!neighbour || neighbour->isEach || neighbour->type != "tap" || neighbour->isMine
                || std::abs(neighbour->second - a->second) > handOrderMaximumInteractionGapSeconds + 1e-8) return 0;
            const auto distance = [&](int lane) {
                const int delta = std::abs(neighbour->lane - lane);
                return qMin(delta, 8 - delta);
            };
            return distance(b->lane) - distance(a->lane);
        };
        const int entry = proximity(before), exit = proximity(after);
        const int difference = entry == exit ? -exit : entry - exit;
        const int rowA = qMin(a->lane, 9 - a->lane), rowB = qMin(b->lane, 9 - b->lane);
        if (difference < 0 || (!difference && (rowA > rowB || (rowA == rowB && a->lane > b->lane))))
            items.swapItemsAt(i - 1, i);
        ++i;
    }
}

inline bool handOrderHasStarStrike(const TimelineNoteMarker& marker)
{
    return !marker.isMine && !marker.headMine && marker.hasHeadStar
        && (marker.type == QLatin1String("slide") || marker.type == QLatin1String("wifi"));
}

inline bool handOrderIsButtonStrike(const TimelineNoteMarker& marker)
{
    return marker.lane >= 1 && marker.lane <= 8 && !marker.isMine
        && (marker.type == QLatin1String("tap") || handOrderHasStarStrike(marker));
}

inline bool handOrderIsEighthOrSlower(double gap, const TimelineNoteMarker& marker)
{
    return marker.tempoBpm > 0.0 && gap * marker.tempoBpm >= 27.0 - 1e-8;
}

inline bool handOrderFastRepeatStep(const TimelineNoteMarker& first, const TimelineNoteMarker& second)
{
    const double gap = second.second - first.second;
    return gap >= 0.025 - 1e-8 && gap <= handOrderFastRepeatGapSeconds + 1e-8
        && !handOrderIsEighthOrSlower(gap, first);
}

inline bool handOrderSameKeyRebound(const TimelineNoteMarker& first, const TimelineNoteMarker& second)
{
    const double gap = second.second - first.second;
    // Use the actual interval across timing controls and empty subdivisions.
    return handOrderIsButtonStrike(first) && handOrderIsButtonStrike(second)
        && first.lane == second.lane && gap >= 0.075 - 1e-8
        && gap <= handOrderMaximumReboundGapSeconds + 1e-8 && gap * first.tempoBpm < 60.0 - 1e-8
        && (gap >= 0.12 - 1e-8 || handOrderIsEighthOrSlower(gap, first));
}

inline double handOrderGridSeconds(const TimelineNoteMarker& marker)
{
    return std::isfinite(marker.tempoBpm) && marker.tempoBpm > 0 && marker.subdivision > 0
        ? 240.0 / (marker.tempoBpm * marker.subdivision) : 0;
}

inline bool handOrderTightSlideJoin(const TimelineNoteMarker& first, const TimelineNoteMarker& next)
{
    const double gap = next.slideTraceSecond - first.endSecond;
    const bool sharedEndpoint = first.endLane == next.lane;
    const bool reciprocal = sharedEndpoint && first.lane == next.endLane;
    if (reciprocal && gap >= -1e-8 && first.tempoBpm > 0.0 && next.tempoBpm > 0.0)
        return gap <= qMin(0.6, 60.0 / qMax(first.tempoBpm, next.tempoBpm)) + 1e-8;
    return std::abs(gap) <= (sharedEndpoint ? 0.15 : 0.07) + 1e-8;
}
inline double handOrderPseudoEachTolerance(const TimelineNoteMarker& first, const TimelineNoteMarker& second)
{
    Q_UNUSED(first); Q_UNUSED(second);
    // Inputs inside a modeled short 25ms contact are near-simultaneous. The
    // exact boundary remains sequential; no BPM or written denominator enters.
    return 0.025;
}
inline bool handOrderRegularInputStep(const TimelineNoteMarker& first, const TimelineNoteMarker& second,
    bool requireFast = false)
{
    const double grid = handOrderGridSeconds(first);
    const double gap = second.second - first.second;
    return grid > 0 && handOrderGridSeconds(second) > 0
        && (!requireFast || grid <= handOrderMaximumInteractionGapSeconds + 1e-8)
        && gap >= grid * 0.9 - 1e-8 && gap <= grid * 1.1 + 1e-8;
}
inline bool handOrderCompactAlternatingSlideEntry(const TimelineNoteMarker& priorA, const TimelineNoteMarker& priorB,
    const TimelineNoteMarker& first, const TimelineNoteMarker& second,
    const TimelineNoteMarker& third, const TimelineNoteMarker& last)
{
    if (first.type != QLatin1String("slide") || !handOrderHasStarStrike(first)
        || std::abs(first.lane - second.lane) != 4
        || first.lane != third.lane || second.lane != last.lane) return false;
    const auto crossesSeam = [](int from, int to) {
        const int distance = std::abs(from - to);
        return ((from >= 5) != (to >= 5)) && (distance == 1 || distance == 7);
    };
    if (!crossesSeam(priorA.lane, first.lane) || !crossesSeam(priorB.lane, second.lane)) return false;
    for (const auto* tap : {&priorA, &priorB, &second, &third, &last})
        if (tap->type != QLatin1String("tap") || !handOrderIsButtonStrike(*tap) || tap->isEach) return false;
    return !first.isEach && handOrderFastRepeatStep(priorB, first)
        && handOrderRegularInputStep(priorA, priorB, true) && handOrderRegularInputStep(priorB, first, true)
        && handOrderRegularInputStep(first, second, true) && handOrderRegularInputStep(second, third, true)
        && handOrderRegularInputStep(third, last, true);
}
inline bool handOrderPairedSlideLaunchEntry(const TimelineNoteMarker& entry, const TimelineNoteMarker& first,
    const TimelineNoteMarker& second, const TimelineNoteMarker& launchA, const TimelineNoteMarker& launchB)
{
    const int entryReach = std::abs(entry.lane - first.lane);
    if (entry.type != QLatin1String("tap") || launchA.type != QLatin1String("tap")
        || first.type != QLatin1String("slide") || second.type != QLatin1String("slide")
        || !handOrderHasStarStrike(first) || !handOrderHasStarStrike(second)
        || !handOrderIsButtonStrike(launchB) || first.lane == second.lane
        || first.lane != launchA.lane || second.lane != launchB.lane
        || (entry.lane >= 5) == (first.lane >= 5) || (first.lane >= 5) != (second.lane >= 5)
        || (entryReach != 1 && entryReach != 7)
        || std::abs(first.slideTraceSecond - launchA.second) > 1e-9
        || std::abs(second.slideTraceSecond - launchB.second) > 1e-9) return false;
    return !entry.isEach && !first.headEach && !second.headEach && !launchA.isEach && !launchB.isEach && !launchB.headEach
        && handOrderRegularInputStep(entry, first) && handOrderRegularInputStep(first, second)
        && handOrderRegularInputStep(second, launchA) && handOrderRegularInputStep(launchA, launchB);
}
inline bool handOrderLongitudinalStep(const TimelineNoteMarker& first, const TimelineNoteMarker& second)
{
    return handOrderIsButtonStrike(first) && handOrderIsButtonStrike(second) && first.lane == second.lane
        && handOrderFastRepeatStep(first, second)
        && handOrderRegularInputStep(first, second, true);
}
} // namespace miacode::chart
