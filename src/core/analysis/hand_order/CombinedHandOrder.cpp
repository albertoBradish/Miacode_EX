#include "core/analysis/hand_order/CombinedHandOrder.h"
#include "core/analysis/hand_order/HandOrderPhrases.h"

#include "common/TaskCancellation.h"
#include "core/analysis/hand_order/BasicHandOrderActions.h"
#include "core/analysis/hand_order/HandPlaySimulation.h"
#include "core/chart/model/HandOrderRhythm.h"
#include "core/chart/model/TouchPadAdjacency.h"
#include "core/analysis/hand_order/HandPlayRating.h"
#include "core/chart/transform/BasicHandOrderLayout.h"
#include "core/analysis/hand_order/PatternHandOrderOptimization.h"
#include "core/chart/document/AdvancedMetadata.h"
#include "core/chart/model/HandOrderHoldLock.h"
#include "core/chart/parser/HandOrderAnnotationSyntax.h"
#include "core/chart/transform/ChartNormalization.h"
#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineF>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <tuple>
#include <utility>

namespace miacode::hand_order {
namespace {
using phrases::Stroke;
using phrases::timingTolerance;
constexpr double restedGap = 0.45;

bool equivalentNativeMarker(const TimelineNoteMarker& a, const TimelineNoteMarker& b)
{
    return a.type == b.type && a.lane == b.lane && a.endLane == b.endLane && a.touchPad == b.touchPad
        && std::abs(a.second - b.second) < timingTolerance
        && std::abs(a.endSecond - b.endSecond) < timingTolerance
        && std::abs(a.slideTraceSecond - b.slideTraceSecond) < timingTolerance
        && a.slideTrackKey == b.slideTrackKey && a.slideSegmentKeys == b.slideSegmentKeys
        && a.slideBranchIndex == b.slideBranchIndex && a.hasHeadStar == b.hasHeadStar
        && a.isMine == b.isMine && a.headMine == b.headMine && a.trackMine == b.trackMine
        && a.isEach == b.isEach && a.slideEach == b.slideEach && a.sameHeadSlide == b.sameHeadSlide
        && a.isBreak == b.isBreak && a.isEx == b.isEx && a.isFirework == b.isFirework
        && a.headBreak == b.headBreak && a.headEx == b.headEx && a.trackBreak == b.trackBreak
        && a.tapUsesStarMaterial == b.tapUsesStarMaterial
        && std::abs(a.hsMultiplier - b.hsMultiplier) < timingTolerance;
}

SimaiParseResult normalizedPatternInput(const QString& text, const SimaiParseResult& parsed,
    const simai::SimaiTimingMetadata& metadata, bool* used)
{
    *used = false;
    task::CancellationScope::check();
    const auto organized = chart_transform::normalizeChartText(text, metadata);
    if (!organized.ok) return parsed;
    task::CancellationScope::check();
    const auto normalized = SimaiParser::validateSyntax(organized.text, metadata);
    if (!normalized.ok || !normalized.annotationErrors.isEmpty()
        || normalized.noteMarkers.size() != parsed.noteMarkers.size()) return parsed;
    auto mapped = parsed;
    const auto count = parsed.noteMarkers.size();
    QVector<bool> matched(count, false);
    for (int i = 0, first = 0; i < count; ++i) {
        task::CancellationScope::checkpoint();
        auto& marker = mapped.noteMarkers[i];
        while (first < count && normalized.noteMarkers.at(first).second < marker.second - timingTolerance) ++first;
        int match = -1;
        for (int at = first; at < count && normalized.noteMarkers.at(at).second <= marker.second + timingTolerance; ++at) {
            if (!matched.at(at) && equivalentNativeMarker(marker, normalized.noteMarkers.at(at))) {
                match = at;
                break;
            }
        }
        if (match < 0) return parsed;
        matched[match] = true;
        // Native time, track ownership, original annotations and source
        // ranges stay authoritative. Structural rules see the organized grid.
        marker.tempoBpm = normalized.noteMarkers.at(match).tempoBpm;
        marker.subdivision = normalized.noteMarkers.at(match).subdivision;
    }
    *used = true;
    return mapped;
}

void clearSelectedPatternAssignments(SimaiParseResult& input, const QString& text, int begin, int end)
{
    if (!text.contains(QLatin1Char('~'))) return;
    if (begin == 0 && end == text.size()) {
        for (auto& marker : input.noteMarkers) {
            task::CancellationScope::checkpoint();
            clearHandOrderAssignment(marker);
        }
        return;
    }
    QVector<int> lines{0};
    for (int i = 0; i < text.size(); ++i)
        if (text.at(i) == QLatin1Char('\n')) lines.append(i + 1);
    QSet<int> selected;
    for (const auto& token : input.sourceTokens) {
        const int start = lines.at(token.line - 1) + token.col - 1;
        if (start < begin || start + token.length > end) continue;
        for (int i = 0; i < token.markerCount; ++i) selected.insert(token.firstParseOrder + i);
    }
    // Retain token coordinates for patches and any occupied hands outside the selection.
    for (auto& marker : input.noteMarkers) {
        task::CancellationScope::checkpoint();
        if (selected.contains(marker.parseOrder)) clearHandOrderAssignment(marker);
    }
}

using Hand = HandOrderHand;
using Layout = chart_transform::BasicHandOrderLayoutPlan;
using Work = HandOrderProgress;

int indexOf(Hand hand)
{
    return hand == Hand::Left ? 0 : hand == Hand::Right ? 1 : -1;
}

Hand handOf(int index)
{
    return index == 0 ? Hand::Left : index == 1 ? Hand::Right : Hand::Unspecified;
}

bool isSlide(const TimelineNoteMarker& note)
{
    return note.type == "slide" || note.type == "wifi";
}

QPointF buttonPoint(int lane)
{
    const double angle = (lane - 0.5) * std::numbers::pi / 4.0;
    return QPointF(std::sin(angle), -std::cos(angle)) * playExternalButtonRadius;
}

struct Source {
    int start, end;
    TokenParts parts;
    bool selected, locked;
};

struct Assignment {
    int head = -1;
    int track = -1;
    int secondWing = -1;
    QVector<double> exchanges;
};

bool samePad(const Stroke& a, const Stroke& b)
{
    if (a.trace || b.trace || a.touch != b.touch) return false;
    return a.touch ? a.note->touchPad == b.note->touchPad : a.note->lane == b.note->lane;
}

bool touchAtRelease(const TimelineNoteMarker& hold, const TimelineNoteMarker& note)
{
    return note.type == "touch" && std::abs(hold.endSecond - note.second) <= 1e-8;
}

bool nearbyTouch(const TimelineNoteMarker& hold, const TimelineNoteMarker& note)
{
    if (hold.type != "touch_hold" || (note.type != "touch" && note.type != "touch_hold")
        || !muri::padTokenIsValid(hold.touchPad) || !muri::padTokenIsValid(note.touchPad)) return false;
    const double separation = QLineF(muri::padCenter(hold.touchPad), muri::padCenter(note.touchPad)).length();
    // A moving touch may land just after release. Keep half the critical
    // window for acceleration and settling, then verify actual pad entry.
    if (touchAtRelease(hold, note))
        return separation / playFieldRadius <= playAbility(playRatingDefaultTier).sustainedSpeed
            * FullReplayProfile::touchCriticalSeconds / 2.0;
    return separation < muri::padRadius(hold.touchPad) + muri::padRadius(note.touchPad)
        + 2.0 * FullReplayProfile::maximumPalmRadius * playFieldRadius - timingTolerance;
}

bool canShareHold(const Stroke& hold, const Stroke& next)
{
    if (!hold.hold) return false;
    if (next.trace) return sameKeyHoldLaunch(*hold.note, *next.note)
        && std::abs(next.start - next.note->slideTraceSecond) < timingTolerance;
    return nearbyTouch(*hold.note, *next.note);
}

bool separateButtons(const Stroke& a, const Stroke& b)
{
    return !a.touch && !b.touch && !a.trace && !b.trace
        && std::abs(a.start - b.start) < timingTolerance && a.note->lane != b.note->lane;
}

QVector<Stroke> makeStrokes(const QVector<TimelineNoteMarker>& notes, const Layout& layout,
    const QVector<const TimelineNoteMarker*>& hints, const QVector<int>& owners, const QVector<Source>& sources)
{
    QVector<Stroke> strokes;
    for (const auto& note : notes) {
        task::CancellationScope::checkpoint();
        const int order = note.parseOrder;
        const auto& source = sources.at(owners.at(order));
        const auto* hint = hints.at(order);
        const bool slide = isSlide(note);
        if (!note.isMine && !note.headMine && (!slide || (note.hasHeadStar && note.slideBranchIndex == 0))) {
            Stroke head;
            head.note = &note;
            head.editable = source.selected && !source.locked;
            head.start = note.second;
            head.hold = isLockingHold(note);
            head.end = head.hold ? note.endSecond : note.second;
            head.touch = note.type == "touch" || note.type == "touch_hold";
            head.entry = head.exit = head.touch ? touchPadPoint(note.touchPad) : buttonPoint(note.lane);
            head.fixed = source.locked ? indexOf(note.handOrderHead) : -1;
            head.preferred = hint ? indexOf(hint->handOrderHead) : -1;
            head.preference = layout.gestureHeads.contains(order) ? 5.0
                : layout.configuredHeads.contains(order) ? 3.5 : 1.1;
            strokes.append(head);
        }
        if (!slide || note.trackMine || note.endSecond < note.slideTraceSecond) continue;
        const bool wifi = note.type == "wifi";
        const bool split = wifi && (!source.locked || note.handOrderWifiMode == HandOrderWifiMode::Split);
        for (int sector = 0; sector < (split ? 2 : 1); ++sector) {
            const auto stops = !source.locked ? QVector<HandOrderTrackStop>{} : split
                ? note.handOrderWifiSectorStops.value(sector) : note.handOrderTrackStops;
            ContactAction path;
            if (!wifi && stops.size() > 1) buildSlideContactPath(note, path);
            const double duration = note.endSecond - note.slideTraceSecond;
            for (int part = 0; part < qMax(1, int(stops.size())); ++part) {
                Stroke trace;
                trace.trace = true;
                trace.editable = source.selected && !source.locked;
                trace.note = &note;
                trace.sector = split ? sector : -1;
                const auto stop = stops.value(part);
                trace.start = note.slideTraceSecond + duration * stop.progress;
                trace.end = part + 1 < stops.size() ? note.slideTraceSecond + duration * stops.at(part + 1).progress : note.endSecond;
                trace.fixed = indexOf(stop.hand);
                trace.entry = chart_transform::basicLayoutTrackStartPoint(note) / playFieldRadius;
                trace.exit = buttonPoint(note.endLane) * 0.8;
                if (wifi) {
                    const auto wing = note.wifiLanePoints.value(split ? sector * 2 : 1);
                    if (!wing.isEmpty()) trace.exit = wing.last() / playFieldRadius;
                    trace.preferred = indexOf(chart_transform::basicLayoutWifiSectorHand(note, sector));
                    trace.preference = 8.0;
                } else {
                    if (!note.slideSegmentPoints.isEmpty() && !note.slideSegmentPoints.last().isEmpty())
                        trace.exit = note.slideSegmentPoints.last().last() / playFieldRadius;
                    if (!path.points.isEmpty()) {
                        trace.entry = contactPosition(path, trace.start);
                        trace.exit = contactPosition(path, trace.end);
                    }
                    trace.preferred = hint ? indexOf(hint->handOrderTrackStops.value(0).hand) : -1;
                    trace.preference = layout.tapLaneReservedTracks.contains(order) ? 13.0
                        : layout.gestureTracks.contains(order) ? 5.5 : 1.8;
                }
                if (!std::isfinite(trace.entry.x()) || !std::isfinite(trace.entry.y()))
                    trace.entry = buttonPoint(note.lane) * 0.8;
                strokes.append(trace);
            }
        }
    }
    std::stable_sort(strokes.begin(), strokes.end(), [](const Stroke& a, const Stroke& b) {
        const auto when = [](const Stroke& s) {
            return std::tuple(qRound64(s.start * 1e6), s.trace, s.touch, s.note->parseOrder, s.sector);
        };
        return when(a) < when(b);
    });
    chart::orderHandOrderContacts(strokes, [](const Stroke& s) { return s.trace ? nullptr : s.note; });
    return strokes;
}

// Two branches may start together but fan out in opposite directions.
// Estimate their relative order along the playable part of each path,
// rather than tying both assignments to the shared star's location.
void planFork(Stroke& a, Stroke& b)
{
    if (a.note->type != "slide" || b.note->type != "slide" || !a.editable || !b.editable
        || a.note->lane != b.note->lane || a.note->endLane == b.note->endLane
        || a.note->slideSegmentKeys.size() != 1 || b.note->slideSegmentKeys.size() != 1
        || std::abs(a.end - b.end) > timingTolerance) return;
    ContactAction first, second;
    if (!buildSlideContactPath(*a.note, first) || !buildSlideContactPath(*b.note, second)) return;
    double side = 0.0;
    for (double fraction : {0.25, 0.5, 0.75, 1.0}) {
        const double time = std::lerp(a.start, a.end, fraction);
        const double dx = contactPosition(first, time).x() - contactPosition(second, time).x();
        if (side * dx < -0.01) return;
        side += dx;
    }
    if (std::abs(side) < 1.0) return;
    a.preferred = int(side > 0);
    b.preferred = 1 - a.preferred;
    a.preference = b.preference = 10.0;
}

void connectStrokes(QVector<Stroke>& strokes, const Layout& layout, int noteCount, const BasicParameters& parameters)
{
    QVector<int> heads(noteCount, -1), traces(noteCount, -1);
    for (int i = 0; i < strokes.size(); ++i) {
        auto& stroke = strokes[i];
        const int order = stroke.note->parseOrder;
        if (!stroke.trace) {
            heads[order] = i;
            continue;
        }
        if (traces.at(order) < 0) traces[order] = i;
        const int head = heads.at(order);
        if (head >= 0 && stroke.sector < 0) {
            const bool separate = layout.keySweepSplitTracks.contains(order);
            const bool keep = layout.keySweepKeepTracks.contains(order);
            stroke.links.append({head, separate, separate || keep ? 10.0 : 3.6});
        }
    }
    const auto link = [&](const QVector<int>& indexes, int from, int to, bool alternate, double weight) {
        const int a = indexes.value(from, -1), b = indexes.value(to, -1);
        if (a >= 0 && b > a) strokes[b].links.append({a, alternate, weight});
    };
    for (const auto& [a, b] : layout.oneStrokeLinks) link(traces, a, b, false, 7.0);
    for (const auto& [a, b] : layout.windingLinks) link(heads, a, b, false, 7.0);
    for (const auto& [a, b] : layout.reboundLinks) link(heads, a, b, false, 4.0);
    for (const auto& [a, b] : layout.relaxedReboundLinks) link(heads, a, b, false, 2.5);
    for (const auto& [a, b] : layout.interactionLinks) link(heads, a, b, true, 7.0);
    for (const auto& [a, b] : layout.alternatingSweepLinks) link(heads, a, b, true, 7.0);
    for (const auto& [a, b, change] : layout.phaseLinks) link(heads, a, b, change, 10.0);
    for (const auto& [a, b] : layout.sweepLinks) {
        link(heads, a, b, false, 12.0);
        if (heads.at(a) >= 0 && heads.at(b) >= 0 && strokes.at(heads.at(b)).touch) {
            // The gesture votes once, at entry. Later pads follow the
            // actual wrist even if a Hold or a user mark changed it.
            auto& next = strokes[heads.at(b)];
            next.followsSweepEntry = true;
            next.preferred = -1;
            next.preference = 0.0;
            continue;
        }
        if (heads.at(a) >= 0) strokes[heads.at(a)].sweep = true;
        if (heads.at(b) >= 0) strokes[heads.at(b)].sweep = true;
    }

    // Bind taps at the instant of launch to the tracing hand. A waiting
    // slide never occupies that hand before the first contact.
    double holdUntil = -std::numeric_limits<double>::infinity();
    int nextHold = 0;
    for (int i = 0; i < strokes.size();) {
        int end = i + 1;
        while (end < strokes.size() && std::abs(strokes.at(end).start - strokes.at(i).start) < timingTolerance) ++end;
        int firstTrace = i;
        while (firstTrace < end && !strokes.at(firstTrace).trace) ++firstTrace;
        for (int j = i; j < firstTrace; ++j) {
            if (strokes.at(j).hold) holdUntil = qMax(holdUntil, strokes.at(j).end);
        }
        if (end - firstTrace == 2 && holdUntil + timingTolerance < strokes.at(i).start) {
            nextHold = qMax(nextHold, end);
            while (nextHold < strokes.size() && !strokes.at(nextHold).hold) ++nextHold;
            auto& a = strokes[firstTrace];
            auto& b = strokes[firstTrace + 1];
            if (nextHold == strokes.size() || strokes.at(nextHold).start > a.end + timingTolerance) {
                if (a.note->lane == b.note->lane) planFork(a, b);
                phrases::planPairedSlides(a, b);
            }
            // Side-by-side horizontal tracks have equal x at both ends.
            // The outside hand takes the upper rail, even when both hands
            // have to cross the ring to start the return stroke.
            if (a.note->type == "slide" && b.note->type == "slide" && !a.crosses() && !b.crosses()
                && std::abs(a.entry.x() - b.entry.x()) < 0.01 && std::abs(a.exit.x() - b.exit.x()) < 0.01
                && std::abs(a.entry.y() - b.entry.y()) > 0.3 && a.entry.x() * a.exit.x() < 0
                && (a.entry.y() - b.entry.y()) * (a.exit.y() - b.exit.y()) > 0) {
                a.preferred = int((a.entry.y() < b.entry.y()) == (a.entry.x() > 0));
                b.preferred = 1 - a.preferred;
                a.preference = b.preference = 14.0;
                for (const auto* stroke : {&a, &b}) {
                    const int h = heads.at(stroke->note->parseOrder);
                    if (h < 0 || strokes.at(h).sweep) continue;
                    strokes[h].preferred = stroke->preferred;
                    strokes[h].preference = 12.0;
                }
            }
        }
        // A compact sensor cluster is one palm movement. When an outside
        // key is also present, reserve the other hand for the whole cluster.
        int touchStart = firstTrace;
        while (touchStart > i && strokes.at(touchStart - 1).touch) --touchStart;
        const int sensors = firstTrace - touchStart;
        if (sensors > 8 && touchStart == i && firstTrace == end) {
            // Start a large simultaneous fan on both sides of the ring.
            // Keep each palm on its side while moving between clusters.
            for (int j = touchStart; j < firstTrace; ++j) {
                auto& hit = strokes[j];
                if (hit.hold || hit.note->onSlide || std::abs(hit.entry.x()) < 0.10) continue;
                hit.preferred = int(hit.entry.x() > 0);
                hit.preference = 14.0;
            }
        }
        if (sensors >= 2 && sensors <= 8 && touchStart - i <= 1 && firstTrace == end) {
            QPointF center;
            bool compact = true;
            for (int j = touchStart; j < firstTrace; ++j) {
                const auto& hit = strokes.at(j);
                center += hit.entry;
                compact &= !hit.hold && !hit.note->onSlide;
            }
            center /= sensors;
            int covered = 0;
            for (int j = touchStart; j < firstTrace; ++j) {
                const auto& hit = strokes.at(j);
                const double reach = FullReplayProfile::maximumPalmRadius
                    + muri::padRadius(hit.note->touchPad) / playFieldRadius;
                covered += QLineF(hit.entry, center).length() <= reach + timingTolerance;
            }
            const bool withKey = touchStart > i;
            // A button can leave only one hand for a short rolling touch
            // group. Widely separated pads still need a separate approach.
            const bool reachable = withKey ? covered * 2 > sensors : covered == sensors && sensors <= 4;
            if (compact && reachable) {
                for (int j = touchStart; j < firstTrace; ++j) {
                    if (j > touchStart) strokes[j].links.append({touchStart, false, 22.0});
                    if (withKey) strokes[j].links.append({i, true, 25.0});
                }
            }
        }
        for (int j = i; j < end; ++j) {
            auto& current = strokes[j];
            if (j < firstTrace) current.chord = firstTrace - i > 1;
            for (int k = i; k < j && k < firstTrace; ++k) {
                const auto& other = strokes.at(k);
                if (other.touch || other.note->lane != current.note->lane || other.hold) continue;
                if (current.trace && current.sector < 0 && std::abs(current.start - current.note->slideTraceSecond) < timingTolerance)
                    current.links.append({k, false, 10.0});
                else if (!current.trace && isSlide(*current.note) && isSlide(*other.note))
                    current.links.append({k, false, 12.0});
            }
        }
        i = end;
    }

    // An isolated star after a rest can start on its own side. The preceding
    // slide may have ended nearby, but its wrist need not lead the next one.
    int lastStrike = -1;
    for (int i = 0; i < strokes.size(); ++i) {
        auto& s = strokes[i];
        if (s.trace) continue;
        if (isSlide(*s.note) && !s.chord && (lastStrike < 0 || s.start - strokes.at(lastStrike).start >= restedGap)) {
            s.preferred = indexOf(chart_transform::basicLayoutHeadHand(*s.note));
            s.preference = 5.0;
            const int body = traces.at(s.note->parseOrder);
            if (body >= 0 && strokes.at(body).sector < 0 && !layout.tapLaneReservedTracks.contains(s.note->parseOrder))
                strokes[body].links.append({i, false, 6.0});
        }
        lastStrike = i;
    }
    // Carry a sweep through an opening jack. Its last hit is also the first
    // key of the sweep, so a rapid return can change hands at that key.
    const double sweepGap = chart::handOrderSweepGapSeconds(parameters.sweepThreshold);
    const auto step = [](int a, int b) {
        const int diff = (b - a + 8) % 8;
        return diff == 1 ? 1 : diff == 7 ? -1 : 0;
    };
    for (int i = 0; i + 2 < strokes.size(); ++i) {
        auto& a = strokes[i];
        auto& b = strokes[i + 1];
        auto& c = strokes[i + 2];
        const auto single = [](const Stroke& s) { return !s.trace && !s.hold && !s.touch && !s.chord; };
        if (!single(a) || !single(b) || !single(c)) continue;
        const int direction = step(a.note->lane, b.note->lane);
        if (direction == 0 || direction != step(b.note->lane, c.note->lane)
            || b.start - a.start > sweepGap + timingTolerance || c.start - b.start > sweepGap + timingTolerance) continue;
        a.sweep = b.sweep = c.sweep = true;
        const auto sweepEdge = [&](Stroke& target, int from) {
            target.links.removeIf([&](const auto& link) { return link.previous == from; });
            // During a tight sweep a new hand cannot approach between
            // successive adjacent strikes. Keep the full motion together.
            const bool tight = target.start - strokes.at(from).start < 0.060;
            target.links.append({from, false, tight ? 42.0 : 17.0});
        };
        sweepEdge(b, i);
        sweepEdge(c, i + 1);
        if (i > 0 && single(strokes.at(i - 1)) && samePad(strokes.at(i - 1), a)
            && a.start - strokes.at(i - 1).start < 0.13)
            a.links.append({i - 1, true, 46.0});
    }

    // Two single hits at the seam can be an inward motion before an
    // outgoing Each. Either member of the Each could otherwise create
    // an accidental three-key sweep just by being written first.
    for (int i = 0; i + 2 < strokes.size(); ++i) {
        auto& a = strokes[i];
        auto& b = strokes[i + 1];
        if (a.trace || b.trace || a.touch || b.touch || a.chord || b.chord || !strokes.at(i + 2).chord
            || a.entry.x() * b.entry.x() >= 0 || !step(a.note->lane, b.note->lane)) continue;
        const auto& first = strokes.at(i + 2);
        const double gap = b.start - a.start;
        const auto neighbour = [&](const Stroke& next) {
            return next.note->type == "tap" && next.note->lane != a.note->lane
                && next.note->lane != b.note->lane && (step(a.note->lane, next.note->lane)
                || step(b.note->lane, next.note->lane));
        };
        const bool landing = i + 3 < strokes.size() && first.start == strokes.at(i + 3).start
            && first.entry.x() * strokes.at(i + 3).entry.x() < 0 && neighbour(first) && neighbour(strokes.at(i + 3))
            && a.note->type == "tap" && b.note->type == "tap"
            && gap >= 0.06 - timingTolerance && gap <= chart::handOrderFastRepeatGapSeconds + timingTolerance
            && std::abs(first.start - b.start - gap) < timingTolerance
            && (!i || strokes.at(i - 1).chord || a.start - strokes.at(i - 1).start > 1.5 * gap);
        if (!landing && (a.sweep || b.sweep || !i || !strokes.at(i - 1).chord)) continue;
        a.preferred = indexOf(chart_transform::basicLayoutHeadHand(*a.note));
        b.preferred = indexOf(chart_transform::basicLayoutHeadHand(*b.note));
        a.preference = b.preference = landing ? 14.0 : 6.0;
        b.links.append({i, true, landing ? 32.0 : 5.0});
    }
    phrases::connectPlayerPhrases(strokes, heads, parameters.sweepThreshold, parameters.difficulty);
    // Reject even a proposed Hold that would consume a later explicit
    // contact. This matters when the fixed note is outside the selection.
    for (int i = 0; i < strokes.size(); ++i) {
        task::CancellationScope::checkpoint();
        auto& current = strokes[i];
        for (int j = i + 1; j < strokes.size(); ++j) {
            task::CancellationScope::checkpoint();
            const auto& next = strokes.at(j);
            if (next.start > current.end + timingTolerance) break;
            if (next.fixed < 0) continue;
            if (separateButtons(current, next) || ((current.hold || next.hold) && !samePad(current, next))) {
                current.forbidden |= 1 << next.fixed;
                if (!canShareHold(current, next)
                    && !(std::abs(current.start - next.start) < timingTolerance && canShareHold(next, current)))
                    current.sharedForbidden |= 1 << next.fixed;
            }
        }
    }
}

struct Route {
    double cost = 0.0;
    std::array<int, 2> last{-1, -1};
    using ActiveHolds = std::array<int, 4>;
    std::array<ActiveHolds, 2> held{ActiveHolds{-1, -1, -1, -1}, ActiveHolds{-1, -1, -1, -1}};
    std::array<int, 2> tracing{-1, -1};
    std::array<int, 2> button{-1, -1};
    int parent = -1;
    quint64 right = 0;
    quint64 assigned = 0;
    int hand = -1;
};

double travelCost(const Stroke& previous, const Stroke& next, bool pairedLaunch)
{
    const double gap = next.start - previous.end;
    if (gap > restedGap) return 0.0;
    const double distance = QLineF(previous.exit, next.entry).length();
    const bool strikePair = !previous.trace && !next.trace;
    const bool touchGroup = strikePair && previous.touch && next.touch
        && std::abs(previous.start - next.start) < timingTolerance
        && (distance < 0.48 || touchPadsAdjacent(previous.note->touchPad, next.note->touchPad));
    if (touchGroup) return 0.05;
    // Consecutive zones on a moving palm need no second button strike.
    // A quick two-handed fan still has two distinct contacts at each tick.
    if (strikePair && previous.touch && next.touch && !previous.hold && !next.hold
        && !previous.note->onSlide && !next.note->onSlide && gap > timingTolerance && gap < 0.024
        && chart::touchPadsCanSweep(previous.note->touchPad, next.note->touchPad))
        return distance / (gap + FullReplayProfile::touchCriticalSeconds) * 0.082;
    if (strikePair && gap < 0.024 && !samePad(previous, next)) return 70.0;
    if (strikePair && !previous.touch && !next.touch && previous.sweep && gap < 0.085) {
        // A change of direction or a jump to a new page requires lifting.
        // The other hand can already be in position while this one sweeps.
        const double travel = qMax(0.0, distance - 0.24);
        if (travel > 20.0 * gap && distance > 1.25)
            return 45.0 + 18.0 * qMin(1.0, travel - 20.0 * gap);
    }
    if (previous.trace && next.trace && previous.note == next.note && next.sector == 1)
        return 21.0; // Single-hand Wifi if the other hand is busy.
    if (previous.trace && next.trace && std::abs(previous.start - next.start) < timingTolerance)
        return 60.0;
    if (gap < -timingTolerance) {
        if (next.touch && previous.trace && next.note->onSlide) return 1.5;
        return 16.0 + qMin(36.0, -gap * 145.0) + 5.0 * distance;
    }
    if (next.trace && !previous.touch && !previous.trace && previous.note->lane == next.note->lane
        && gap < 0.055) return 0.0;
    // A simultaneous outer strike away from the launch pad blocks the
    // tracing hand, even on two adjacent keys. The head and the start of
    // a slide are different contacts, priced at their real timestamps.
    if (next.earlyLanding && !previous.trace && !previous.touch
        && previous.note->lane == next.note->endLane && std::abs(gap) <= timingTolerance) return 0.0;
    if (next.trace && !previous.touch && !previous.trace && !previous.hold && !previous.sweep
        && previous.note->lane != next.note->lane && std::abs(gap) <= timingTolerance
        && distance > 0.50) return 28.0;
    // At a tail, the free hand can strike the next star while the tracing
    // hand is still finishing at a different button. An exit on the star
    // itself, an early landing or a swept pair can reuse that hand. In a
    // windmill the other hand is already starting a different slide.
    if (previous.trace && !previous.earlyLanding && !previous.crosses() && !next.trace
        && next.note->type == "slide" && !pairedLaunch && !next.chord && !next.sweep && !next.rail
        && previous.note->endLane != next.note->lane && std::abs(gap) <= timingTolerance
        && distance > 0.50) return 28.0;
    // Radius units. At a tail the previous stroke already decelerates, and
    // at a launch the first zone tolerates a small delay.
    const double available = gap + (previous.trace || next.trace ? 0.048 : 0.012);
    const double speed = distance / available;
    const double excess = qMax(0.0, speed - 12.0);
    double cost = std::min(23.0, speed * 0.082 + excess * excess * 0.044);
    if (strikePair && !previous.touch && !next.touch && !previous.hold && !next.hold
        && !(previous.sweep && next.sweep)) {
        if (gap < 0.048) cost += 12.0;
        else if (gap < 0.120 - timingTolerance && !chart::handOrderIsEighthOrSlower(gap, *previous.note))
            cost += 1.0 + 3.0 * (0.120 - gap) / 0.072;
    }
    return cost;
}

bool advance(Route& route, int i, int hand, const QVector<Stroke>& strokes)
{
    const auto& action = strokes.at(i);
    const int forbidden = action.allowSharing ? action.sharedForbidden : action.forbidden;
    if (action.fixed < 0 && (forbidden & (1 << hand))) return false;
    auto& button = route.button[hand];
    if (action.fixed < 0 && button >= 0 && separateButtons(strokes.at(button), action)) return false;
    if (!action.trace && !action.touch) button = i;
    auto& held = route.held[hand];
    auto& tracing = route.tracing[hand];
    bool shared = false;
    double releaseTravel = 0.0;
    for (int& anchor : held) {
        if (anchor >= 0 && strokes.at(anchor).end + timingTolerance < action.start) anchor = -1;
        if (anchor < 0 || samePad(strokes.at(anchor), action) || action.fixed >= 0) continue;
        if (!action.allowSharing || !canShareHold(strokes.at(anchor), action)) return false;
        shared = true;
        const auto& hold = strokes.at(anchor);
        if (touchAtRelease(*hold.note, *action.note))
            releaseTravel = qMax(releaseTravel, QLineF(hold.exit, action.entry).length());
    }
    if (action.hold && action.allowSharing && action.fixed < 0) {
        // Simultaneous touches may precede their held neighbour in the
        // source. Check the entire palm, including contacts before last.
        for (int j = i - 1; j >= 0 && i - j <= 64; --j) {
            const auto& other = strokes.at(j);
            if (other.start < action.start - timingTolerance) break;
            const auto bit = quint64(1) << (i - j - 1);
            if (!(route.assigned & bit) || int(bool(route.right & bit)) != hand) continue;
            if (!samePad(other, action) && !canShareHold(action, other)) return false;
        }
    }
    if (tracing >= 0 && strokes.at(tracing).end + timingTolerance < action.start) tracing = -1;
    if (action.fixed < 0 && action.hold && tracing >= 0) return false;

    double cost = action.preferred >= 0 && action.preferred != hand ? action.preference : 0.0;
    // Split a fan between the two departing palms before relying on a
    // single-hand cluster. The replay still needs to see every contact.
    const auto& otherHolds = route.held[1 - hand];
    const bool releasingBoth = releaseTravel > 0.0 && std::any_of(otherHolds.begin(), otherHolds.end(), [&](int j) {
        return j >= 0 && strokes.at(j).touch && touchAtRelease(*strokes.at(j).note, *action.note);
    });
    if (releasingBoth) cost = 24.0 * releaseTravel * releaseTravel;
    const double across = hand == 0 ? action.entry.x() : -action.entry.x();
    if (across > 0.0) cost += (action.sweep || action.followsSweepEntry ? 0.22 : 1.30) * across * across;
    for (const auto& link : action.links) {
        if (releasingBoth && strokes.at(link.previous).touch && !strokes.at(link.previous).hold) continue;
        const int offset = i - link.previous - 1;
        if (offset < 0 || offset >= 64 || !((route.assigned >> offset) & 1)) continue;
        const int earlier = (route.right >> offset) & 1;
        if ((earlier != hand) != link.alternate) cost += link.weight;
    }
    const int prior = route.last[hand];
    const int opposite = route.last[1 - hand];
    if (prior >= 0) {
        const auto& previous = strokes.at(prior);
        if (std::abs(action.start - previous.start) < timingTolerance) {
            if (action.crosses() && previous.crosses()) return false;
            if (action.hold && action.fixed < 0 && !samePad(previous, action)) {
                if (!action.allowSharing || !canShareHold(action, previous)) return false;
                shared = true;
            }
        }
        const bool pairedLaunch = i + 1 < strokes.size() && strokes.at(i + 1).trace
            && std::abs(strokes.at(i + 1).start - action.start) <= timingTolerance
            && strokes.at(i + 1).note->lane != action.note->lane;
        cost += shared ? 2.0 + 3.0 * QLineF(previous.exit, action.entry).length()
                       : travelCost(previous, action, pairedLaunch);
        if (releasingBoth && previous.touch && std::abs(previous.start - action.start) <= timingTolerance)
            cost -= 2.0;
        if (previous.hold && action.start > previous.end && action.start - previous.end < 0.12 - timingTolerance
            && !samePad(previous, action)) cost += 1.0;
    }
    if (opposite >= 0) {
        const auto& other = strokes.at(opposite);
        if (std::abs(other.start - action.start) < timingTolerance && !action.trace && !other.trace) {
            const double crossed = hand == 0 ? action.entry.x() - other.entry.x() : other.entry.x() - action.entry.x();
            if (!action.rail && !other.rail && !action.sweep && !other.sweep) {
                if (crossed > timingTolerance) cost += 3.5 + 7.0 * crossed;
                // For aligned keys on one side, put the outside arm above
                // the inside arm. Both mirror images get the same penalty.
                if (!action.touch && !other.touch && !samePad(action, other) && std::abs(crossed) <= timingTolerance
                    && (action.entry.y() > other.entry.y()) == (across < 0.0)) cost += 3.0;
            }
            if (action.touch && other.touch && touchPadsAdjacent(action.note->touchPad, other.note->touchPad))
                cost += 1.0;
        }
        // When a new star is struck on a previous slide's launch beat,
        // the outside key and the inside starting pad form a physical pair.
        if (action.trace && action.sector < 0 && !action.crosses() && !other.touch && !other.trace
            && !other.chord && !other.sweep && !other.rail && !other.hold && other.note->type == "slide"
            && std::abs(other.start - action.start) < timingTolerance && action.note->lane != other.note->lane
            && action.end - action.start < action.start - action.note->second - timingTolerance) {
            const double crossed = hand == 0 ? action.entry.x() - other.entry.x() : other.entry.x() - action.entry.x();
            if (crossed > 0.12) cost += 5.0 + 5.0 * crossed;
        }
        // A player usually leaves the held button on its natural side.
        // Charge a sustained crossover by its actual overlap, not just
        // when the two buttons happen to start on the same tick.
        if (other.hold && !action.trace && !action.touch && !other.touch
            && other.start + timingTolerance < action.start && other.end >= action.start - timingTolerance) {
            const double crossed = hand == 0 ? action.entry.x() - other.entry.x() : other.entry.x() - action.entry.x();
            if (crossed > 0.0) cost += 2.5 * crossed;
        }
        if (samePad(other, action) && other.start < action.start && !other.hold
            && chart::handOrderSameKeyRebound(*other.note, *action.note) && !action.chord && !action.sweep
            && opposite == i - 1) cost += 2.6;
    }
    if (action.hold) {
        auto slot = std::find(held.begin(), held.end(), -1);
        if (slot == held.end() && action.fixed < 0) return false;
        if (slot != held.end()) *slot = i;
    }
    if (action.trace && (tracing < 0 || strokes.at(tracing).end < action.end)) tracing = i;
    if (prior < 0 || strokes.at(prior).end <= action.end + timingTolerance) route.last[hand] = i;
    route.cost += cost;
    return true;
}

// Retain alternate entry hands until their exits have been priced. Backlinks
// keep the cost of extending a route independent of the chart length.
QVector<int> solveRoute(const QVector<Stroke>& strokes, int width, BasicResult& output,
    qint64 budget, const HandOrderProgressCallback& progress = {}, int pass = 1)
{
    struct Decision { int parent, hand; };
    QVector<Decision> tree;
    // Two paths with the same hands at rest can still owe different
    // launch or rebound assignments. Keep them distinct until the last
    // live link is evaluated, then merge them immediately.
    QVector<quint64> live(strokes.size(), 0);
    quint64 pending = 0;
    for (int i = int(strokes.size()) - 1; i >= 0; --i) {
        live[i] = pending;
        pending >>= 1;
        if (i > 0 && std::abs(strokes.at(i).start - strokes.at(i - 1).start) < timingTolerance)
            pending |= 1;
        // A shared Hold checks the entire simultaneous palm in advance().
        if (strokes.at(i).hold && strokes.at(i).allowSharing) {
            for (int j = i - 1; j >= 0 && i - j <= 64; --j) {
                if (strokes.at(j).start < strokes.at(i).start - timingTolerance) break;
                pending |= quint64(1) << (i - j - 1);
            }
        }
        for (const auto& link : strokes.at(i).links) {
            const int delta = i - link.previous;
            if (delta >= 1 && delta <= 64) pending |= quint64(1) << (delta - 1);
        }
    }
    QVector<Route> current(1), next;
    const int count = int(strokes.size());
    current.reserve(width);
    next.reserve(width * 2);
    tree.reserve(qMin(count, 4096) * width);
    for (int i = 0; i < count; ++i) {
        task::CancellationScope::check();
        if (progress && i % 32 == 0)
            progress({Work::Decisions, (pass - 1) * count + i, 2 * count, 1, 1, 0, -1, Work::ContextSearch});
        next.clear();
        const auto& action = strokes.at(i);
        for (const auto& route : std::as_const(current)) {
            bool placed = false;
            // Stable ties mirror with the incoming gesture, including a
            // symmetric pattern with identical total cost on either hand.
            const int near = int(action.entry.x() > timingTolerance);
            for (int hand : {near, 1 - near}) {
                if ((action.fixed >= 0 && action.fixed != hand)
                    || (action.pinned >= 0 && action.pinned != hand)) continue;
                if (output.workUsed >= budget) {
                    output.workLimited = output.truncated = true;
                    return {};
                }
                ++output.workUsed;
                Route candidate = route;
                if (!advance(candidate, i, hand, strokes)) continue;
                candidate.hand = hand;
                placed = true;
                next.append(candidate);
            }
            // An impossible third contact between two locked Holds must not
            // silently release a hand, or discard the rest of the phrase.
            if (!placed) {
                Route skip = route;
                skip.hand = -1;
                skip.cost += 500.0;
                next.append(skip);
            }
        }
        std::stable_sort(next.begin(), next.end(), [](const auto& a, const auto& b) { return a.cost < b.cost; });
        current.clear();
        for (auto& route : next) {
            route.right = (route.right << 1) | quint64(route.hand == 1);
            route.assigned = (route.assigned << 1) | quint64(route.hand >= 0);
            const bool duplicate = std::any_of(current.cbegin(), current.cend(), [&](const Route& kept) {
                return kept.last == route.last && kept.held == route.held && kept.tracing == route.tracing
                    && kept.button == route.button
                    && (((kept.right ^ route.right) | (kept.assigned ^ route.assigned)) & live.at(i)) == 0;
            });
            if (duplicate) continue;
            tree.append(Decision{route.parent, route.hand});
            route.parent = int(tree.size()) - 1;
            current.append(route);
            if (current.size() == width) break;
        }
    }

    QVector<int> result(count);
    int cursor = current.first().parent;
    for (int i = count - 1; i >= 0; --i) {
        result[i] = tree.at(cursor).hand;
        cursor = tree.at(cursor).parent;
    }
    return result;
}

// Match unoccupied button phrases across mirrors and proportional tempo
// changes. Do not propagate a fingering across the sweep or rebound limit.
constexpr int repeatLength = 5;

QString tapShape(const QVector<Stroke>& strokes, int first, double sweepGap, bool mirror, int length = repeatLength)
{
    double unit = std::numeric_limits<double>::infinity();
    for (int j = first; j < first + length; ++j) {
        if (!strokes.at(j).freeTap) return {};
        if (j == first) continue;
        const double gap = strokes.at(j).start - strokes.at(j - 1).start;
        if (gap < 0.035 || gap > chart::handOrderMaximumInteractionGapSeconds + timingTolerance) return {};
        unit = qMin(unit, gap);
    }
    QString result = QStringLiteral("T");
    for (int j = first; j < first + length; ++j) {
        const int lane = strokes.at(j).note->lane;
        result.append(QChar('0' + (mirror ? 9 - lane : lane)));
        if (j + 1 == first + length) break;
        const double gap = strokes.at(j + 1).start - strokes.at(j).start;
        const int band = int(gap <= sweepGap + timingTolerance)
            + 2 * int(gap <= chart::handOrderFastRepeatGapSeconds + timingTolerance);
        result.append(QChar('A' + band));
        result.append(QChar(qRound(16.0 * gap / unit)));
    }
    return result;
}

bool linkRepeatedShapes(QVector<Stroke>& strokes, const QVector<int>& hands, int sweepThreshold)
{
    struct Occurrence { int index; int orientation; };
    QHash<QString, QVector<Occurrence>> runs;
    const double sweepGap = chart::handOrderSweepGapSeconds(sweepThreshold);
    QVector<QString> shapes;
    shapes.reserve(strokes.size());
    for (const auto& s : std::as_const(strokes)) {
        task::CancellationScope::checkpoint();
        const auto& m = *s.note;
        shapes.append(QStringLiteral("%1,%2,%3,%4,%5,%6,%7").arg(m.type).arg(m.lane).arg(m.touchPad)
            .arg(m.slideTrackKey).arg(s.trace).arg(s.sector).arg(qRound64((s.end - s.start) * 1000)));
    }
    for (int i = 0; i + repeatLength <= strokes.size(); ++i) {
        task::CancellationScope::checkpoint();
        const bool mirror = strokes.at(i).note->lane >= 5;
        const auto taps = tapShape(strokes, i, sweepGap, mirror);
        if (!taps.isEmpty()) {
            auto& group = runs[taps];
            if (group.isEmpty() || i - group.last().index >= repeatLength)
                group.append({i, mirror ? -1 : 1});
            continue;
        }
        // For occupied gestures retain the exact time, pad and path.
        QString key = shapes.at(i);
        for (int j = i + 1; j < i + repeatLength; ++j) {
            const double gap = strokes.at(j).start - strokes.at(j - 1).start;
            if (gap > 0.6) { key.clear(); break; }
            key += QLatin1Char('/') + QString::number(qRound64(gap * 1000)) + QLatin1Char(':') + shapes.at(j);
        }
        if (!key.isEmpty()) runs[key].append({i, 1});
    }
    QVector<int> votes(strokes.size(), 0);
    for (const auto& group : std::as_const(runs)) {
        if (group.size() < 2 || group.at(1).index - group.at(0).index < repeatLength) continue;
        for (int j = 0; j < repeatLength; ++j) {
            int sum = 0;
            for (auto [i, direction] : group) {
                if (hands.at(i + j) < 0) continue;
                const int weight = strokes.at(i + j).fixed >= 0 ? 3 : 1;
                sum += direction * (hands.at(i + j) == 0 ? -weight : weight);
            }
            if (sum == 0) {
                const auto first = group.first();
                const int hand = hands.at(first.index + j);
                if (hand < 0) continue;
                sum = first.orientation * (hand == 0 ? -1 : 1);
            }
            for (auto [i, direction] : group) votes[i + j] += sum < 0 ? -direction : direction;
        }
    }
    bool changed = false;
    for (int i = 0; i < votes.size(); ++i) {
        if (!votes.at(i) || strokes.at(i).fixed >= 0 || strokes.at(i).followsSweepEntry) continue;
        auto& s = strokes[i];
        const int preferred = votes.at(i) > 0 ? 1 : 0;
        changed |= preferred != hands.at(i);
        const double weight = s.freeTap ? qMin(4.0, 1.25 * std::abs(votes.at(i)))
                                        : qMin(2.0, 0.65 * std::abs(votes.at(i)));
        if (s.preferred < 0) s.preference = 0;
        s.preference = weight + (s.preferred == preferred ? s.preference : -s.preference);
        s.preferred = s.preference >= 0 ? preferred : 1 - preferred;
        s.preference = std::abs(s.preference);
    }
    return changed;
}

QString writeToken(const SimaiSourceToken& token, const Source& source, const QVector<const TimelineNoteMarker*>& notes,
    const QVector<Assignment>& assignments, BasicRow& row)
{
    const int first = token.firstParseOrder;
    const auto& primary = *notes.at(first);
    row.head = handOf(assignments.at(first).head);
    if (!isSlide(primary)) {
        QStringList keys;
        if (token.markerCount > 1 && source.parts.baseToken.size() != token.markerCount) return {};
        for (int i = 0; i < token.markerCount; ++i) {
            const auto& m = *notes.at(first + i);
            const int h = assignments.at(first + i).head;
            if (h < 0) return {};
            const QString key = token.markerCount == 1 ? source.parts.baseToken : QString::number(m.lane);
            if (token.markerCount > 1 && source.parts.baseToken.mid(i, 1) != key) return {};
            row.lanes.append(m.lane);
            row.noteHands.append(handOf(h));
            keys.append(key + (h == 0 ? QStringLiteral("~l") : QStringLiteral("~r")));
        }
        return keys.join(QLatin1Char('/'));
    }

    chart_transform::HandOrderTokenEdit edit;
    edit.hasHead = primary.hasHeadStar;
    edit.head = row.head;
    if (edit.hasHead && edit.head == Hand::Unspecified) return {};
    for (int i = 0; i < token.markerCount; ++i) {
        const auto& m = *notes.at(first + i);
        const auto& a = assignments.at(first + i);
        const bool wifi = m.type == "wifi";
        if (a.track < 0 || (wifi && a.secondWing < 0) || m.slideBranchIndex != i) return {};
        const bool split = wifi && a.track != a.secondWing;
        QVector<HandOrderTrackStop> stops{{0.0, handOf(a.track)}};
        int tracing = a.track;
        for (double progress : a.exchanges) {
            tracing = 1 - tracing;
            stops.append({progress, handOf(tracing)});
            ++row.handoffCount;
        }
        edit.wifiBranches.append(wifi);
        edit.wifiModes.append(split ? HandOrderWifiMode::Split : wifi ? HandOrderWifiMode::Single : HandOrderWifiMode::Legacy);
        if (split) {
            edit.tracks.append(QVector<HandOrderTrackStop>{});
            edit.wifiSectors.append(QVector<QVector<HandOrderTrackStop>>{stops, {{0.0, handOf(a.secondWing)}}});
        } else {
            edit.tracks.append(stops);
            edit.wifiSectors.append(QVector<QVector<HandOrderTrackStop>>{});
        }
        row.trackIntervals.append(stops);
        if (i == 0) row.track = handOf(a.track);
    }
    row.wifiModes = edit.wifiModes;
    row.wifiSectors = edit.wifiSectors;
    const auto suffix = chart_transform::handOrderSuffix(edit);
    return suffix.isEmpty() ? QString() : source.parts.baseToken + suffix;
}

void serialize(BasicResult& output, const SimaiParseResult& parsed, const QVector<Source>& sources,
    const QVector<const TimelineNoteMarker*>& notes, const QVector<Stroke>& strokes, const QVector<int>& hands)
{
    QVector<Assignment> assignments(notes.size());
    for (int i = 0; i < strokes.size(); ++i) {
        const auto& s = strokes.at(i);
        auto& a = assignments[s.note->parseOrder];
        if (!s.trace) a.head = hands.at(i);
        else if (s.sector == 1) a.secondWing = hands.at(i);
        else {
            a.track = hands.at(i);
            if (s.crosses()) a.exchanges = s.exchanges;
        }
    }
    for (int i = 0; i < sources.size(); ++i) {
        task::CancellationScope::checkpoint();
        const auto& source = sources.at(i);
        if (!source.selected) { ++output.contextObjects; continue; }
        const auto& token = parsed.sourceTokens.at(i);
        if (!token.markerCount) continue;
        BasicRow row;
        row.start = source.start;
        row.end = source.end;
        row.line = token.line;
        row.col = token.col;
        row.originalAnnotation = source.parts.suffix;
        row.dependencyUnit = i;
        if (source.locked) {
            row.status = QStringLiteral("preserved");
            row.reason = QStringLiteral("existing_annotation");
            row.head = notes.at(token.firstParseOrder)->handOrderHead;
        } else {
            const auto result = writeToken(token, source, notes, assignments, row);
            row.hasCandidate = !result.isEmpty();
            if (result.isEmpty()) {
                row.status = QStringLiteral("not_found");
                row.reason = QStringLiteral("candidate_search_failed");
            } else {
                row.status = QStringLiteral("review");
                row.reason = QStringLiteral("joint_action_candidate");
                if (result != source.parts.baseToken + source.parts.suffix)
                    output.patches.append({source.start, source.end, result});
            }
        }
        output.rows.append(row);
    }
    output.includedObjects = int(output.rows.size());
}

// A Touch group can score by majority. Check the actual annotated hand at
// its hit in addition to the grade, so a carried sensor cannot prove a hold.
bool observedTouch(const HandPlaySimulation& simulation, const TimelineNoteMarker& hold,
    const TimelineNoteMarker& note, double hit)
{
    const int hand = indexOf(hold.handOrderHead);
    if (hand < 0 || !nearbyTouch(hold, note)) return false;
    const bool release = touchAtRelease(hold, note);
    constexpr double tick = 1.0 / FullReplayProfile::ticksPerSecond;
    // A fan can be judged on its first few pads before the departing
    // palm reaches the last one. Require a real contact before the
    // original Critical deadline, even if the group already scored.
    const double first = release ? note.second : hit - tick;
    const int ticks = release ? qRound(FullReplayProfile::touchCriticalSeconds / tick) : 9;
    for (int k = 0; k <= ticks; ++k) {
        const double now = first + k * tick;
        if (std::abs(now - note.second) > FullReplayProfile::touchCriticalSeconds + timingTolerance) continue;
        const auto frame = simulation.sample(now, false);
        const auto& palm = frame.contacts.hands[hand];
        if (!palm.touching || !palm.screen || !playArmCanPress(frame.arms, frame.contacts.hands, hand)) continue;
        const double radius = qMin(frame.arms.arms[hand].palmRadius, FullReplayProfile::maximumPalmRadius);
        const auto covers = [&](const QString& pad) {
            return QLineF(palm.contact, touchPadPoint(pad)).length()
                <= radius + muri::padRadius(pad) / playFieldRadius + timingTolerance;
        };
        if (covers(note.touchPad) && (release || covers(hold.touchPad))) return true;
    }
    return false;
}

struct Outcome {
    PlayGrade grade = PlayGrade::None;
    int baseLoss = 0, breakLoss = 0;
};

// Check the actual serialized markers, including holds on either side of a
// selection. Do not turn a player-model timing error into a destructive edit.
QVector<Outcome> audit(BasicResult& output, const QString& text, const SimaiParseResult& original,
    const simai::SimaiTimingMetadata& metadata, bool requireSharedProof = false, QSet<int>* rejected = nullptr)
{
    QString candidate;
    int cursor = 0;
    QSet<int> edited;
    for (const auto& patch : std::as_const(output.patches)) {
        task::CancellationScope::checkpoint();
        candidate += QStringView(text).mid(cursor, patch.start - cursor);
        candidate += patch.text;
        cursor = patch.end;
        edited.insert(patch.start);
    }
    candidate += QStringView(text).mid(cursor);
    const auto checked = SimaiParser::validateSyntax(candidate, metadata);
    const auto& markers = checked.noteMarkers;
    if (!checked.ok || !checked.annotationErrors.isEmpty() || markers.size() != original.noteMarkers.size()
        || !std::equal(markers.cbegin(), markers.cend(), original.noteMarkers.cbegin(), equivalentNativeMarker)) {
        output.error = QStringLiteral("invalid_output");
        output.patches.clear();
        return {};
    }
    QVector<int> rowForOrder(markers.size(), -1);
    QVector<TimelineNoteMarker> changed, holds;
    for (int i = 0; i < output.rows.size(); ++i) {
        const auto& source = original.sourceTokens.at(output.rows.at(i).dependencyUnit);
        for (int j = 0; j < source.markerCount; ++j) rowForOrder[source.firstParseOrder + j] = i;
    }
    for (const auto& m : markers) {
        const int row = rowForOrder.value(m.parseOrder, -1);
        if (row < 0 || !edited.contains(output.rows.at(row).start)) continue;
        changed.append(m);
        if (isLockingHold(m)) holds.append(m);
    }
    const auto validLocks = [&](const VerifiedHoldContacts* evidence) {
        const bool valid = respectsHoldLocks(markers, changed, evidence, rejected);
        if (!valid && !rejected) return false;
        return respectsHoldLocks(holds, markers, evidence, rejected) && valid;
    };
    if (!requireSharedProof && !validLocks(nullptr)) {
        output.error = QStringLiteral("hold_conflict");
        output.patches.clear();
        return {};
    }

    task::CancellationScope::check();
    // Validate reach with the practiced-player profile. Lower skill tiers
    // intentionally add timing variation even to isolated stationary taps.
    MuriRenderOptions options;
    options.playProfile.ratingTier = int(playRatingValues.size()) - 1;
    const HandPlaySimulation simulation(markers, options, true);
    output.conflictReviewLimited = !simulation.replayVerified();
    if (!simulation.replayVerified()) return {};
    QVector<Outcome> outcomes(2 * markers.size());
    QVector<double> hitTimes(requireSharedProof ? markers.size() : 0);
    QVector<int> judged(output.rows.size(), 0);
    QVector<bool> successful(output.rows.size(), true);
    for (const auto& hit : simulation.judgements()) {
        if (hit.source < 0 || hit.source >= markers.size()) continue;
        outcomes[2 * hit.source + int(hit.slideBody)] = {hit.grade, hit.baseLoss, hit.breakBonusLoss};
        if (requireSharedProof && !hit.slideBody) hitTimes[hit.source] = hit.timingDelta;
        const int row = rowForOrder.value(hit.source, -1);
        if (row < 0) continue;
        ++judged[row];
        auto& report = output.rows[row];
        report.judgementSecond = hit.second;
        if (hit.grade != PlayGrade::Critical) {
            successful[row] = false;
            report.judgementQuality = playGradeName(hit.grade);
        }
    }
    if (requireSharedProof) {
        VerifiedHoldContacts evidence;
        const auto critical = [&](const TimelineNoteMarker& m, bool trace) {
            return outcomes.at(2 * m.parseOrder + int(trace)).grade == PlayGrade::Critical;
        };
        for (const auto& hold : markers) {
            if (!isLockingHold(hold) || !critical(hold, false)) continue;
            for (const auto& other : markers) {
                task::CancellationScope::checkpoint();
                if (holdLocksHead(hold, other, other.handOrderHead) && critical(other, false)
                    && observedTouch(simulation, hold, other, other.second + hitTimes.at(other.parseOrder)))
                    evidence.touchPairs.insert({hold.parseOrder, other.parseOrder});
                if (sameKeyHoldLaunch(hold, other) && critical(other, true))
                    evidence.launches.insert({hold.parseOrder, other.parseOrder});
            }
        }
        if (!validLocks(&evidence)) {
            if (!rejected) return {};
            output.error = QStringLiteral("hold_conflict");
        }
    }
    for (int i = 0; i < output.rows.size(); ++i) {
        auto& row = output.rows[i];
        if (judged.at(i) == 0) continue;
        ++output.auditedObjects;
        row.fullReplayVerified = successful.at(i);
        if (row.judgementQuality.isEmpty()) row.judgementQuality = playGradeName(PlayGrade::Critical);
        if (!row.fullReplayVerified && edited.contains(row.start)) ++output.confirmedConflictNotes;
    }
    output.conflictWindows = 1;
    return outcomes;
}

bool preserves(const Outcome& before, const Outcome& after)
{
    return (before.grade == PlayGrade::None) == (after.grade == PlayGrade::None)
        && after.grade <= before.grade && after.baseLoss <= before.baseLoss && after.breakLoss <= before.breakLoss;
}

void takeVerified(BasicResult& output, BasicResult& proposed)
{
    output.rows = std::move(proposed.rows);
    output.patches = std::move(proposed.patches);
    output.auditedObjects = proposed.auditedObjects;
    output.confirmedConflictNotes = proposed.confirmedConflictNotes;
}

constexpr double recoveryRadius = 0.22;

// A repeated shape can have a different approach or exit. If its vote
// costs a judgement, retry the original motion for the entire changed
// run, including the hand that prepared the next strike.
void reviewRepeatedRoute(BasicResult& output, QVector<Outcome>& outcomes, const QString& text,
    const SimaiParseResult& parsed, const simai::SimaiTimingMetadata& metadata,
    const QVector<Source>& sources, const QVector<const TimelineNoteMarker*>& notes,
    const QVector<Stroke>& strokes, QVector<int>& hands, const QVector<int>& firstPass)
{
    if (outcomes.isEmpty() || !output.confirmedConflictNotes || hands == firstPass
        || firstPass.contains(-1) || hands.contains(-1)) return;
    QVector<double> losses;
    for (const auto& s : strokes) {
        if (outcomes.at(2 * s.note->parseOrder + int(s.trace)).grade >= PlayGrade::Perfect)
            losses.append(s.start);
    }
    auto candidate = hands;
    int loss = 0;
    for (int i = 0; i < strokes.size();) {
        task::CancellationScope::checkpoint();
        if (hands.at(i) == firstPass.at(i)) { ++i; continue; }
        int end = i + 1;
        double until = strokes.at(i).end;
        while (end < strokes.size() && strokes.at(end).start <= until + recoveryRadius
            && hands.at(end) != firstPass.at(end)) {
            until = qMax(until, strokes.at(end).end);
            ++end;
        }
        while (loss < losses.size() && losses.at(loss) < strokes.at(i).start - recoveryRadius) ++loss;
        if (loss < losses.size() && losses.at(loss) <= until + recoveryRadius)
            std::copy(firstPass.cbegin() + i, firstPass.cbegin() + end, candidate.begin() + i);
        i = end;
    }
    if (candidate == hands) return;
    BasicResult proposed;
    serialize(proposed, parsed, sources, notes, strokes, candidate);
    if (proposed.patches.size() != output.patches.size()) return;
    const auto replay = audit(proposed, text, parsed, metadata);
    if (replay.size() != outcomes.size() || proposed.confirmedConflictNotes >= output.confirmedConflictNotes
        || !std::equal(outcomes.cbegin(), outcomes.cend(), replay.cbegin(), preserves)) return;
    takeVerified(output, proposed);
    outcomes = replay;
    hands = std::move(candidate);
}

// A marked, self-contained run carries more information than votes on
// overlapping five-note windows. Only reuse it inside this chart, with
// both hands free on entry and exit. Conflicting examples remain local.
void reviewMarkedRepeats(BasicResult& output, QVector<Outcome>& outcomes, const QString& text,
    const SimaiParseResult& parsed, const simai::SimaiTimingMetadata& metadata,
    const QVector<Source>& sources, const QVector<const TimelineNoteMarker*>& notes,
    const QVector<Stroke>& strokes, QVector<int>& hands, int sweepThreshold)
{
    if (outcomes.isEmpty() || std::none_of(strokes.cbegin(), strokes.cend(), [](const auto& s) {
            return s.freeTap && s.fixed >= 0;
        })) return;
    struct Run { int first, length; bool mirror, marked; };
    QHash<QString, QVector<Run>> groups;
    const double sweepGap = chart::handOrderSweepGapSeconds(sweepThreshold);
    for (int first = 0; first < strokes.size();) {
        task::CancellationScope::checkpoint();
        int end = first;
        double until = strokes.at(first).end;
        bool marked = false, complete = true;
        do {
            task::CancellationScope::checkpoint();
            const auto& s = strokes.at(end);
            until = qMax(until, s.end);
            marked |= s.fixed >= 0;
            complete &= s.freeTap && (s.fixed >= 0 || s.editable) && hands.at(end) >= 0;
            ++end;
        } while (end < strokes.size() && strokes.at(end).start - until < restedGap - timingTolerance);
        if (complete && end - first >= repeatLength) {
            const bool mirror = strokes.at(first).note->lane >= 5;
            const auto shape = tapShape(strokes, first, sweepGap, mirror, end - first);
            if (!shape.isEmpty()) groups[shape].append({first, end - first, mirror, marked});
        }
        first = end;
    }

    auto candidate = hands;
    QVector<Run> targets;
    const auto gap = [&](int i) { return strokes.at(i).start - strokes.at(i - 1).start; };
    for (const auto& group : std::as_const(groups)) {
        task::CancellationScope::checkpoint();
        if (group.size() < 2) continue;
        const auto source = std::find_if(group.cbegin(), group.cend(), [](const auto& r) { return r.marked; });
        if (source == group.cend()) continue;
        const auto handAt = [&](const Run& r, int k) {
            return hands.at(source->first + k) ^ int(r.mirror != source->mirror);
        };
        bool unanimous = true;
        for (const auto& r : group) {
            if (!r.marked) continue;
            for (int j = 0; j < r.length; ++j) {
                task::CancellationScope::checkpoint();
                const int index = r.first + j;
                if (hands.at(index) != handAt(r, j)
                    || outcomes.at(2 * strokes.at(index).note->parseOrder).grade != PlayGrade::Critical)
                    unanimous = false;
            }
        }
        if (!unanimous) continue;
        for (const auto& r : group) {
            if (r.marked) continue;
            bool similar = true;
            for (int j = 1; j < r.length; ++j) {
                task::CancellationScope::checkpoint();
                const double a = gap(source->first + j), b = gap(r.first + j);
                if (std::abs(a - b) > 0.08 * qMin(a, b) + timingTolerance) { similar = false; break; }
            }
            if (!similar) continue;
            for (int j = 0; j < r.length; ++j) candidate[r.first + j] = handAt(r, j);
            targets.append(r);
        }
    }
    // A run is indivisible. If a mirrored approach costs a judgement,
    // restore that run in full, then verify the remaining edits together.
    for (int attempt = 0; attempt < 2 && candidate != hands; ++attempt) {
        task::CancellationScope::check();
        BasicResult proposed;
        serialize(proposed, parsed, sources, notes, strokes, candidate);
        if (proposed.patches.size() != output.patches.size()) return;
        auto replay = audit(proposed, text, parsed, metadata);
        if (replay.size() != outcomes.size()) return;
        if (std::equal(outcomes.cbegin(), outcomes.cend(), replay.cbegin(), preserves)) {
            takeVerified(output, proposed);
            outcomes = std::move(replay);
            hands = std::move(candidate);
            return;
        }
        if (attempt) return;
        bool reverted = false;
        for (const auto& r : std::as_const(targets)) {
            for (int j = r.first; j < r.first + r.length; ++j) {
                const int slot = 2 * strokes.at(j).note->parseOrder;
                if (preserves(outcomes.at(slot), replay.at(slot))) continue;
                std::copy_n(hands.cbegin() + r.first, r.length, candidate.begin() + r.first);
                reverted = true;
                break;
            }
        }
        if (!reverted) return;
    }
}

enum class Recovery { CrossingsOnly, SharedContacts, FailedContacts };

// In a fan between two releasing palms the far edge can be reachable
// from either direction. Try the other approach once for the least
// accessible failed pad in each group, without moving an assigned note.
bool retryReleaseEdges(const QVector<Stroke>& strokes, const QVector<int>& hands,
    QVector<int>& trial, const QSet<int>& rejected)
{
    std::array<int, 2> holds{-1, -1};
    bool changed = false;
    for (int i = 0; i < strokes.size();) {
        task::CancellationScope::checkpoint();
        int end = i + 1;
        while (end < strokes.size() && std::abs(strokes.at(end).start - strokes.at(i).start) < timingTolerance) ++end;
        int candidate = -1;
        double farthest = 0.0;
        for (int j = i; j < end; ++j) {
            const auto& s = strokes.at(j);
            const int hand = trial.at(j);
            if (hand < 0 || !s.touch || s.hold || !s.editable || hands.at(j) >= 0
                || !rejected.contains(s.note->parseOrder) || holds[0] < 0 || holds[1] < 0) continue;
            const auto& from = strokes.at(holds[hand]);
            const auto& other = strokes.at(holds[1 - hand]);
            if (!touchAtRelease(*from.note, *s.note) || !touchAtRelease(*other.note, *s.note)
                || !canShareHold(other, s)) continue;
            const double distance = QLineF(from.exit, s.entry).length();
            if (distance > farthest) {
                farthest = distance;
                candidate = j;
            }
        }
        if (candidate >= 0) {
            trial[candidate] = 1 - trial.at(candidate);
            changed = true;
        }
        for (int j = i; j < end; ++j) {
            if (trial.at(j) >= 0 && strokes.at(j).touch && strokes.at(j).hold) holds[trial.at(j)] = j;
        }
        i = end;
    }
    return changed;
}

QSet<int> brokenAssignments(const QVector<Stroke>& strokes, const QVector<int>& hands,
    const QVector<int>& trial, bool sharing)
{
    QSet<int> rejected;
    std::array<int, 2> restoredHold{-1, -1};
    for (int i = 0; i < strokes.size(); ++i) {
        task::CancellationScope::checkpoint();
        const auto& stroke = strokes.at(i);
        if (hands.at(i) < 0) {
            if (sharing && stroke.editable && stroke.hold && trial.at(i) >= 0)
                restoredHold[trial.at(i)] = i;
            continue;
        }
        if (trial.at(i) < 0) {
            rejected.insert(stroke.note->parseOrder);
            continue;
        }
        for (const auto& link : stroke.links) {
            if (link.weight < 6.0 || hands.at(link.previous) < 0) continue;
            const bool wasSatisfied = (hands.at(i) != hands.at(link.previous)) == link.alternate;
            const bool stillSatisfied = (trial.at(i) != trial.at(link.previous)) == link.alternate;
            if (!wasSatisfied || stillSatisfied) continue;
            // A restored Hold can leave only one hand for two outer
            // keys. Their individual judgements still have to pass.
            const int occupied = restoredHold[1 - trial.at(i)];
            const auto& previous = strokes.at(link.previous);
            if (link.alternate && occupied >= 0 && !previous.touch && !previous.trace
                && !stroke.touch && !stroke.trace && strokes.at(occupied).start <= previous.start
                && strokes.at(occupied).end >= stroke.start) continue;
            rejected.insert(stroke.note->parseOrder);
            rejected.insert(previous.note->parseOrder);
        }
    }
    return rejected;
}

bool restoreRejected(const QVector<Stroke>& strokes, const QVector<int>& hands,
    QVector<int>& trial, const QSet<int>& rejected)
{
    QVector<double> blocked;
    for (const auto& s : strokes)
        if (rejected.contains(s.note->parseOrder)) blocked.append(s.start);
    bool reverted = false;
    int next = 0;
    for (int i = 0; i < strokes.size(); ++i) {
        const auto& s = strokes.at(i);
        if (trial.at(i) == hands.at(i)) continue;
        while (next < blocked.size() && blocked.at(next) < s.start - recoveryRadius) ++next;
        // Overlapping held pads can belong to separate palms. A
        // verified hold is not part of a later failed group merely
        // because it is still down when the group arrives.
        const double until = s.touch && s.hold ? s.start : s.end;
        if (next < blocked.size() && blocked.at(next) <= until + recoveryRadius) {
            trial[i] = hands.at(i);
            reverted = true;
        }
    }
    return reverted && trial != hands;
}

// Return whether a follow-up replay needs physical evidence for shared Holds.
bool tryRecovery(BasicResult& output, QVector<Outcome>& original, const QString& text,
    const SimaiParseResult& parsed, const simai::SimaiTimingMetadata& metadata,
    const QVector<Source>& sources, const QVector<const TimelineNoteMarker*>& notes,
    QVector<Stroke>& accepted, QVector<int>& hands, int width, qint64 budget, Recovery mode)
{
    const bool sharing = mode == Recovery::SharedContacts;
    if (original.isEmpty() || (!sharing && !output.confirmedConflictNotes)) return false;
    auto strokes = accepted;
    const auto outcomeIndex = [](const Stroke& s) { return 2 * s.note->parseOrder + int(s.trace); };

    // A geometric crossing can still be too fast for two contacts at
    // the exchange point. Retry just the failed pair without the handoff,
    // preserving both starting hands. Only solver-created splits qualify.
    bool changedCrossing = false;
    if (!sharing) {
        for (int i = 1; i < strokes.size(); ++i) {
            task::CancellationScope::checkpoint();
            const auto& a = strokes.at(i - 1);
            const auto& b = strokes.at(i);
            if (!a.crosses() || !b.crosses() || !a.editable || !b.editable
                || hands.at(i - 1) < 0 || hands.at(i) < 0
                || std::abs(a.start - b.start) > timingTolerance) continue;
            if (original.at(outcomeIndex(a)).grade < PlayGrade::Great
                && original.at(outcomeIndex(b)).grade < PlayGrade::Great) continue;
            strokes[i - 1].exchanges.clear();
            strokes[i].exchanges.clear();
            changedCrossing = true;
        }
    }
    QVector<double> failures;
    QVector<QPair<double, double>> missingHolds;
    if (!changedCrossing) {
        if (mode == Recovery::CrossingsOnly || budget - output.workUsed < 2LL * width * strokes.size())
            return false;
        for (int i = 0; i < strokes.size(); ++i) {
            const auto& s = strokes.at(i);
            const bool failed = sharing ? hands.at(i) < 0 : original.at(outcomeIndex(s)).grade >= PlayGrade::Great;
            if (!s.editable || !failed) continue;
            if (sharing && s.hold && s.touch) missingHolds.append({s.start, s.end});
            failures.append(s.start);
        }
        if (failures.isEmpty()) return false;
    }
    int first = 0;
    int hold = 0;
    bool verifySharing = sharing;
    const double radius = sharing ? timingTolerance : recoveryRadius;
    for (int i = 0; !changedCrossing && i < strokes.size(); ++i) {
        auto& s = strokes[i];
        while (first < failures.size() && failures.at(first) < s.start - radius) ++first;
        while (hold < missingHolds.size() && missingHolds.at(hold).second < s.start - timingTolerance) ++hold;
        const bool restoringHold = hold < missingHolds.size() && missingHolds.at(hold).first <= s.start + timingTolerance;
        const double until = sharing && s.hold ? s.end : s.start;
        if ((!restoringHold && (first == failures.size() || failures.at(first) > until + radius)) || !s.editable
            || s.crosses() || s.sector >= 0) {
            s.pinned = hands.at(i);
        } else if (sharing) {
            // A missing held pad needs one wrist for its entire span.
            // Reconsider the other contacts only inside that span.
            s.allowSharing = true;
            if (!restoringHold && (!s.touch || !s.hold)) s.pinned = hands.at(i);
        } else {
            // A marked Touch can still have missed because the other
            // hand held a neighboring pad. Permit a shared retry only
            // with simultaneous physical coverage verified on replay.
            if (s.touch) {
                s.allowSharing = true;
                verifySharing = true;
            }
            if (s.sweep || s.hold) s.pinned = hands.at(i);
            else if (original.at(outcomeIndex(s)).grade >= PlayGrade::Great) {
                s.preferred = 1 - hands.at(i);
                s.preference = 6.0;
            }
        }
    }
    auto trial = changedCrossing ? hands : solveRoute(strokes, width, output, budget);
    if (trial.size() != hands.size() || (!changedCrossing && trial == hands)) return false;

    // A missed sensor in one chord must not veto independent recoveries.
    // Discard just the implicated changes, then replay the entire remaining
    // proposal. Bound the number of replays independently of chart size.
    for (int attempt = 0; attempt < 3; ++attempt) {
        task::CancellationScope::check();
        auto rejected = brokenAssignments(strokes, hands, trial, sharing);

        BasicResult proposed;
        serialize(proposed, parsed, sources, notes, strokes, trial);
        const auto replay = audit(proposed, text, parsed, metadata, verifySharing, &rejected);
        if (replay.size() != original.size()) return false;
        bool improved = false;
        for (int i = 0; i < original.size(); ++i) {
            const auto& before = original.at(i);
            const auto& after = replay.at(i);
            if (sharing && before.grade == PlayGrade::None && after.grade == PlayGrade::Critical) continue;
            if (!preserves(before, after)) rejected.insert(i / 2);
            improved |= before.grade >= PlayGrade::Great && after.grade < before.grade;
        }
        if (sharing) {
            for (int i = 0; i < strokes.size(); ++i) {
                if (hands.at(i) >= 0 || trial.at(i) < 0 || !strokes.at(i).editable) continue;
                if (replay.at(outcomeIndex(strokes.at(i))).grade != PlayGrade::Critical)
                    rejected.insert(strokes.at(i).note->parseOrder);
                else improved = true;
            }
        }
        if (sharing && attempt == 0 && !rejected.isEmpty() && retryReleaseEdges(strokes, hands, trial, rejected))
            continue;
        if (!improved) return false;
        if (rejected.isEmpty()) {
            if (!proposed.error.isEmpty() || proposed.patches.size() < output.patches.size() + int(sharing))
                return false;
            takeVerified(output, proposed);
            original = replay;
            accepted = std::move(strokes);
            hands = std::move(trial);
            return verifySharing;
        }
        if (changedCrossing || !restoreRejected(strokes, hands, trial, rejected)) return false;
    }
    return false;
}

}

ChartDifficulty chartDifficulty(const SimaiDocument& document, int slot)
{
    ChartDifficulty result;
    const auto* chart = document.difficulty(slot);
    if (!chart) return result;
    result.slot = slot;
    const auto display = [](const QString& value) {
        const QString raw = value.trimmed();
        if (raw.endsWith('+') && !raw.contains('.')) {
            const QString base = metadata::displayLevelForConstant(raw.chopped(1));
            return base.isEmpty() ? QString() : base + '+';
        }
        return metadata::displayLevelForConstant(raw);
    };
    QString level = display(chart->level);
    if (level.isEmpty())
        level = display(metadata::fieldValue(document, QStringLiteral("level_constant_%1").arg(slot)));
    const bool plus = level.endsWith('+');
    const int number = (plus ? level.chopped(1) : level).toInt();
    if (number > 0 && number <= 15) {
        result.level = number;
        result.plus = plus;
    }
    return result;
}

QString handOrderPatternFingerprint(const PatternSuggestion& suggestion)
{
    auto markers = suggestion.variants.first().markers;
    std::sort(markers.begin(), markers.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second < b.second;
        if (a.lane != b.lane) return a.lane < b.lane;
        if (a.endLane != b.endLane) return a.endLane < b.endLane;
        return a.slideTrackKey < b.slideTrackKey;
    });
    QJsonArray native{suggestion.registryId};
    for (const auto& marker : markers) native.append(QJsonArray{marker.type, marker.lane, marker.endLane,
        marker.touchPad, marker.slideTrackKey, qRound64(marker.second * 1e7),
        qRound64(marker.endSecond * 1e7), qRound64(marker.slideTraceSecond * 1e7)});
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(native).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256).toHex());
}

