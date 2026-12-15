#include "core/analysis/hand_order/HandPlayContacts.h"

#include "common/TaskCancellation.h"
#include "core/analysis/MuriAnalyzerGeometry.h"
#include "core/analysis/MuriConfig.h"
#include "core/analysis/hand_order/BasicHandOrderWifi.h"
#include "core/analysis/hand_order/HandOrderFullReplay.h"
#include "core/analysis/hand_order/HandPlayRating.h"
#include "core/chart/model/HandOrderRestPosition.h"
#include "core/chart/model/HandOrderSweepThreshold.h"
#include "core/chart/SlideJudgementTiming.h"
#include "core/video/PreviewGameplayConfig.h"

#include <QHash>
#include <QLineF>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace miacode::hand_order {
namespace {
using Hand = HandOrderHand;
constexpr double epsilon = 1e-7;
constexpr double pressSeconds = 0.025;
constexpr double cueLead = 0.18;
constexpr double cueFade = 0.14;
constexpr double approachSeconds = 0.90;
constexpr double postureLookaheadSeconds = 0.32;
constexpr double maxMoveSpeed = 9.0;
constexpr double reachLookaheadSeconds = 0.08;
constexpr double sweepSpeedFactor = 1.48;
// Motion limits, not judgement windows. Keep an airborne reach distinct
// from a continuous screen sweep, even at the highest skill setting.
constexpr double transferSpeed = 20.0;
constexpr double traceSpeed = 24.0;
constexpr double sweepSpeed = 26.0;
constexpr double buttonTravelTolerance = 0.105;
constexpr double minimumSweepPress = 1.25 / FullReplayProfile::ticksPerSecond;
constexpr double sweepRadius = 0.87;
constexpr double idleDepth = 0.17;
constexpr int maxMergedContacts = 8;
constexpr qsizetype maximumFrameCues = 80;

int handIndex(Hand hand)
{
    if (hand == Hand::Left) return 0;
    if (hand == Hand::Right) return 1;
    return -1;
}

bool finitePoint(const QPointF& point)
{
    return std::isfinite(point.x()) && std::isfinite(point.y());
}

QPointF buttonPosition(int lane)
{
    const double angle = (lane - 0.5) * std::numbers::pi / 4.0;
    return {std::sin(angle), -std::cos(angle)};
}

double arrivalLead(double speed, double hs, bool trace)
{
    using namespace preview_gameplay;
    const double effective = qMax(0.0001, std::abs(normalizePreviewTimingFlowSpeed(speed) * hs));
    const double frames = kPreviewTimingBaseFrames + kPreviewTimingFlowFramesNumerator / effective;
    return previewTimingSecondsFromFramesAt120Fps(trace ? frames + 2.0 : frames * 2.0);
}

bool explicitHand(Hand hand) { return hand == Hand::Left || hand == Hand::Right; }

QPointF externalButtonPosition(int lane)
{
    return buttonPosition(lane) * playExternalButtonRadius;
}

ContactAction slidePath(const TimelineNoteMarker& marker)
{
    ContactAction path;
    path.start = marker.slideTraceSecond;
    path.end = marker.endSecond;
    for (int i = 0; i < marker.slideSegmentPoints.size(); ++i) {
        const auto& points = marker.slideSegmentPoints.at(i);
        if (i >= marker.slideSegmentShootSeconds.size() || i >= marker.slideSegmentDurations.size()
            || points.size() < 2) return {};
        const double start = marker.slideSegmentShootSeconds.at(i);
        const double duration = marker.slideSegmentDurations.at(i);
        if (!std::isfinite(start) || !std::isfinite(duration) || duration <= 0.0) return {};
        for (int j = 0; j < points.size(); ++j) {
            if (!finitePoint(points.at(j))) return {};
            const double second = start + duration * j / (points.size() - 1);
            if (!path.times.isEmpty() && second <= path.times.last() + epsilon) continue;
            path.times.append(second);
            path.points.append(points.at(j) / playFieldRadius);
        }
    }
    return path;
}

// Fast strokes are played between the A sensors, not between
// the two outer rims. Trim only the part that lies inside their pads.
// Keep the authored time interval and every intermediate direction.
void fitShortSlide(ContactAction& path, const TimelineNoteMarker& marker,
                   const slide_judge::LaunchBeatIndex& launches)
{
    const bool viaCenter = marker.slideTrackKey.contains('v');
    if (marker.slideSegmentPoints.size() != 1
        || marker.handOrderTrackStops.size() > 2 || path.points.size() < 2) return;
    const auto start = path.points.first();
    const auto end = path.points.last();
    const double distance = viaCenter ? 2.0 : QLineF(start, end).length();
    const double duration = path.end - path.start;
    const auto allowFollowThrough = [&]() {
        if (duration <= 0.0 || duration > 0.10 || marker.handOrderTrackStops.size() != 1) return;
        double length = 0.0;
        for (int i = 1; i < path.points.size(); ++i)
            length += QLineF(path.points.at(i - 1), path.points.at(i)).length();
        if (length <= traceSpeed * duration) return;
        const auto timing = slide_judge::timingForMarker(marker, &launches);
        if (!timing.valid) return;
        // A player can finish the motion inside the remaining Perfect
        // window. Keep the start, direction and every intermediate pad.
        const double finish = qMin(timing.perfectEndSecond - 2.0 / FullReplayProfile::ticksPerSecond,
            path.start + length / (0.91 * traceSpeed));
        if (finish <= path.end) return;
        for (auto& time : path.times)
            time = path.start + (time - path.start) * (finish - path.start) / duration;
        path.end = finish;
    };
    if (!marker.slideTrackKey.contains('-') && !viaCenter) {
        allowFollowThrough();
        return;
    }
    if (duration <= 0.0 || distance <= traceSpeed * duration) return;
    const bool transfer = marker.handOrderTrackStops.size() == 2;
    const double pivot = transfer ? marker.handOrderTrackStops.last().progress : 0.5;
    if (pivot < 0.05 || pivot > 0.95 || (viaCenter && transfer)) return;
    const double trim = distance - 0.92 * traceSpeed * duration;
    const auto from = (viaCenter ? -start : (end - start) / distance) * qMin(0.28, pivot * trim);
    const auto to = (viaCenter ? -end : (start - end) / distance) * qMin(0.28, (1.0 - pivot) * trim);
    const double pad = muri::kPadRadiusA / playFieldRadius;
    const double ring = muri::kPadDistanceA / playFieldRadius;
    if (QLineF(start + from, buttonPosition(marker.lane) * ring).length() >= pad
        || QLineF(end + to, buttonPosition(marker.endLane) * ring).length() >= pad) {
        allowFollowThrough();
        return;
    }
    for (int i = 0; i < path.points.size(); ++i) {
        const double progress = (path.times.at(i) - path.start) / duration;
        // Keep the actual crossing or the central turn at its original time.
        path.points[i] += progress < pivot ? from * (1.0 - progress / pivot)
            : to * ((progress - pivot) / (1.0 - pivot));
    }
    allowFollowThrough();
}

ContactAction wifiCenterPath(const TimelineNoteMarker& marker)
{
    ContactAction path;
    path.start = marker.slideTraceSecond;
    path.end = marker.endSecond;
    if (marker.wifiLanePoints.size() != 3 || marker.wifiLanePoints.at(1).size() < 2) return path;
    const auto& points = marker.wifiLanePoints.at(1);
    for (int i = 0; i < points.size(); ++i) {
        path.times.append(path.start + (path.end - path.start) * i / (points.size() - 1));
        if (!finitePoint(points.at(i))) return {};
        path.points.append(points.at(i) / playFieldRadius);
    }
    return path;
}

void appendTrace(QVector<PlayContact>& contacts, const ContactAction& path,
                 const QVector<HandOrderTrackStop>& stops, int source, int channel,
                 double appear, double reaction, const QVector<PlayTraceShortcut>& shortcuts = {},
                 double minimumRadius = 0.0)
{
    if (path.points.isEmpty() || !std::isfinite(path.start) || !std::isfinite(path.end) || path.end <= path.start)
        return;
    const auto appendSpan = [&](double from, double to, Hand hand, double observed) {
        if (to <= from + epsilon) return;
        auto clipped = path;
        clipped.start = from;
        clipped.end = to;
        PlayContact contact{PlayContactKind::Trace, hand, std::move(clipped), source, channel};
        contact.appear = appear;
        contact.ready = qMax(appear + reaction, observed);
        contact.nominal = from;
        contact.minimumRadius = minimumRadius;
        contacts.append(std::move(contact));
    };
    const auto append = [&](double from, double to, Hand hand) {
        double lastObservation = appear + reaction;
        for (const auto& skip : shortcuts) {
            if (skip.fromSecond >= to) break;
            if (skip.toSecond <= from) {
                lastObservation = qMax(lastObservation, skip.availableSecond);
                continue;
            }
            appendSpan(from, skip.fromSecond, hand, lastObservation);
            from = skip.toSecond;
            lastObservation = qMax(lastObservation, skip.availableSecond);
        }
        appendSpan(from, to, hand, lastObservation);
    };
    const double length = path.end - path.start;
    double from = path.start;
    Hand hand = Hand::Unspecified;
    for (const auto& stop : stops) {
        if (!std::isfinite(stop.progress)) continue;
        const double at = qBound(from, path.start + length * stop.progress, path.end);
        append(from, at, hand);
        from = at;
        hand = physicalHandOrderHand(stop.hand);
    }
    append(from, path.end, hand);
}

QPointF positionAtEnd(const PlayContact& contact)
{
    return contactPosition(contact.path, contact.path.end);
}

double smoothStep(double progress)
{
    const double t = qBound(0.0, progress, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

void separateRimContacts(QVector<PlayContact>& contacts, const QVector<TimelineNoteMarker>& markers)
{
    QSet<int> slides;
    for (const auto& marker : markers)
        if (marker.type == "slide") slides.insert(marker.parseOrder);
    if (slides.isEmpty()) return;
    std::array<QVector<muri::detail::MuriTimeInterval>, 2> intervals;
    for (int i = 0; i < contacts.size(); ++i) {
        const auto& contact = contacts.at(i);
        const int hand = handIndex(contact.assignment);
        if (!contact.button || contact.abandoned || hand < 0) continue;
        intervals[hand].append({contact.path.start - 0.14, contact.path.end + 0.11, i});
    }
    const std::array<muri::detail::MuriTimeIndex, 2> buttons{
        muri::detail::MuriTimeIndex(std::move(intervals[0])), muri::detail::MuriTimeIndex(std::move(intervals[1]))};
    for (auto& trace : contacts) {
        const int hand = handIndex(trace.assignment);
        if (hand < 0 || trace.kind != PlayContactKind::Trace || !slides.contains(trace.source)) continue;
        task::CancellationScope::checkpoint();
        auto& path = trace.path;
        const auto launch = contactPosition(path, path.start);
        auto nearby = buttons[1 - hand].intersecting(path.start, path.start + 0.055);
        nearby.removeIf([&](int id) {
            return QLineF(launch, contacts.at(id).path.points.first()).length() > 0.20;
        });
        if (nearby.isEmpty()) continue;
        // The authored arrow ends on the rim. When the other hand presses
        // the external key, trace inside its A sensor instead. These points
        // are also the actual replay input, not a visual displacement.
        constexpr double innerRadius = muri::kPadDistanceA / playFieldRadius - 0.065;
        for (int j = 0; j < path.times.size(); ++j) {
            const double at = path.times.at(j);
            if (at < path.start - 0.02 || at > qMin(path.end + 0.02, path.start + 0.16)) continue;
            const auto point = path.points.at(j);
            const double radius = std::hypot(point.x(), point.y());
            if (radius <= innerRadius) continue;
            double weight = 0.0;
            for (int id : nearby) {
                const auto& key = contacts.at(id);
                const double gap = qMax(key.path.start - at, at - key.path.end);
                if (gap > 0.11) continue;
                const double separation = QLineF(point, key.path.points.first()).length();
                const double blend = smoothStep((0.58 - separation) / 0.30) * smoothStep((0.11 - gap) / 0.06)
                    * smoothStep((path.start + 0.16 - at) / 0.08);
                weight = qMax(weight, blend);
            }
            if (weight > 0.0)
                path.points[j] = point * (qMin(radius, std::lerp(1.0, innerRadius, weight)) / radius);
        }
    }
}

void routeFreeHand(int hand, double second, const PlayHandMotion& motion, const QPointF& obstacle,
                   const QPointF& home, QPointF* target)
{
    // Only steer a lifted hand. Fade out the detour before the next contact
    // so an actual handoff is allowed to pass through the same sensor.
    const auto delta = *target - obstacle;
    const double distance = std::hypot(delta.x(), delta.y());
    if (distance >= 0.48) return;
    const auto goal = std::isfinite(motion.targetSecond) ? motion.nextTarget : home;
    const auto exit = goal - obstacle;
    const double span = std::hypot(exit.x(), exit.y());
    QPointF normal = home - obstacle;
    if (span > 0.18) {
        normal = QPointF(-exit.y(), exit.x());
        if (QPointF::dotProduct(normal, home - obstacle) < 0.0) normal = -normal;
    }
    const double length = std::hypot(normal.x(), normal.y());
    normal = length > epsilon ? normal / length : QPointF(hand == 0 ? -1.0 : 1.0, 0.0);
    const double approach = smoothStep((motion.targetSecond - second) / 0.052);
    const double offset = qBound(0.0, 0.275 - QPointF::dotProduct(delta, normal), 0.295);
    *target += normal * (offset * smoothStep((0.48 - distance) / 0.24) * approach);
}

bool continuesSweep(const PlayContact& from, const PlayContact& to)
{
    return from.sweep && to.sweep && to.sweepDirection != 0
        && (from.channel + to.sweepDirection + 7) % 8 + 1 == to.channel
        && to.nominal > from.nominal && to.ready <= from.path.end + epsilon;
}

int sweepStep(const PlayContact& from, const PlayContact& to)
{
    const double gap = to.nominal - from.nominal;
    if (from.kind != PlayContactKind::Strike || to.kind == PlayContactKind::Trace
        || !from.touchPad.isEmpty() || !to.touchPad.isEmpty() || gap <= epsilon
        || gap > chart::handOrderSweepGapSeconds(chart::handOrderDefaultSweepThreshold) + epsilon) return 0;
    const int difference = (to.channel - from.channel + 8) % 8;
    return difference == 1 ? 1 : difference == 7 ? -1 : 0;
}

double sweepEntryFraction(double radius)
{
    // Along a circular stroke the A sensor triggers on entering the pad,
    // well before the fingertip reaches its centre. Use the same geometry
    // as replay so the entry, rather than the centre, lands on the beat.
    const double pad = muri::kPadRadiusA / playFieldRadius + radius;
    const double ring = muri::kPadDistanceA / playFieldRadius;
    const double cosine = (sweepRadius * sweepRadius + ring * ring - pad * pad) / (2.0 * sweepRadius * ring);
    return std::acos(qBound(-1.0, cosine, 1.0)) / (std::numbers::pi / 4.0);
}

// Look ahead over the next chord or short run without changing chart labels.
// Fixed contacts are obstacles. Either-hand taps can alternate on a jack,
// while successive adjacent pads can be carried by one continuous stroke.
void resolveFlexibleHands(QVector<PlayContact>& contacts, const PlayAbility& ability,
                          double palmRadius, double restY)
{
    using Track = std::array<int, 2>;
    std::array<QVector<muri::detail::MuriTimeInterval>, 2> intervals;
    for (int i = 0; i < contacts.size(); ++i) {
        const auto& contact = contacts.at(i);
        const int hand = handIndex(contact.assignment);
        if (hand >= 0) intervals[hand].append({contact.path.start, contact.path.end, i});
    }
    const std::array<muri::detail::MuriTimeIndex, 2> fixed{
        muri::detail::MuriTimeIndex(std::move(intervals[0])), muri::detail::MuriTimeIndex(std::move(intervals[1]))};
    QVector<std::array<double, 2>> bias(contacts.size(), std::array<double, 2>{});
    const auto step = [&](int i) {
        return i > 0 && i < contacts.size() ? sweepStep(contacts.at(i - 1), contacts.at(i)) : 0;
    };
    for (int i = 0; i < contacts.size(); ++i) {
        task::CancellationScope::checkpoint();
        const auto& contact = contacts.at(i);
        if (contact.assignment != Hand::Either) continue;
        const auto start = contactPosition(contact.path, contact.path.start);
        const auto end = positionAtEnd(contact);
        for (int hand = 0; hand < 2; ++hand) {
            auto& cost = bias[i][hand];
            cost = 0.45 * qMax(0.0, hand == 0 ? start.x() : -start.x());
            for (int j : fixed[hand].intersecting(contact.path.start, contact.path.end + 0.16)) {
                const auto& other = contacts.at(j);
                const double gap = other.path.start - contact.path.end;
                if (gap >= 0.0) {
                    const double travel = QLineF(end, contactPosition(other.path, other.path.start)).length();
                    cost += 0.4 * travel;
                    if (travel > gap * ability.burstSpeed + palmRadius) cost += 3.0;
                    break;
                }
                const double through = qMin(contact.path.end, other.path.end);
                const double from = qMax(contact.path.start, other.path.start);
                if (through <= from + epsilon) continue;
                const auto separation = [&](double time) {
                    return QLineF(contactPosition(contact.path, time), contactPosition(other.path, time)).length();
                };
                if ((contact.button && other.button && contact.channel != other.channel)
                    || qMax(separation(from), separation(through)) > 2 * palmRadius) cost += 6.0;
            }
        }
    }
    const auto advance = [&](Track& track, int i, int hand) {
        if (track[hand] < 0 || contacts.at(i).path.end >= contacts.at(track[hand]).path.end) track[hand] = i;
    };
    const auto nextCost = [&](int i, int hand, const Track& track) {
        const auto& contact = contacts.at(i);
        const auto target = contactPosition(contact.path, contact.path.start);
        const auto home = chart::handOrderNaturalRestPoint(hand) + QPointF(0.0, restY);
        const auto* last = track[hand] < 0 ? nullptr : &contacts.at(track[hand]);
        const double gap = last ? contact.path.start - last->path.end : 0.0;
        const auto origin = !last || gap > 0.8 ? home : positionAtEnd(*last);
        const double distance = QLineF(origin, target).length();
        double cost = bias.at(i)[hand] + distance;
        if (!last || gap > 0.20) return cost;
        if (gap < -epsilon) return cost + 7.0;
        const int direction = step(i);
        if (track[hand] == i - 1 && direction && (step(i - 1) == direction || step(i + 1) == direction))
            return cost - distance * 0.85;
        if (distance > ability.burstSpeed * gap + palmRadius) cost += 3.0;
        const double beat = contact.nominal - last->nominal;
        if (last->kind == PlayContactKind::Strike && contact.kind == PlayContactKind::Strike
            && last->touchPad.isEmpty() && contact.touchPad.isEmpty() && beat > 0.0 && beat <= 0.115) {
            cost += contact.channel == last->channel ? 2.8 : 1.1;
        }
        return cost;
    };
    Track previous{-1, -1};
    for (int i = 0; i < contacts.size(); ++i) {
        task::CancellationScope::checkpoint();
        auto& contact = contacts[i];
        int hand = handIndex(contact.assignment);
        if (contact.assignment == Hand::Either) {
            int count = 1;
            while (count < 3 && i + count < contacts.size() && contacts.at(i + count).assignment == Hand::Either
                   && contacts.at(i + count).path.start <= contact.path.start + 0.22) ++count;
            double best = std::numeric_limits<double>::infinity();
            for (int mask = 0; mask < (1 << count); ++mask) {
                auto track = previous;
                double cost = 0.0;
                for (int j = 0; j < count; ++j) {
                    const int candidate = (mask >> j) & 1;
                    cost += nextCost(i + j, candidate, track) * (1.0 - 0.12 * j);
                    advance(track, i + j, candidate);
                }
                if (cost < best) { best = cost; hand = mask & 1; }
            }
            contact.assignment = hand == 0 ? Hand::Left : Hand::Right;
        }
        if (hand >= 0) advance(previous, i, hand);
    }
}

// Follow the tangent briefly when lifting off a Slide, or align with it
// before landing. Bound the control vector for sharply bent short segments.
QPointF traceTangent(const PlayContact& contact, bool entering, double duration)
{
    if (contact.kind != PlayContactKind::Trace) return {};
    const auto& path = contact.path;
    const double delta = qMin(0.025, path.end - path.start);
    if (delta <= epsilon) return {};
    const double at = entering ? path.start : path.end - delta;
    const auto direction = contactPosition(path, at + delta) - contactPosition(path, at);
    const double length = std::hypot(direction.x(), direction.y());
    if (length <= epsilon) return {};
    return direction * qMin(duration / delta, 0.55 / length);
}

bool coversTouchPad(const PlayContact& contact, const QPointF& point, double radius)
{
    return QLineF(point, touchPadPoint(contact.touchPad)).length()
        <= radius + muri::padRadius(contact.touchPad) / playFieldRadius + epsilon;
}

// A held pad cannot be released to hit its neighbour. Find one physical
// palm centre in the intersection of all the expanded sensor discs.
bool heldTouchCenter(const QVector<const PlayContact*>& contacts, double limit, QPointF* center, double* radius)
{
    constexpr int maximumHeldPads = 4;
    if (contacts.size() < 2 || contacts.size() > maximumHeldPads) return false;
    std::array<QPointF, maximumHeldPads> points;
    std::array<double, maximumHeldPads> pads;
    for (int i = 0; i < contacts.size(); ++i) {
        const QString& pad = contacts.at(i)->touchPad;
        if (pad.isEmpty() || contacts.at(i)->path.hand < 0
            || contacts.at(i)->path.hand != contacts.first()->path.hand) return false;
        for (int j = 0; j < i; ++j)
            if (pad == contacts.at(j)->touchPad) return false;
        points[i] = touchPadPoint(pad);
        pads[i] = muri::padRadius(pad) / playFieldRadius;
    }
    double required = std::numeric_limits<double>::infinity();
    QPointF best;
    const auto consider = [&](const QPointF& candidate) {
        double reach = 0.0;
        for (int i = 0; i < contacts.size(); ++i)
            reach = qMax(reach, QLineF(candidate, points[i]).length() - pads[i]);
        if (reach < required) { best = candidate; required = reach; }
    };
    for (int i = 0; i < contacts.size(); ++i) {
        consider(points[i]);
        for (int j = 0; j < i; ++j) {
            const double distance = QLineF(points[i], points[j]).length();
            if (distance > pads[i] + pads[j] + 2.0 * limit + epsilon) return false;
            if (distance <= epsilon) continue;
            const auto axis = (points[j] - points[i]) / distance;
            consider(points[i] + axis * (0.5 * (distance + pads[i] - pads[j])));
            if (contacts.size() < 3) continue;
            const double a = pads[i] + limit, b = pads[j] + limit;
            const double x = (a * a - b * b + distance * distance) / (2.0 * distance);
            const auto offset = QPointF(-axis.y(), axis.x()) * std::sqrt(qMax(0.0, a * a - x * x));
            consider(points[i] + axis * x + offset);
            consider(points[i] + axis * x - offset);
        }
    }
    if (required > limit + epsilon) return false;
    *center = best;
    *radius = qBound(*radius, required + 0.012, limit);
    return true;
}

bool touchSharingCenter(const QVector<const PlayContact*>& contacts, double radius, QPointF* center)
{
    if (contacts.size() < 2 || contacts.size() > maxMergedContacts
        || std::any_of(contacts.cbegin(), contacts.cend(), [](const auto* contact) { return contact->touchPad.isEmpty(); }))
        return false;

    const QPointF anchor = *center;
    const auto* first = contacts.first();
    qsizetype largest = 0;
    double nearest = std::numeric_limits<double>::infinity();
    const auto tryCenter = [&](const QPointF& candidate) {
        if (!coversTouchPad(*first, candidate, radius)) return;
        const auto count = std::count_if(contacts.cbegin(), contacts.cend(), [&](const auto* contact) {
            return coversTouchPad(*contact, candidate, radius);
        });
        const double distance = QLineF(anchor, candidate).length();
        if (count < largest || (count == largest && distance >= nearest)) return;
        largest = count;
        nearest = distance;
        *center = candidate;
    };
    tryCenter(anchor);
    for (int i = 0; i < contacts.size(); ++i) {
        const QString& firstPad = contacts.at(i)->touchPad;
        const QPointF from = touchPadPoint(firstPad);
        const double firstRadius = radius + muri::padRadius(firstPad) / playFieldRadius;
        for (int j = i + 1; j < contacts.size(); ++j) {
            const QString& secondPad = contacts.at(j)->touchPad;
            const QPointF to = touchPadPoint(secondPad);
            const double secondRadius = radius + muri::padRadius(secondPad) / playFieldRadius;
            const double separation = QLineF(from, to).length();
            if (separation > firstRadius + secondRadius) continue;
            tryCenter(from + (to - from) * (firstRadius / (firstRadius + secondRadius)));
        }
    }
    return largest == contacts.size();
}

// Plan, approach and press the same point. A compact touch chord may
// require spreading the fingers. Never increase a fixed-size palm or
// merge a second strike arriving at a different time.
bool touchChordCenter(const QVector<const PlayContact*>& contacts, bool held, bool adaptive,
    QPointF* center, double* radius)
{
    if (contacts.size() < 2) return false;
    if (held) return heldTouchCenter(contacts,
        adaptive ? FullReplayProfile::maximumPalmRadius : *radius, center, radius);
    QPointF candidate = *center;
    if (touchSharingCenter(contacts, *radius, &candidate)) {
        *center = candidate;
        return true;
    }
    if (!adaptive || std::any_of(contacts.cbegin(), contacts.cend(), [&](const auto* contact) {
        return std::abs(contact->nominal - contacts.first()->nominal) > epsilon;
    })) return false;
    return heldTouchCenter(contacts, FullReplayProfile::maximumPalmRadius, center, radius);
}

// A moving hand can open over neighbouring Touch pads while a finger
// stays on the slide. Keep the trace inside the real palm footprint;
// incomplete clusters still go through the normal sensor replay.
bool brushTouchPads(const QVector<const PlayContact*>& contacts, QPointF* center, double* radius)
{
    if (contacts.size() < 2 || contacts.size() > maxMergedContacts) return false;
    const QPointF trace = *center;
    constexpr double limit = FullReplayProfile::maximumPalmRadius;
    QPointF mean;
    int pads = 0;
    for (const auto* hit : contacts) {
        if (hit == contacts.first()) continue;
        if (hit->kind != PlayContactKind::Strike || hit->touchPad.isEmpty()) return false;
        const auto point = touchPadPoint(hit->touchPad);
        if (QLineF(trace, point).length() > 2 * limit + muri::padRadius(hit->touchPad) / playFieldRadius) continue;
        mean += point;
        ++pads;
    }
    if (!pads) return false;
    const auto delta = mean / pads - trace;
    const double distance = std::hypot(delta.x(), delta.y());
    if (distance > epsilon) *center += delta * qMin(0.5, limit / distance);
    *radius = qMax(*radius, QLineF(*center, trace).length());
    for (const auto* hit : contacts) {
        if (hit == contacts.first()) continue;
        const double needed = QLineF(*center, touchPadPoint(hit->touchPad)).length()
            - muri::padRadius(hit->touchPad) / playFieldRadius;
        *radius = qMax(*radius, qMin(limit, needed + 0.012));
    }
    return std::all_of(contacts.cbegin() + 1, contacts.cend(), [&](const auto* hit) {
        return coversTouchPad(*hit, *center, *radius);
    });
}

bool sharingCenter(const QVector<const PlayContact*>& active, double second, double radius, QPointF* center)
{
    if (active.size() > maxMergedContacts) return false;
    QVector<QPointF> targets;
    int button = -1;
    QPointF buttonPoint;
    for (const auto* contact : active) {
        if (contact->button) {
            if (button >= 0 && button != contact->channel) return false;
            button = contact->channel;
            buttonPoint = contactPosition(contact->path, second);
            continue;
        }
        targets.append(contactPosition(contact->path, second));
    }
    if (targets.isEmpty()) return true;
    if (button >= 0) {
        const bool close = targets.size() == 1 && QLineF(buttonPoint, targets.first()).length() <= 0.30;
        if (close) *center = targets.first();
        return close;
    }
    if (targets.size() == 1) { *center = targets.first(); return true; }
    const auto circle = muri::detail::smallestCoveringCircle(targets);
    if (!circle.valid || circle.radius > radius + epsilon) return false;
    *center = circle.center;
    return true;
}

} // namespace

void addPlayHandContact(PlayHandMotion& hand, const ContactAction& action, bool button,
                        int lane, PlayContactKind kind, double second)
{
    if (!hand.touching || (!button && !hand.screen)) hand.contact = contactPosition(action, second);
    hand.touching = true;
    hand.screen |= !button;
    hand.source = action.tokenStart;
    hand.palmRadius = qMax(hand.palmRadius, action.radius);
    if (button) hand.buttonLane = lane;
    if (kind == PlayContactKind::Hold || (kind == PlayContactKind::Trace && hand.kind != PlayContactKind::Hold))
        hand.kind = kind;
}

void HandPlayContacts::rebuild(const QVector<TimelineNoteMarker>& markers, double palmRadius, double restY,
    const MuriRenderOptions* settings, const PlayTraceShortcuts& shortcuts, PlayTraceStyle traceStyle)
{
    contacts_.clear();
    tracks_ = {};
    movementTimes_.clear();
    movementPositions_ = {};
    crossingLift_ = {};
    palmRadius_ = palmRadius;
    restY_ = restY;
    physicalMotion_ = settings != nullptr;
    adaptivePalm_ = settings && settings->playProfile.adaptivePalm;
    const auto& ability = playAbility(settings ? settings->playProfile.ratingTier : playRatingDefaultTier);
    const double reaction = settings
        ? qMax(0.0, ability.reactionSeconds + (settings->playProfile.reactionMs - 140) / 1000.0) : 0.0;
    const double tapFlow = settings ? settings->playTapFlowSpeed : preview_gameplay::kPreviewTimingDefaultFlowSpeed;
    const double touchFlow = settings ? settings->playTouchFlowSpeed : tapFlow;
    const slide_judge::LaunchBeatIndex launches(markers);
    QVector<int> traceStarts;
    QHash<QString, int> sharedHeads;
    for (const auto& marker : markers) {
        task::CancellationScope::checkpoint();
        if (marker.parseOrder < 0 || !std::isfinite(marker.second) || marker.isMine || marker.lane < 1 || marker.lane > 9) continue;
        const bool slide = marker.type == "slide" || marker.type == "wifi";
        const bool touch = marker.type == "touch" || marker.type == "touch_hold";
        const bool hold = marker.type == "hold" || marker.type == "touch_hold";
        if ((!touch && marker.lane > 8) || (!slide && !touch && !hold && marker.type != "tap")) continue;
        if ((!slide || marker.hasHeadStar) && !marker.headMine) {
            const bool button = !touch && (!settings || settings->playProfile.preferButtons);
            const QPointF point = touch ? (marker.touchPoint - QPointF(270, 270)) / playFieldRadius
                                        : button ? (settings ? externalButtonPosition(marker.lane) : buttonPosition(marker.lane))
                                                 : buttonPosition(marker.lane) * 0.88;
            if (finitePoint(point)) {
                ContactAction path;
                // Preserve the original hand separately from the temporary
                // assignment used for unmarked playback.
                path.hand = handIndex(marker.handOrderHead);
                path.start = marker.second;
                path.end = hold && std::isfinite(marker.endSecond)
                    ? qMax(marker.second + pressSeconds, marker.endSecond) : marker.second + pressSeconds;
                path.points = {point};
                PlayContact head{hold ? PlayContactKind::Hold : PlayContactKind::Strike,
                    physicalHandOrderHand(marker.handOrderHead), std::move(path), marker.parseOrder, -1, marker.lane, button, true};
                head.appear = marker.second - arrivalLead(touch ? touchFlow : tapFlow, marker.hsMultiplier, false);
                head.ready = head.appear + reaction;
                head.nominal = marker.second;
                if (touch) head.touchPad = marker.touchPad;
                if (slide) {
                    const QString key = QStringLiteral("%1/%2/%3/%4/%5")
                        .arg(marker.sourceLine).arg(marker.sourceCol).arg(marker.lane)
                        .arg(marker.eachGroupId).arg(marker.second, 0, 'g', 16);
                    const auto it = sharedHeads.constFind(key);
                    if (it == sharedHeads.cend()) {
                        sharedHeads.insert(key, contacts_.size());
                        contacts_.append(std::move(head));
                    } else {
                        auto& first = contacts_[it.value()].assignment;
                        if (first != head.assignment) first = Hand::Unspecified;
                    }
                } else {
                    contacts_.append(std::move(head));
                }
            }
        }
        if (!slide || marker.trackMine || !std::isfinite(marker.slideTraceSecond)
            || !std::isfinite(marker.endSecond) || marker.endSecond <= marker.slideTraceSecond) continue;
        const double appear = marker.second - arrivalLead(tapFlow, marker.hsMultiplier, true);
        if (marker.type == "slide") {
            const int first = contacts_.size();
            auto path = slidePath(marker);
            if (settings && !shortcuts.contains(marker.parseOrder)) fitShortSlide(path, marker, launches);
            appendTrace(contacts_, path, marker.handOrderTrackStops, marker.parseOrder, 0,
                appear, reaction, shortcuts.value(marker.parseOrder));
            if (settings && traceStyle != PlayTraceStyle::OnTime && contacts_.size() > first
                && !shortcuts.contains(marker.parseOrder))
                traceStarts.append(first);
        } else if (marker.handOrderWifiMode == HandOrderWifiMode::Legacy) {
            appendTrace(contacts_, wifiCenterPath(marker), marker.handOrderTrackStops, marker.parseOrder, 0,
                appear, reaction, shortcuts.value(marker.parseOrder));
        } else {
            QVector<ContactAction> sectors, single;
            if (!buildWifiHandOrderActions(marker, &sectors, &single)) {
                appendTrace(contacts_, wifiCenterPath(marker), {}, marker.parseOrder, 0, appear, reaction);
            } else if (marker.handOrderWifiMode == HandOrderWifiMode::Single) {
                const bool left = marker.handOrderTrackStops.value(0).hand == Hand::Left;
                const auto& path = single.at(left ? 1 : 0);
                appendTrace(contacts_, path, marker.handOrderTrackStops, marker.parseOrder, 0, appear, reaction,
                    shortcuts.value(marker.parseOrder), adaptivePalm_ ? path.radius : 0.0);
            } else {
                for (int sector = 0; sector < sectors.size(); ++sector) {
                    const auto& path = sectors.at(sector);
                    appendTrace(contacts_, path, marker.handOrderWifiSectorStops.value(sector), marker.parseOrder, sector, appear,
                        reaction, shortcuts.value(marker.parseOrder), adaptivePalm_ ? path.radius : 0.0);
                }
            }
        }
    }
    if (settings) {
        QHash<int, const TimelineNoteMarker*> bySource;
        for (const auto& marker : markers) bySource.insert(marker.parseOrder, &marker);
        std::array<QVector<muri::detail::MuriTimeInterval>, 2> busy;
        for (int i = 0; i < contacts_.size(); ++i) {
            const auto& contact = contacts_.at(i);
            const int hand = handIndex(contact.assignment);
            if (hand >= 0) busy[hand].append({contact.path.start, contact.path.end, i});
            else if (contact.assignment == Hand::Either)
                for (auto& intervals : busy) intervals.append({contact.path.start, contact.path.end, i});
        }
        const std::array<muri::detail::MuriTimeIndex, 2> index{
            muri::detail::MuriTimeIndex(std::move(busy[0])), muri::detail::MuriTimeIndex(std::move(busy[1]))};
        // On a short launch, let the same hand release its outer key
        // before crossing to the inner A sensor. Never move the key press.
        for (auto& trace : contacts_) {
            const int hand = handIndex(trace.assignment);
            if (hand < 0 || trace.kind != PlayContactKind::Trace || trace.path.end - trace.path.start > 0.10) continue;
            const auto* marker = bySource.value(trace.source);
            if (!marker || marker->type != "slide" || marker->handOrderTrackStops.size() != 1
                || std::abs(trace.path.start - marker->slideTraceSecond) > epsilon) continue;
            for (int indexOnHand : index[hand].intersecting(trace.path.start, trace.path.start)) {
                const auto& key = contacts_.at(indexOnHand);
                if (!key.button || key.kind != PlayContactKind::Strike || key.channel != marker->lane
                    || std::abs(key.nominal - trace.path.start) > epsilon) continue;
                const double gap = QLineF(key.path.points.first(), trace.path.points.first()).length();
                if (gap < 0.18) continue;
                const double delay = pressSeconds + gap / transferSpeed;
                if (trace.path.end + delay > slide_judge::timingForMarker(*marker, &launches).perfectEndSecond) break;
                trace.path.start += delay;
                trace.path.end += delay;
                for (double& stamp : trace.path.times) stamp += delay;
                break;
            }
        }
        std::array<QVector<QPair<double, double>>, 2> moved;
        for (int i : traceStarts) {
            auto& contact = contacts_[i];
            const auto* marker = bySource.value(contact.source, nullptr);
            if (!marker || marker->slideEach || !explicitHand(contact.assignment) || marker->handOrderTrackStops.size() != 1) continue;
            const auto timing = slide_judge::timingForMarker(*marker, &launches);
            if (!timing.valid || timing.usesLaunchBeat || std::abs(contact.path.start - timing.traceSecond) > epsilon) continue;
            const double earliest = qMax(qMax(contact.ready, marker->second + 0.035),
                timing.traceSecond - 0.20);
            // Preserve the same Perfect reference as Slide judgement timing.
            double start = qMax(earliest, timing.traceSecond + timing.perfectStartSecond - timing.judgementSecond + 0.025);
            const int hand = handIndex(contact.assignment);
            // A stroke ending on an outer tap should enter its last A
            // sensor with the tap. Pushing as early as possible here can
            // trigger an ordinary key before its critical window.
            bool landsOnKey = false;
            if (marker->slideSegmentKeys.size() == 1 && marker->slideTrackKey.contains('-')
                && marker->endSecond - timing.traceSecond <= 0.18) {
                for (int j : index[hand].intersecting(timing.traceSecond - epsilon, timing.traceSecond + epsilon)) {
                    const auto& press = contacts_.at(j);
                    if (!press.button || press.channel != marker->endLane
                        || std::abs(press.nominal - timing.traceSecond) > epsilon) continue;
                    landsOnKey = true;
                    start = qMax(start, timing.traceSecond - (timing.judgementSecond - timing.traceSecond) - 0.008);
                    break;
                }
            }
            const double shift = start - timing.traceSecond;
            if (shift >= -0.01) continue;
            const double approach = qMax(contact.ready, start - 0.12);
            const auto busyAtStart = index[hand].intersecting(approach, contact.path.start - epsilon);
            if (std::any_of(busyAtStart.cbegin(), busyAtStart.cend(), [&](int j) {
                    const auto& prior = contacts_.at(j);
                    if (j == i || prior.path.end <= approach) return false;
                    if (prior.kind == PlayContactKind::Trace && prior.path.start >= start
                        && prior.path.start <= contact.path.start + epsilon) return true;
                    const double travel = QLineF(positionAtEnd(prior), contactPosition(contact.path, contact.path.start)).length();
                    return prior.path.end + travel / ability.burstSpeed > start + epsilon;
                })) continue;
            if (std::any_of(moved[hand].cbegin(), moved[hand].cend(), [&](const auto& interval) {
                    return interval.first < start + pressSeconds && interval.second > approach;
                })) continue;
            for (double& stamp : contact.path.times) stamp += shift;
            contact.path.start += shift;
            contact.path.end += shift;
            if (landsOnKey) contact.path.end = qMin(contact.path.end, timing.traceSecond);
            moved[hand].append({start, contact.path.end});
        }
        if (adaptivePalm_) {
            for (int i = 0; i < contacts_.size(); ++i) {
                auto& contact = contacts_[i];
                if (contact.kind != PlayContactKind::Trace) continue;
                const int hand = handIndex(contact.assignment);
                if (contact.minimumRadius > 0.0) continue;
                if (traceStyle != PlayTraceStyle::Adaptive && contact.part == 0
                    && bySource.value(contact.source)->type == "slide") {
                    contact.fingertip = true;
                    continue;
                }
                if (hand < 0) continue;
                // Slide groups can brush the opposite hand's live path. Use
                // a fingertip when the tracks approach within a palm width.
                const auto neighbours = index[1 - hand].intersecting(contact.path.start, contact.path.end);
                for (int j : neighbours) {
                    const auto& peer = contacts_.at(j);
                    if (peer.kind != PlayContactKind::Trace || peer.source == contact.source) continue;
                    const double start = qMax(contact.path.start, peer.path.start);
                    const double end = qMin(contact.path.end, peer.path.end);
                    if (end <= start + epsilon) continue;
                    for (int sample = 0; sample < 7; ++sample) {
                        const double at = start + (end - start) * sample / 6.0;
                        if (QLineF(contactPosition(contact.path, at), contactPosition(peer.path, at)).length()
                            >= qMax(0.14, palmRadius_ * 2.2)) continue;
                        contact.fingertip = true;
                        break;
                    }
                    if (contact.fingertip) break;
                }
            }
        }
    }
    const auto byStart = [](const auto& a, const auto& b) {
        if (a.path.start != b.path.start) return a.path.start < b.path.start;
        return a.source < b.source;
    };
    std::stable_sort(contacts_.begin(), contacts_.end(), byStart);

    if (std::any_of(contacts_.cbegin(), contacts_.cend(), [](const auto& c) { return c.assignment == Hand::Either; }))
        resolveFlexibleHands(contacts_, ability, palmRadius_, restY_);

    if (settings) {
        // A fast staircase can be swept on the inner edge of the A sensors.
        // The intervening motion continues in the same direction between hits.
        std::array<QVector<int>, 2> sweeps;
        std::array<int, 2> directions{};
        for (int i = 0; i < contacts_.size(); ++i) {
            const auto& contact = contacts_.at(i);
            const int hand = handIndex(contact.assignment);
            if (hand < 0) continue;
            auto& run = sweeps[hand];
            // A Hold may finish a stroke on the last A pad, but cannot
            // continue into another pad until lifted.
            const bool candidate = contact.kind != PlayContactKind::Trace && contact.touchPad.isEmpty();
            if (!candidate) { run.clear(); continue; }
            if (!run.isEmpty()) {
                const auto& prior = contacts_.at(run.last());
                const int direction = sweepStep(prior, contact);
                const double gap = contact.nominal - prior.nominal;
                // A repeated lane, reversal, skipped pad or pause starts a
                // new stroke, including when both hands sweep in tandem.
                const bool continuous = run.size() == 1 || (directions[hand] == direction
                    && gap <= 1.55 * (prior.nominal - contacts_.at(run.at(run.size() - 2)).nominal) + epsilon);
                if (direction != 0 && continuous && (contact.kind != PlayContactKind::Hold || run.size() >= 2)) {
                    directions[hand] = direction;
                    run.append(i);
                    if (run.size() >= 3) {
                        const auto useSweep = [&](int id) {
                            auto& action = contacts_[id];
                            action.sweep = true;
                            action.button = false;
                            action.sweepDirection = id == run.first() ? 0 : direction;
                            action.path.points[0] = buttonPosition(action.channel) * sweepRadius;
                        };
                        if (run.size() == 3) { useSweep(run.at(0)); useSweep(run.at(1)); }
                        useSweep(i);
                    }
                    continue;
                }
            }
            run = {i};
        }
        std::array<int, 2> previous{-1, -1};
        std::array<int, 2> lastStrike{-1, -1};
        std::array<int, 8> lastButton;
        lastButton.fill(-1);
        std::array<QVector<const PlayContact*>, 2> touchBatches;
        std::array<int, 2> touchCount{};
        std::array<QPointF, 2> touchLanding;
        qsizetype groupEnd = 0;
        std::array<QVector<int>, 2> heldPads;
        QSet<int> releasedHolds;
        const double press = 0.011 + 0.07 * ability.repeatSeconds;
        const double entry = sweepEntryFraction(adaptivePalm_ ? qMax(0.015, palmRadius_ * 0.40) : palmRadius_);
        const auto releaseOne = [&](int index, double departure, double latest) {
            if (index < 0 || releasedHolds.contains(index)) return;
            auto& hold = contacts_[index];
            if (hold.kind != PlayContactKind::Hold || hold.path.end <= departure) return;
            const double minimum = qMax(hold.path.start + press,
                hold.path.end - FullReplayProfile::holdTailIgnoreSeconds + 1.0 / FullReplayProfile::ticksPerSecond);
            if (minimum > latest) return;
            hold.path.end = qMin(hold.path.end, qMax(minimum, departure));
            releasedHolds.insert(index);
        };
        const auto releaseFor = [&](int index, double departure, double latest) {
            if (index < 0) return;
            const auto& hold = contacts_.at(index);
            const int hand = handIndex(hold.assignment);
            const double tail = hold.path.end;
            if (hand >= 0 && heldPads[hand].contains(index)) {
                // One hand leaves all contacts with a common tail together.
                // Each hold still has its own protected body and release window.
                for (int id : heldPads[hand])
                    if (id != index && std::abs(contacts_.at(id).path.end - tail) < epsilon)
                        releaseOne(id, departure, latest);
            }
            releaseOne(index, departure, latest);
        };
        for (int i = 0; i < contacts_.size(); ++i) {
            task::CancellationScope::checkpoint();
            auto& contact = contacts_[i];
            const int hand = handIndex(contact.assignment);
            if (hand < 0) continue;
            if (i >= groupEnd) {
                touchCount.fill(0);
                groupEnd = i;
                while (groupEnd < contacts_.size() && contacts_.at(groupEnd).path.start <= contact.path.start + epsilon) {
                    const auto& member = contacts_.at(groupEnd++);
                    const int side = handIndex(member.assignment);
                    if (side >= 0 && member.kind == PlayContactKind::Strike && !member.touchPad.isEmpty())
                        ++touchCount[side];
                }
            }
            auto* prior = previous[hand] >= 0 ? &contacts_[previous[hand]] : nullptr;
            const auto* strike = lastStrike[hand] >= 0 ? &contacts_.at(lastStrike[hand]) : nullptr;
            if (contact.strikes) {
                const bool touch = !contact.touchPad.isEmpty();
                QPointF target = contact.path.points.first();
                auto& batch = touchBatches[hand];
                if (!touch) batch.clear();
                else batch.removeIf([&](const auto* member) {
                    if (std::abs(member->nominal - contact.nominal) <= epsilon) return false;
                    return member->kind != PlayContactKind::Hold || member->path.end <= contact.nominal + epsilon;
                });
                bool shareTouch = false;
                const PlayContact* simultaneous = nullptr;
                if (!batch.isEmpty()) {
                    if (std::abs(batch.last()->nominal - contact.nominal) <= epsilon) simultaneous = batch.last();
                    batch.append(&contact);
                    const bool holding = std::any_of(batch.cbegin(), batch.cend(), [](const auto* member) {
                        return member->kind == PlayContactKind::Hold;
                    });
                    double radius = palmRadius_;
                    shareTouch = touchChordCenter(batch, holding, adaptivePalm_, &target, &radius);
                    if (!shareTouch) {
                        batch.clear();
                        target = contact.path.points.first();
                    }
                }
                const double gap = strike ? qMax(0.0, contact.nominal - strike->nominal) : 1.0;
                const double travel = prior ? QLineF(positionAtEnd(*prior), target).length() : 0.0;
                const double density = gap > epsilon ? std::clamp((0.23 - gap) / 0.18, 0.0, 1.0) : 0.4;
                const double motion = std::clamp(travel / (ability.sustainedSpeed * qMax(gap, 0.08)), 0.0, 1.5);
                const double spread = ability.timingSpreadSeconds * (0.52 + 0.62 * density + 0.33 * motion);
                double hit = contact.nominal + spread * playTimingVariation(contact.source, contact.channel);
                // A large fan takes several palm positions. Begin the
                // sweep inside the early Touch window so the far side
                // can be reached without increasing movement speed.
                const bool wideSweep = touch && contact.kind == PlayContactKind::Strike && touchCount[hand] > 4
                    && (!prior || prior->path.end < contact.nominal || (simultaneous && prior == simultaneous));
                if (wideSweep)
                    hit -= qMin(0.11, 0.022 * (touchCount[hand] - 4));
                if (shareTouch && simultaneous) hit = simultaneous->path.start;
                else if (wideSweep && simultaneous && simultaneous->kind == PlayContactKind::Strike) {
                    // Leave from the shared centre of the preceding
                    // cluster. Its last pad may lie on the leading edge.
                    const double travelBetween = QLineF(touchLanding[hand], target).length();
                    hit = qMax(hit, simultaneous->path.end
                        + travelBetween / qMin(transferSpeed, ability.burstSpeed) + 1.0 / FullReplayProfile::ticksPerSecond);
                }
                hit = qMax(hit, contact.ready);

                const bool sweeping = prior && continuesSweep(*prior, contact);
                if (sweeping) {
                    const double offset = qBound(0.0, entry * (gap - minimumSweepPress), 0.035);
                    if (prior->sweepDirection == 0) prior->path.end += offset;
                    hit += offset;
                }
                const double speed = sweeping ? qMin(sweepSpeed, ability.burstSpeed * sweepSpeedFactor)
                    : qMin(transferSpeed, ability.burstSpeed);
                const bool brush = touch && contact.kind == PlayContactKind::Strike && adaptivePalm_ && prior
                    && prior->kind == PlayContactKind::Trace && !prior->fingertip
                    && prior->path.start <= hit && hit < prior->path.end
                    && QLineF(contactPosition(prior->path, hit), contact.path.points.first()).length()
                        <= 2 * FullReplayProfile::maximumPalmRadius + muri::padRadius(contact.touchPad) / playFieldRadius;
                if (!shareTouch && !brush && prior && (prior->nominal < contact.nominal - epsilon || touch)) {
                    const double window = touch ? TouchJudgeProfile::lateAvailableSeconds : FullReplayProfile::tapAvailableSeconds;
                    double departure = hit - travel / speed;
                    if (heldPads[hand].size() > 1 && heldPads[hand].contains(previous[hand])) {
                        for (int id : heldPads[hand]) {
                            const auto& held = contacts_.at(id);
                            if (std::abs(held.path.end - prior->path.end) > epsilon) continue;
                            const double distance = QLineF(positionAtEnd(held), target).length();
                            departure = qMin(departure, hit - distance / ability.sustainedSpeed);
                        }
                    }
                    releaseFor(previous[hand], departure, hit + window);
                    const double plannedHit = hit;
                    if (prior->kind != PlayContactKind::Hold || prior->path.end <= contact.nominal + window) {
                        // Leave room to decelerate before the press. A late
                        // approach that consumes the entire touch radius
                        // can miss its own first physical input sample.
                        const double tolerance = contact.button ? buttonTravelTolerance : 0.5 * qMax(palmRadius_, 0.065);
                        hit = qMax(hit, prior->path.end + qMax(0.0, travel - tolerance) / speed);
                    }
                    if (strike && gap > epsilon)
                        hit = qMax(hit, strike->path.start + ability.repeatSeconds * (sweeping ? 0.43 : 1.0));
                    const double critical = touch ? TouchJudgeProfile::criticalSeconds : FullReplayProfile::tapCriticalSeconds;
                    contact.travelLimited = !sweeping && hit > plannedHit + epsilon && hit > contact.nominal + critical;
                }
                if (contact.button && lastButton[contact.channel - 1] >= 0) {
                    const auto& earlier = contacts_.at(lastButton[contact.channel - 1]);
                    if (earlier.nominal < contact.nominal - epsilon && earlier.kind == PlayContactKind::Strike)
                        hit = qMax(hit, earlier.path.end + 1.0 / FullReplayProfile::ticksPerSecond);
                }
                const double window = touch ? TouchJudgeProfile::lateAvailableSeconds : FullReplayProfile::tapAvailableSeconds;
                if (hit > contact.nominal + window) {
                    // An already lost strike must not delay every following beat.
                    if (contact.kind == PlayContactKind::Strike) {
                        contact.abandoned = true;
                        batch.clear();
                        continue;
                    }
                    // A late Hold can still count its held body.
                    hit = qMin(hit, qMax(contact.path.end, contact.nominal + window));
                }
                contact.path.start = qMax(contact.nominal - FullReplayProfile::tapAvailableSeconds, hit);
                contact.path.end = contact.kind == PlayContactKind::Hold
                    ? qMax(contact.path.end, contact.path.start + press)
                    : contact.path.start + (contact.sweep ? minimumSweepPress : press);
                if (!shareTouch || !simultaneous) lastStrike[hand] = i;
                if (touch) {
                    touchLanding[hand] = target;
                    if (batch.isEmpty()) batch.append(&contact);
                }
                if (touch && contact.kind == PlayContactKind::Hold) {
                    auto& held = heldPads[hand];
                    if (!shareTouch) held.clear();
                    held.removeIf([&](int id) { return contacts_.at(id).path.end <= contact.path.start; });
                    held.append(i);
                }
                if (contact.button) lastButton[contact.channel - 1] = i;
            } else {
                touchBatches[hand].clear();
                // The same tail allowance applies when the next action is
                // the start of a Slide or the receiving half of a handoff.
                if (prior && prior->kind == PlayContactKind::Hold && prior->path.start < contact.path.start) {
                    const auto start = contactPosition(contact.path, contact.path.start);
                    const double travel = QLineF(positionAtEnd(*prior), start).length();
                    releaseFor(previous[hand], contact.path.start - travel / ability.sustainedSpeed, contact.path.start);
                }
            }
            if (!prior || contact.path.end >= prior->path.end) previous[hand] = i;
        }
        std::stable_sort(contacts_.begin(), contacts_.end(), byStart);
        separateRimContacts(contacts_, markers);
    }

    std::array<QVector<muri::detail::MuriTimeInterval>, 2> intervals;
    QVector<muri::detail::MuriTimeInterval> cues;
    for (int i = 0; i < contacts_.size(); ++i) {
        const auto& contact = contacts_.at(i);
        const int hand = handIndex(contact.assignment);
        if (hand >= 0 && !contact.abandoned) {
            tracks_[hand].starts.append(i);
            intervals[hand].append({contact.path.start, contact.path.end, i});
        }
        cues.append({qMax(contact.appear, contact.path.start - cueLead), contact.path.end + cueFade, i});
    }
    for (int hand = 0; hand < 2; ++hand) {
        auto& track = tracks_[hand];
        track.ends = track.starts;
        std::stable_sort(track.ends.begin(), track.ends.end(), [&](int a, int b) {
            return contacts_.at(a).path.end < contacts_.at(b).path.end;
        });
        track.index = muri::detail::MuriTimeIndex(std::move(intervals[hand]));
    }
    cues_ = muri::detail::MuriTimeIndex(std::move(cues));

    if (!physicalMotion_) return;
    movementTimes_ = reviewTimes();
    std::array<PlayMovement, 2> efforts;
    std::array<QPointF, 2> positions;
    const std::array<QPointF, 2> homes{chart::handOrderNaturalRestPoint(0) + QPointF(0, restY_),
        chart::handOrderNaturalRestPoint(1) + QPointF(0, restY_)};
    for (int hand = 0; hand < 2; ++hand) {
        movementPositions_[hand].reserve(movementTimes_.size());
        crossingLift_[hand].fill(0.0, movementTimes_.size());
    }
    int over = -1;
    for (qsizetype i = 0; i < movementTimes_.size(); ++i) {
        task::CancellationScope::checkpoint();
        const double second = movementTimes_.at(i);
        const double elapsed = i == 0 ? 0.0 : second - movementTimes_.at(i - 1);
        std::array<PlayHandMotion, 2> motions;
        std::array<QPointF, 2> targets;
        for (int hand = 0; hand < 2; ++hand)
            targets[hand] = plannedPositionAt(hand, second, &motions[hand], nullptr);

        const int yield = motions[0].touching ? 1 : motions[1].touching ? 0
            : motions[0].targetSecond < motions[1].targetSecond ? 1 : 0;
        if (!motions[yield].touching)
            routeFreeHand(yield, second, motions[yield], targets[1 - yield], homes[yield], &targets[yield]);
        for (int hand = 0; hand < 2; ++hand) {
            const auto& motion = motions[hand];
            const auto& target = targets[hand];
            auto& position = positions[hand];
            auto& effort = efforts[hand];
            if (i == 0 || elapsed > approachSeconds + 0.5) {
                position = target;
                effort = {};
            } else if (elapsed > epsilon) {
                const double distance = QLineF(position, target).length();
                const double efficiency = motion.sweeping ? sweepSpeedFactor : 1.0;
                const double limit = motion.sweeping ? sweepSpeed
                    : motion.screen && motion.kind == PlayContactKind::Trace ? traceSpeed : transferSpeed;
                const double moved = qMin(distance, qMin(limit, effort.speed(ability) * efficiency) * elapsed);
                if (distance > epsilon) position += (target - position) * (moved / distance);
                effort.advance(ability, elapsed, moved / efficiency, motion.touching);
            }
            movementPositions_[hand].append(position);
        }
        // Pick the yielding arm at entry and keep the same depth order
        // through the crossing even when the two hands trade duties.
        const auto delta = positions[0] - positions[1];
        const double cross = smoothStep((delta.x() + 0.24) / 0.48);
        const double near = smoothStep((0.42 - std::hypot(delta.x(), delta.y())) / 0.24);
        const double separation = smoothStep((1.45 - std::abs(delta.y())) / 1.15);
        const double risk = qMax(near, cross * separation);
        if (risk < epsilon) over = -1;
        else if (over < 0) over = yield;
        if (over >= 0) crossingLift_[over][i] = risk;
    }
    for (auto& lift : crossingLift_) {
        for (qsizetype i = 1; i < movementTimes_.size(); ++i)
            lift[i] = qMax(lift.at(i), lift.at(i - 1) - (movementTimes_.at(i) - movementTimes_.at(i - 1)) / 0.14);
        for (qsizetype i = movementTimes_.size() - 1; i > 0; --i)
            lift[i - 1] = qMax(lift.at(i - 1), lift.at(i) - (movementTimes_.at(i) - movementTimes_.at(i - 1)) / 0.105);
    }
}

QPointF HandPlayContacts::positionAt(int hand, double second, PlayHandMotion* motion,
                                    QVector<PlayContactCue>* cues) const
{
    if (movementTimes_.isEmpty() || second < movementTimes_.first() || second > movementTimes_.last())
        return plannedPositionAt(hand, second, motion, cues);
    const auto right = std::lower_bound(movementTimes_.cbegin(), movementTimes_.cend(), second);
    const auto index = right - movementTimes_.cbegin();
    const auto& points = movementPositions_[hand];
    QPointF actual = points.at(index);
    double lift = crossingLift_[hand].at(index);
    if (index > 0 && *right > second) {
        const auto left = right - 1;
        const double t = (second - *left) / (*right - *left);
        actual = points.at(index - 1) + (actual - points.at(index - 1)) * t;
        lift = std::lerp(crossingLift_[hand].at(index - 1), lift, t);
    }
    if (!motion && !cues) return actual;
    const auto target = plannedPositionAt(hand, second, motion, cues);
    if (motion) {
        motion->wristLift = lift;
        if (!motion->touching)
            motion->freeDepth += 0.16 * lift * smoothStep((motion->freeDepth - playButtonDepth) / 0.09);
    }
    if (!motion || !motion->touching) return actual;
    const double tolerance = motion->buttonLane > 0 ? buttonTravelTolerance
        : qMax(0.065, motion->palmRadius);
    // The centre can move farther than the palm radius while a finger
    // continues holding the old sensor. Keep contact only while covered.
    if (motion->screen && motion->kind == PlayContactKind::Hold) {
        bool anchored = false;
        double radius = motion->palmRadius;
        for (int id : tracks_[hand].index.intersecting(second, second)) {
            const auto& held = contacts_.at(id);
            if (held.kind != PlayContactKind::Hold || held.touchPad.isEmpty() || second >= held.path.end
                || (motion->blocked && held.source != motion->source)) continue;
            anchored = true;
            const double reach = QLineF(actual, touchPadPoint(held.touchPad)).length()
                - muri::padRadius(held.touchPad) / playFieldRadius;
            radius = qMax(radius, reach);
        }
        const double limit = adaptivePalm_ ? FullReplayProfile::maximumPalmRadius : palmRadius_;
        if (anchored && radius <= limit + epsilon) {
            if (radius > motion->palmRadius) motion->palmRadius = qMin(limit, radius + 0.012);
            return actual;
        }
    }
    // Accept the actual fingertip within reach. Snapping it to the target
    // creates a jump on both sides of a hit and can touch a different pad.
    if (QLineF(actual, target).length() <= tolerance) return actual;
    motion->blocked = true;
    motion->touching = false;
    motion->buttonLane = 0;
    motion->screen = false;
    motion->freeDepth = 0.08;
    if (cues) for (auto& cue : *cues) {
        if (handIndex(cue.hand) == hand && cue.timeToContact <= epsilon
            && second < contacts_.at(cue.contactIndex).path.end && cue.block == PlayBlock::None)
            cue.block = PlayBlock::TooFast;
    }
    return actual;
}

QPointF HandPlayContacts::plannedPositionAt(int hand, double second, PlayHandMotion* motion,
                                           QVector<PlayContactCue>* cues) const
{
    const auto& track = tracks_[hand];
    const auto active = track.index.intersecting(second, second);
    QVector<const PlayContact*> contacts;
    for (int index : active) {
        const auto& contact = contacts_.at(index);
        if (second < contact.path.end) contacts.append(&contact);
    }
    const auto priorAt = [&](double through) -> const PlayContact* {
        const auto ended = std::upper_bound(track.ends.cbegin(), track.ends.cend(), through,
            [&](double time, int index) { return time < contacts_.at(index).path.end; });
        return ended == track.ends.cbegin() ? nullptr : &contacts_.at(*(ended - 1));
    };
    const auto upcoming = std::upper_bound(track.starts.cbegin(), track.starts.cend(), second,
        [&](double time, int index) { return time < contacts_.at(index).path.start; });
    const auto* next = upcoming == track.starts.cend() ? nullptr : &contacts_.at(*upcoming);
    QPointF landing;
    double landingRadius = palmRadius_;
    bool sharedLanding = false;
    if (next) {
        landing = contactPosition(next->path, next->path.start);
        if (!next->touchPad.isEmpty() && second >= next->ready - epsilon
            && next->path.start - second <= (contacts.isEmpty() ? approachSeconds : 0.065)) {
            QVector<const PlayContact*> simultaneous;
            bool held = false;
            for (int id : track.index.intersecting(next->path.start, next->path.start)) {
                const auto& item = contacts_.at(id);
                if (item.path.end <= next->path.start || item.ready > second + epsilon) continue;
                simultaneous.append(&item);
                held |= item.kind == PlayContactKind::Hold;
            }
            sharedLanding = touchChordCenter(simultaneous, held, adaptivePalm_, &landing, &landingRadius);
        }
    }
    if (next && motion && second >= next->ready - epsilon) {
        motion->nextTarget = landing;
        motion->targetSecond = next->path.start;
        if (next->path.start - second <= postureLookaheadSeconds) motion->source = next->source;
    }
    const auto home = chart::handOrderNaturalRestPoint(hand) + QPointF(0, restY_);
    const auto rested = [&](const PlayContact* prior, double time) {
        if (!prior) return home;
        const auto end = positionAtEnd(*prior);
        const double distance = QLineF(end, home).length();
        if (distance <= epsilon) return home;
        const double moved = qMax(0.0, time - prior->path.end - chart::handOrderReturnDelaySeconds) * chart::handOrderDefaultReturnSpeed;
        return end + (home - end) * qMin(1.0, moved / distance);
    };
    const auto departure = [&](const PlayContact* prior, const PlayContact& target) {
        // Leave time to prepare a long reach, without floating towards the
        // next button for an entire slow beat.
        const auto destination = contactPosition(target.path, target.path.start);
        const auto origin = prior ? positionAtEnd(*prior) : home;
        const double reach = qMax(QLineF(origin, destination).length(), QLineF(home, destination).length());
        const double lead = physicalMotion_ ? qMin(approachSeconds, 0.16 + 0.14 * reach) : approachSeconds;
        const double start = qMax(target.path.start - lead, target.ready);
        return prior ? qMax(prior->path.end, start) : start;
    };

    if (!contacts.isEmpty()) {
        const auto priority = [](const auto* contact) {
            return contact->kind == PlayContactKind::Hold ? 0 : contact->kind == PlayContactKind::Trace ? 1 : 2;
        };
        std::stable_sort(contacts.begin(), contacts.end(), [&](const auto* a, const auto* b) {
            return priority(a) < priority(b);
        });
        const auto& anchor = *contacts.first();
        const auto* prior = priorAt(anchor.path.start);
        QPointF centre = contactPosition(anchor.path, second);
        const double smallPalm = qMax(0.015, palmRadius_ * 0.40);
        const bool twoTraces = std::count_if(contacts.cbegin(), contacts.cend(), [](const auto* contact) {
            return contact->kind == PlayContactKind::Trace;
        }) >= 2;
        double radius = adaptivePalm_ && (anchor.fingertip || anchor.sweep) ? smallPalm : palmRadius_;
        radius = qMax(radius, anchor.minimumRadius);
        bool shares = false;
        const bool touchChord = contacts.size() > 1
            && std::all_of(contacts.cbegin(), contacts.cend(), [](const auto* contact) { return !contact->touchPad.isEmpty(); });
        if (adaptivePalm_ && twoTraces && sharingCenter(contacts, second, FullReplayProfile::maximumPalmRadius, &centre)) {
            radius = FullReplayProfile::maximumPalmRadius;
            shares = true;
            // During a handoff, move towards the continuing trace before the
            // other one ends. Both points must stay within the same palm.
            if (contacts.size() == 2) {
                const auto* from = contacts.first();
                const auto* to = contacts.last();
                if (from->path.start > to->path.start) std::swap(from, to);
                const double overlap = from->path.end - to->path.start;
                if (overlap > epsilon && from->path.start < to->path.start - epsilon
                    && from->path.end < to->path.end - epsilon) {
                    const auto a = contactPosition(from->path, second);
                    const auto b = contactPosition(to->path, second);
                    const double distance = QLineF(a, b).length();
                    if (distance > epsilon) {
                        const double limit = qBound(0.5, radius / distance, 1.0);
                        const double progress = (second - to->path.start) / overlap;
                        centre = a + (b - a) * qBound(1.0 - limit, progress, limit);
                    }
                }
            }
        } else if (adaptivePalm_ && !twoTraces && !anchor.fingertip
            && anchor.kind == PlayContactKind::Trace && contacts.size() > 1
            && std::all_of(contacts.cbegin() + 1, contacts.cend(), [](const auto* hit) { return !hit->touchPad.isEmpty(); })) {
            shares = brushTouchPads(contacts, &centre, &radius);
        } else if (touchChord) {
            shares = touchChordCenter(contacts, anchor.kind == PlayContactKind::Hold,
                adaptivePalm_, &centre, &radius);
        } else {
            shares = sharingCenter(contacts, second, radius, &centre);
        }
        if (shares && sharedLanding && std::all_of(contacts.cbegin(), contacts.cend(), [&](const auto* member) {
                return member->kind == PlayContactKind::Hold && !member->touchPad.isEmpty()
                    && member->path.end > next->path.start;
            })) {
            // Both endpoints cover the held sensors. Interpolating the
            // centre at the larger radius keeps intermediate positions valid.
            const double lead = std::max({next->path.start - 0.065, next->ready, contacts.last()->path.start});
            const double progress = smoothStep((second - lead) / qMax(epsilon, next->path.start - lead));
            centre += (landing - centre) * progress;
            radius = qMax(radius, landingRadius);
        }
        bool late = false;
        if (physicalMotion_) {
            late = second + epsilon < anchor.ready;
        } else if (anchor.kind == PlayContactKind::Strike || second - anchor.path.start <= reachLookaheadSeconds
            || second < anchor.ready + pressSeconds) {
            // Keep the palm on the reachable portion of the movement while the
            // beat cue still identifies the requested position.
            const double start = departure(prior, anchor);
            const auto origin = rested(prior, start);
            const double allowed = maxMoveSpeed * qMax(0.0, second - start);
            const double distance = QLineF(origin, centre).length();
            late = second + epsilon < anchor.ready || distance > allowed + qMax(radius, 0.065);
            if (late && distance > epsilon) centre = origin + (centre - origin) * qMin(1.0, allowed / distance);
        }
        const bool blocked = !shares || late;
        if (motion) {
            motion->touching = !late;
            motion->blocked = blocked;
            motion->source = anchor.source;
            motion->kind = anchor.kind;
            motion->palmRadius = radius;
            motion->sweeping = anchor.kind == PlayContactKind::Strike && anchor.sweep;
            if (!late) for (const auto* contact : contacts) {
                if (!shares && contact != &anchor) continue;
                if (contact->button) motion->buttonLane = contact->channel;
                else motion->screen = true;
            }
        }
        if (blocked && cues) for (auto& cue : *cues) {
            if (handIndex(cue.hand) != hand || cue.timeToContact > epsilon) continue;
            const auto& demand = contacts_.at(cue.contactIndex);
            if (second >= demand.path.end) continue;
            if (late) cue.block = PlayBlock::TooFast;
            else if (!shares && &demand != &anchor
                && (demand.touchPad.isEmpty() || !coversTouchPad(demand, centre, radius))) cue.block = PlayBlock::Occupied;
        }
        return centre;
    }

    const auto* prior = priorAt(second);
    const auto depthAfter = [&](double time) {
        if (!prior) return idleDepth;
        const double z = prior->button ? playButtonDepth : 0.0;
        return std::lerp(z, idleDepth, smoothStep((time - prior->path.end) / 0.10));
    };
    if (motion) motion->freeDepth = depthAfter(second);
    if (!next) return rested(prior, second);
    const auto target = landing;
    const double start = departure(prior, *next);
    const auto origin = rested(prior, start);
    if (second < start) return rested(prior, second);
    const double duration = qMax(epsilon, next->path.start - start);
    const double t = qBound(0.0, (second - start) / duration, 1.0);
    if (prior && continuesSweep(*prior, *next)) {
        // Stay on the A ring between consecutive pads. A straight chord
        // clips the inner sensors and an airborne gap breaks the gesture.
        if (motion) {
            motion->sweeping = motion->touching = motion->screen = true;
            motion->source = t < 0.5 ? prior->source : next->source;
            motion->palmRadius = adaptivePalm_ ? qMax(0.015, palmRadius_ * 0.40) : palmRadius_;
            motion->freeDepth = 0.0;
        }
        const double angle = (prior->channel - 0.5 + t * next->sweepDirection) * std::numbers::pi / 4.0;
        return QPointF(std::sin(angle), -std::cos(angle)) * sweepRadius;
    }
    double eased = smoothStep(t);
    const double distance = QLineF(origin, target).length();
    if (!physicalMotion_) {
        if (distance > epsilon) eased = qMin(eased, maxMoveSpeed * (second - start) / distance);
        return origin + (target - origin) * eased;
    }
    // Rapid transfers need most of the available time at cruising speed.
    // Looser phrases retain a softer acceleration and deceleration.
    const double slack = smoothStep((duration - 0.045 - distance / 28.0) / 0.105);
    eased = std::lerp(t, eased, 0.15 + 0.85 * slack);
    const double arc = 4.0 * t * (1.0 - t);
    if (motion) {
        const double z = next->button ? playButtonDepth : 0.0;
        const double lift = qMin(0.13, duration * 0.90);
        motion->freeDepth = std::lerp(depthAfter(start), z, smoothStep(t)) + lift * arc;
    }
    QPointF point = origin + (target - origin) * eased;
    if (prior && start - prior->path.end < 0.04) {
        point += traceTangent(*prior, false, duration) * (t * (1.0 - t) * (1.0 - t) * slack);
        // On jacks and hand exchanges the released hand rebounds towards
        // its own side instead of sitting on the same button until impact.
        const double rebound = smoothStep((0.55 - distance) / 0.55) * qMin(0.13, 0.72 * duration);
        point += QPointF(hand == 0 ? -0.85 : 0.85, 0.42) * (rebound * arc);
    }
    point -= traceTangent(*next, true, duration) * (t * t * (1.0 - t) * slack);
    return point;
}

PlayContactFrame HandPlayContacts::sample(double second, bool withTrail) const
{
    PlayContactFrame frame;
    if (isEmpty() || !std::isfinite(second)) return frame;
    QSet<quint64> activeTracks;
    const auto trackKey = [](const PlayContact& contact) {
        return (quint64(quint32(contact.source)) << 32) | quint32(contact.part);
    };
    auto visible = cues_.intersecting(second, second);
    for (int index : visible) {
        const auto& contact = contacts_.at(index);
        if (contact.kind == PlayContactKind::Trace && second >= contact.path.start && second < contact.path.end)
            activeTracks.insert(trackKey(contact));
    }
    if (visible.size() > maximumFrameCues) {
        std::stable_sort(visible.begin(), visible.end(), [&](int a, int b) {
            const auto distance = [&](int index) {
                const auto& path = contacts_.at(index).path;
                return qMax(0.0, qMax(path.start - second, second - path.end));
            };
            return distance(a) < distance(b);
        });
    }
    for (int index : visible) {
        if (frame.cues.size() == maximumFrameCues) break;
        const auto& contact = contacts_.at(index);
        if (contact.kind == PlayContactKind::Trace && second >= contact.path.end) continue;
        if (contact.kind == PlayContactKind::Trace && second < contact.path.start && activeTracks.contains(trackKey(contact))) continue;
        if (contact.kind != PlayContactKind::Trace && second > contact.path.end + cueFade) continue;
        const double elapsed = second - contact.path.start;
        const double opacity = elapsed < 0.0 ? 1.0 + 0.6 * elapsed / cueLead
            : 1.0 - qBound(0.0, (second - contact.path.end) / cueFade, 1.0);
        frame.cues.append({contactPosition(contact.path, second < contact.path.start ? contact.path.start : qMin(second, contact.path.end)),
            contact.kind, contact.assignment, -elapsed, opacity, index, contact.source, contact.strikes});
        frame.cues.last().buttonLane = contact.button ? contact.channel : 0;
        if ((contact.abandoned || contact.travelLimited) && second >= contact.nominal - epsilon)
            frame.cues.last().block = PlayBlock::TooFast;
    }
    for (int hand = 0; hand < 2; ++hand) {
        auto& motion = frame.hands[hand];
        motion.contact = positionAt(hand, second, &motion, &frame.cues);
        if (!withTrail || tracks_[hand].starts.isEmpty()) continue;
        for (int i = 8; i >= 1; --i) motion.trail.append(positionAt(hand, second - i * 0.0125, nullptr, nullptr));
        motion.trail.append(motion.contact);
        const double ahead = motion.targetSecond - second;
        if (!motion.touching && ahead > 0.0 && ahead <= 0.24)
            for (int i = 1; i <= 6; ++i)
                motion.approach.append(positionAt(hand, second + ahead * i / 7.0, nullptr, nullptr));
    }
    return frame;
}

std::array<PlayHandMotion, 2> HandPlayContacts::handsAt(double second) const
{
    std::array<PlayHandMotion, 2> hands;
    for (int hand = 0; hand < 2; ++hand)
        hands[hand].contact = positionAt(hand, second, &hands[hand], nullptr);
    return hands;
}

QVector<double> HandPlayContacts::reviewTimes() const
{
    if (!movementTimes_.isEmpty()) return movementTimes_;
    QVector<QPair<double, double>> spans;
    QVector<double> times;
    for (const auto& contact : contacts_) {
        task::CancellationScope::checkpoint();
        if (handIndex(contact.assignment) < 0) continue;
        const double first = qMin(contact.path.start, qMax(contact.path.start - approachSeconds, contact.ready)) - 0.03;
        // Include the entire return to rest. Interpolating directly from
        // release to the next phrase makes the hand drift across long breaks.
        const auto home = chart::handOrderNaturalRestPoint(handIndex(contact.assignment)) + QPointF(0, restY_);
        const double last = contact.path.end + chart::handOrderReturnDelaySeconds
            + QLineF(positionAtEnd(contact), home).length() / chart::handOrderDefaultReturnSpeed + 0.04;
        spans.append({first, last});
        times.append(contact.path.start);
        if (contact.ready > contact.path.start && contact.ready < contact.path.end) times.append(contact.ready);
        times.append(qMax(contact.path.start, contact.path.end - 0.0001));
        times.append(contact.path.end);
    }
    std::sort(spans.begin(), spans.end());
    qsizetype merged = 0;
    for (const auto span : std::as_const(spans)) {
        if (merged > 0 && spans.at(merged - 1).second >= span.first)
            spans[merged - 1].second = qMax(spans.at(merged - 1).second, span.second);
        else spans[merged++] = span;
    }
    spans.resize(merged);
    double duration = 0.0;
    for (const auto& span : spans) duration += span.second - span.first;
    const double step = qMax(1.0 / 120.0, duration / 60000.0);
    for (const auto& span : spans) {
        const int count = qCeil((span.second - span.first) / step);
        for (int i = 0; i < count; ++i) times.append(span.first + i * step);
        times.append(span.second);
    }
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

} // namespace miacode::hand_order