BasicResult optimizeHandOrder(const QString& text, const SimaiParseResult& parsed, int begin, int end,
    const BasicParameters& parameters, const simai::SimaiTimingMetadata& metadata,
    const MuriRenderOptions&, const QSet<QString>& ignoredPatterns, const HandOrderProgressCallback& progress)
{
    BasicResult output;
    output.combinedOptimization = true;
    const auto report = [&](Work update) { if (progress) progress(update); };
    task::CancellationScope::check();
    begin = qBound(0, begin, int(text.size()));
    end = qBound(begin, end, int(text.size()));
    if (begin == end) { begin = 0; end = int(text.size()); }
    if (!parsed.ok || !parsed.annotationErrors.isEmpty()) {
        output.error = parsed.ok ? QStringLiteral("invalid_annotation") : QStringLiteral("invalid_native");
        return output;
    }
    if (parsed.noteMarkers.isEmpty()) return output;

    report({Work::Normalizing, 0, 2});
    QVector<int> lines{0};
    for (int i = 0; i < text.size(); ++i) if (text.at(i) == QLatin1Char('\n')) lines.append(i + 1);
    QVector<Source> sources;
    QVector<int> owners(parsed.noteMarkers.size(), -1);
    QVector<const TimelineNoteMarker*> notes(parsed.noteMarkers.size(), nullptr);
    for (const auto& token : parsed.sourceTokens) {
        task::CancellationScope::checkpoint();
        const int start = lines.value(token.line - 1, -1) + token.col - 1;
        const int finish = start + token.length;
        const auto parts = splitToken(text.mid(start, token.length));
        const bool selected = start >= begin && finish <= end;
        const bool locked = !parts.suffix.isEmpty() && (!selected || !parameters.overwriteExisting);
        if (start < 0 || finish > text.size() || token.firstParseOrder < 0
            || token.firstParseOrder + token.markerCount > owners.size()) {
            output.error = QStringLiteral("invalid_native");
            return output;
        }
        for (int i = 0; i < token.markerCount; ++i) owners[token.firstParseOrder + i] = int(sources.size());
        sources.append({start, finish, parts, selected, locked});
    }
    for (const auto& m : parsed.noteMarkers) {
        if (owners.value(m.parseOrder, -1) < 0 || notes.at(m.parseOrder) || !std::isfinite(m.second)
            || !std::isfinite(m.endSecond) || !std::isfinite(m.slideTraceSecond)) {
            output.error = QStringLiteral("invalid_native");
            return output;
        }
        notes[m.parseOrder] = &m;
    }

    if (std::none_of(sources.cbegin(), sources.cend(), [](const Source& source) {
            return source.selected && !source.locked;
        })) {
        report({Work::Finished, 1, 1});
        return output;
    }

    QVector<Stroke> strokes;
    // Release the temporary parsed layout and structural input before
    // allocating the route history or the simulation's 120 Hz snapshots.
    {
        auto patternInput = normalizedPatternInput(text, parsed, metadata, &output.combinedNormalizationUsed);
        QString layoutSource = text;
        if (parameters.overwriteExisting) {
            clearSelectedPatternAssignments(patternInput, text, begin, end);
            for (auto it = sources.crbegin(); it != sources.crend(); ++it) {
                if (it->selected && !it->parts.suffix.isEmpty())
                    layoutSource.replace(it->start, it->end - it->start, it->parts.baseToken);
            }
        }
        report({Work::Normalizing, 2, 2});
        report({Work::Patterns, 0, 1});
        PatternOptimizationParameters structural;
        structural.recognition = PatternRecognitionMode::Prioritized;
        auto detected = optimizeHandOrderPatterns(text, patternInput, begin, end, parameters, structural, metadata);
        output.patternSuggestions = std::move(detected.patternSuggestions);
        if (!ignoredPatterns.isEmpty()) output.patternSuggestions.removeIf([&](const auto& group) {
            return ignoredPatterns.contains(handOrderPatternFingerprint(group));
        });
        output.patternSegments = int(output.patternSuggestions.size());
        for (const auto& group : std::as_const(output.patternSuggestions))
            output.patternCandidates += int(group.variants.size());
        output.patternOutcome = output.patternSegments ? "recognized" : "no_patterns";

        // Structural rules vote only once. They never edit a finished path.
        task::CancellationScope::check();
        const auto layout = chart_transform::basicHandOrderLayoutInSelection(layoutSource, 0, int(layoutSource.size()),
            metadata, parameters.returnSpeed, parameters.sweepThreshold, true, &output.patternSuggestions);
        task::CancellationScope::check();
        const auto suggested = SimaiParser::validateSyntax(layout.edit.replacement, metadata);
        QVector<const TimelineNoteMarker*> hints(notes.size(), nullptr);
        if (suggested.ok && suggested.noteMarkers.size() == notes.size()) {
            for (const auto& marker : suggested.noteMarkers)
                if (marker.parseOrder >= 0 && marker.parseOrder < hints.size()) hints[marker.parseOrder] = &marker;
        }
        report({Work::Patterns, 1, 1});
        strokes = makeStrokes(parsed.noteMarkers, layout, hints, owners, sources);
        connectStrokes(strokes, layout, int(notes.size()), parameters);
    }
    output.windowCount = strokes.isEmpty() ? 0 : 1;
    output.maxWindowTasks = int(strokes.size());
    const int width = qBound(2, parameters.beamWidth, 24);
    auto path = solveRoute(strokes, width, output, parameters.maxWorkUnits, progress, 1);
    if (path.size() != strokes.size()) return output;
    const auto firstPass = path;
    if (parameters.maxWorkUnits - output.workUsed >= 2LL * width * strokes.size()
        && linkRepeatedShapes(strokes, path, parameters.sweepThreshold)) {
        path = solveRoute(strokes, width, output, parameters.maxWorkUnits, progress, 2);
        if (path.size() != firstPass.size() || path.count(-1) > firstPass.count(-1)) path = firstPass;
    }
    const int total = 2 * int(strokes.size());
    report({Work::Decisions, total, total, 1, 1, 0, -1, Work::ContextSearch});
    serialize(output, parsed, sources, notes, strokes, path);
    report({Work::Replay, 0, 2, 0, 0, 0, -1, Work::VerifyAssignments});
    auto outcomes = audit(output, text, parsed, metadata);
    reviewRepeatedRoute(output, outcomes, text, parsed, metadata, sources, notes, strokes, path, firstPass);
    reviewMarkedRepeats(output, outcomes, text, parsed, metadata, sources, notes, strokes, path, parameters.sweepThreshold);
    report({Work::Replay, 1, 2, 0, 0, 0, -1, Work::VerifyAssignments});
    const auto recover = [&](Recovery mode) {
        return tryRecovery(output, outcomes, text, parsed, metadata, sources, notes, strokes, path,
            width, parameters.maxWorkUnits, mode);
    };
    // A gap elsewhere must not mask a failed crossing. Check the original
    // hands first, before a shared contact can require extra Hold evidence.
    const bool hasGaps = path.contains(-1);
    if (hasGaps) recover(Recovery::CrossingsOnly);
    const bool verifySharedHolds = recover(hasGaps ? Recovery::SharedContacts : Recovery::FailedContacts);
    // Start from the verified result, including any recovered contacts.
    // Keep it unchanged if a proposed relay degrades even one judgement.
    // An unavailable third contact elsewhere must not suppress a valid relay.
    if (!outcomes.isEmpty() && phrases::planRelays(strokes, path)) {
        BasicResult proposed;
        serialize(proposed, parsed, sources, notes, strokes, path);
        if (proposed.patches.size() == output.patches.size()) {
            const auto replay = audit(proposed, text, parsed, metadata, verifySharedHolds);
            if (replay.size() == outcomes.size()
                && std::equal(outcomes.cbegin(), outcomes.cend(), replay.cbegin(), preserves))
                takeVerified(output, proposed);
        }
    }
    task::CancellationScope::check();
    report({Work::Replay, 2, 2, 0, 0, 0, -1, Work::VerifyAssignments});
    if (!parameters.overwriteExisting) {
        for (auto& group : output.patternSuggestions)
            if (!group.variants.isEmpty() && std::any_of(group.variants.first().patches.cbegin(),
                group.variants.first().patches.cend(), [&](const auto& patch) {
                    return !splitToken(text.mid(patch.start, patch.end - patch.start)).suffix.isEmpty();
                })) group.preferred = -1;
    }
    task::CancellationScope::check();
    report({Work::Finished, 1, 1});
    return output;
}

} // namespace miacode::hand_order
