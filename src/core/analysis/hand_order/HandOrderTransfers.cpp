#include "core/analysis/hand_order/HandOrderPhrases.h"

#include "common/TaskCancellation.h"
#include "core/analysis/hand_order/BasicHandOrderActions.h"
#include "core/chart/transform/HandOrderScreenSplit.h"

#include <QLineF>
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace miacode::hand_order::phrases {
namespace {

constexpr double minimumContact = 1.0 / 30.0;

double cleanProgress(double value)
{
    // Remove only arithmetic drift at exact subdivisions of the motion.
    for (int n : {2, 3, 4, 6, 8, 12, 16}) {
        const double exact = std::round(n * value) / n;
        if (std::abs(value - exact) <= 1e-9) return exact;
    }
    return value;
}

// Walk both paths in chart time. An intersection in the drawing may be
// visited at two different beats. Conversely two opposite motions over
// the same line meet even though QLineF has no unique intersection.
QVector<double> meetings(const ContactAction& a, const ContactAction& b)
{
    const double duration = a.end - a.start;
    if (duration < 2 * minimumContact - timingTolerance) return {};
    const auto delta = [&](double t) { return contactPosition(a, t) - contactPosition(b, t); };
    auto times = a.times;
    times += b.times;
    std::sort(times.begin(), times.end());
    QVector<double> candidates;
    double start = a.start;
    auto prior = delta(start);
    for (const double time : std::as_const(times)) {
        task::CancellationScope::checkpoint();
        if (time <= start + timingTolerance) continue;
        const auto next = delta(time);
        const auto step = next - prior;
        const double distance2 = QPointF::dotProduct(step, step);
        if (distance2 > 1e-12) {
            const double k = -QPointF::dotProduct(prior, step) / distance2;
            if (k >= -timingTolerance && k <= 1 + timingTolerance) {
                const double at = std::lerp(start, time, qBound(0.0, k, 1.0));
                const auto gap = prior + step * k;
                if (QPointF::dotProduct(gap, gap) <= 0.075 * 0.075
                    && at - a.start >= minimumContact - timingTolerance
                    && a.end - at >= minimumContact - timingTolerance
                    && (candidates.isEmpty() || at - candidates.last() > timingTolerance))
                    candidates.append(at);
            }
        }
        start = time;
        prior = next;
    }
    QVector<double> result;
    for (int i = 0; i < candidates.size(); ++i) {
        const double at = candidates.at(i);
        const double from = i ? candidates.at(i - 1) : a.start;
        const double to = i + 1 < candidates.size() ? candidates.at(i + 1) : a.end;
        const double span = qMin(at - from, to - at);
        if (span < minimumContact - timingTolerance) continue;
        const double dt = qMin(span * 0.5, duration * 0.10);
        const auto before = delta(at - dt);
        const auto after = delta(at + dt);
        // A touch-and-return or a parallel approach keeps the same arms.
        if (QPointF::dotProduct(before, after) >= -0.012) continue;
        result.append(cleanProgress((at - a.start) / duration));
    }
    return result;
}

} // namespace

void planPairedSlides(Stroke& a, Stroke& b)
{
    if (a.note->type != "slide" || b.note->type != "slide" || !a.editable || !b.editable
        || std::abs(a.end - b.end) > timingTolerance
        || std::abs(a.start - b.start) > timingTolerance) return;
    ContactAction first, second;
    if (!buildSlideContactPath(*a.note, first) || !buildSlideContactPath(*b.note, second)) return;

    const double startGap = a.entry.x() - b.entry.x();
    const double endGap = a.exit.x() - b.exit.x();
    const double duration = a.end - a.start;
    // The editor preserves each branch's native crossing progress.
    // Require both arms to reach each exchange point together before
    // using that division. A screen split alone cannot establish this.
    QVector<HandOrderTrackStop> x, y;
    const bool common = chart_transform::splitPairedTracks(*a.note, *b.note, x, y);
    bool paired = common && x.size() == y.size() && x.size() > 1;
    for (int i = 1; paired && i < x.size(); ++i) {
        const double u = x.at(i).progress, v = y.at(i).progress;
        const double separation = std::min({u - x.at(i - 1).progress, v - y.at(i - 1).progress, 1 - u, 1 - v});
        const auto one = contactPosition(first, std::lerp(a.start, a.end, u));
        const auto two = contactPosition(second, std::lerp(b.start, b.end, v));
        paired = separation * duration >= minimumContact - timingTolerance
            && std::abs(u - v) * duration <= 0.04 && QLineF(one, two).length() < 0.12;
    }
    const bool fork = a.note->lane == b.note->lane;
    const bool reversed = startGap * endGap < -timingTolerance;
    if (fork && (!paired || x.first().hand == y.first().hand)) return;
    const auto crossing = reversed ? slideCrossingProgress(first, second) : std::nullopt;
    const auto stops = paired || crossing ? QVector<double>{} : meetings(first, second);
    if (paired && (fork || x.size() > 2 || reversed)) {
        for (int i = 1; i < x.size(); ++i) {
            a.exchanges.append(cleanProgress(x.at(i).progress));
            b.exchanges.append(cleanProgress(y.at(i).progress));
        }
    } else if (stops.size() > 1) {
        a.exchanges = b.exchanges = stops;
    } else if (reversed) {
        // Preserve distinct progress on two curves that enter the shared
        // sensor at slightly different instants.
        if (crossing) {
            const auto [u, v] = *crossing;
            if (std::abs(u - v) * duration > 0.075
                || std::min({u, 1 - u, v, 1 - v}) * duration < minimumContact - timingTolerance) return;
            a.exchanges.append(cleanProgress(u));
            b.exchanges.append(cleanProgress(v));
        } else if (!stops.isEmpty()) a.exchanges = b.exchanges = stops;
    }
    if (!a.crosses()) return;
    // Only the established two-path crossing influences entry hands.
    // Repeated meetings and forks are independent candidates. They must
    // preserve the chosen head sequence and pass the full replay.
    if (!crossing || a.exchanges.size() != 1) {
        // Avoid adding a switch just because two drawings meet.
        // Accumulate the horizontal reach saved during the exchanged
        // intervals. A brief graze within a palm width is inconclusive.
        const bool shared = a.note->lane == b.note->lane;
        const double orientation = shared
            ? (a.exchanges.size() % 2 ? -endGap : endGap) : startGap;
        double relief = 0;
        for (int k = 0; k < a.exchanges.size(); k += 2) {
            const double from = a.exchanges.at(k), to = a.exchanges.value(k + 1, 1.0);
            double gain = 0;
            for (double fraction : {0.2, 0.5, 0.8}) {
                const double at = std::lerp(a.start, a.end, std::lerp(from, to, fraction));
                const double dx = contactPosition(first, at).x() - contactPosition(second, at).x();
                gain += orientation < 0 ? dx : -dx;
            }
            relief += gain * (to - from) / 3;
        }
        // Repeated changes of side require multiple wrist reversals.
        // A single cut needs clear separation on the outgoing leg.
        const double minimumRelief = paired && a.exchanges.size() > 1 ? 0.05 : 0.13;
        if (std::abs(orientation) < 0.12 || relief < minimumRelief) {
            a.exchanges.clear();
            b.exchanges.clear();
        } else {
            a.relayCandidate = b.relayCandidate = true;
        }
        return;
    }
    std::swap(a.exit, b.exit);
    a.preferred = int(startGap > 0);
    b.preferred = 1 - a.preferred;
    a.preference = b.preference = 12.0;
}

namespace {

// One star can describe two paths with a common beginning. A second
// hand joins where the paths actually separate. Each branch uses its
// own movement durations, even when the two endings differ in length.
bool sharedEntry(Stroke& a, Stroke& b, int& left, int& right)
{
    const auto& x = *a.note;
    const auto& y = *b.note;
    if (left == right || left < 0 || right < 0 || x.type != "slide" || y.type != "slide"
        || !a.editable || !b.editable || a.crosses() || b.crosses()
        || x.sourceLine != y.sourceLine || x.sourceCol != y.sourceCol
        || x.slideBranchIndex != 0 || y.slideBranchIndex != 1
        || x.endLane == y.endLane || std::abs(a.start - b.start) > timingTolerance) return false;
    const int count = qMin(x.slideSegmentKeys.size(), y.slideSegmentKeys.size());
    int common = 0;
    while (common < count && x.slideSegmentKeys.at(common) == y.slideSegmentKeys.at(common)) ++common;
    if (!common || common == count || common >= x.slideSegmentShootSeconds.size()
        || common >= y.slideSegmentShootSeconds.size()) return false;
    const double first = x.slideSegmentShootSeconds.at(common);
    const double second = y.slideSegmentShootSeconds.at(common);
    if (std::abs(first - second) > 0.060 || qMin(first - a.start, second - b.start) < 0.065
        || qMin(a.end - first, b.end - second) < minimumContact) return false;
    const int leader = int(a.entry.x() > 0);
    // Hands end in spatial order even if the branches are written in
    // the opposite order. The hand nearest the stem leads both paths.
    const int firstExit = std::abs(a.exit.x() - b.exit.x()) > 0.1 ? int(a.exit.x() > b.exit.x()) : left;
    auto& join = leader == firstExit ? b : a;
    const double split = leader == firstExit ? second : first;
    join.exchanges = {(split - join.start) / (join.end - join.start)};
    left = right = leader;
    return true;
}

// The other actions stay fixed while pricing each section of a solo
// slide. Occupied hands cannot take the middle of a moving section.
double sectionCost(const Stroke& other, double from, double until, QPointF start, QPointF end)
{
    constexpr double blocked = 1e6;
    if (other.end < from - 0.20 || other.start > until + 0.20) return 0;
    double free, distance;
    if (other.end <= from + timingTolerance) {
        free = from - other.end;
        distance = QLineF(other.exit, start).length();
    } else if (other.start >= until - timingTolerance) {
        free = other.start - until;
        distance = QLineF(end, other.entry).length();
    } else return blocked;
    // A rim press and the corresponding starting sensor are within
    // the same reach. Moving to another button takes a lift as well.
    if (distance < 0.32) return 0;
    if ((other.hold || other.trace) && free < 0.015) return blocked;
    return qMax(0.0, distance - 0.24 - 13.0 * free) * 7.0;
}

bool soloRelay(QVector<Stroke>& strokes, const QVector<int>& hands, int i, int begin, int end)
{
    auto& s = strokes[i];
    const auto& note = *s.note;
    const double duration = s.end - s.start;
    if (s.earlyLanding || duration < 0.20 || note.slideBranchIndex != 0 || note.slideSegmentKeys.isEmpty()) return false;
    bool constrained = false;
    for (int j = begin; j < end; ++j) {
        if (i == j) continue;
        const auto& other = strokes.at(j);
        if (hands.at(j) < 0 && other.end >= s.start - timingTolerance
            && other.start <= s.end + timingTolerance) return false;
        if (other.trace && other.end > s.start + timingTolerance && other.start < s.end - timingTolerance)
            return false;
        if (other.hold && other.start < s.end && other.end > s.start) constrained = true;
        if (!other.trace && !other.touch && other.fixed >= 0 && hands.at(i) == hands.at(j)
            && other.start > s.start + timingTolerance && other.start <= s.end + timingTolerance)
            constrained = true;
    }
    const bool compound = note.slideSegmentShootSeconds.size() > 1;
    // An unbroken stroke is the stable default. A spare hand is
    // useful when it becomes available mid-gesture or when the path
    // makes several full-width reversals.
    const bool returning = note.slideSegmentShootSeconds.size() >= 4 && duration > 1.2;
    if (!constrained && !returning) return false;
    if (!compound && s.entry.x() * s.exit.x() >= 0.0) return false;
    ContactAction path;
    if (!buildSlideContactPath(note, path)) return false;
    QVector<double> times{s.start};
    if (compound) {
        for (const double at : note.slideSegmentShootSeconds)
            if (at > s.start + timingTolerance && at < s.end - timingTolerance) times.append(at);
    } else times.append((s.start + s.end) / 2);
    times.append(s.end);
    if (times.size() < 3 || qint64(times.size()) * (end - begin) > 8192) return false;

    struct Step { std::array<int, 2> parent; };
    QVector<Step> choices;
    const int owner = hands.at(i);
    std::array<double, 2> costs{0, 0};
    double original = 0;
    for (int part = 0; part + 1 < times.size(); ++part) {
        task::CancellationScope::checkpoint();
        const double from = times.at(part), until = times.at(part + 1);
        if (until - from < minimumContact) return false;
        const auto start = contactPosition(path, from);
        const auto finish = contactPosition(path, until);
        std::array<double, 2> local{0, 0};
        for (int j = begin; j < end; ++j) {
            if (j == i || hands.at(j) < 0) continue;
            if ((j - begin) % 256 == 0) task::CancellationScope::checkpoint();
            const auto& other = strokes.at(j);
            if (other.touch && other.note->onSlide) continue;
            local[hands.at(j)] += sectionCost(other, from, until, start, finish);
        }
        // On long returning strokes the far-side wrist can be ready at
        // the turn. Keep ordinary continuous arcs with their original hand.
        if (returning && std::abs(start.x()) > 0.55)
            local[int(start.x() < 0)] += 4.8;
        original += local[owner];
        Step step;
        const auto previous = costs;
        for (int hand : {0, 1}) {
            const double keep = previous[hand];
            const double change = previous[1 - hand] + 1.65;
            const bool swap = part > 0 && change < keep;
            step.parent[hand] = swap ? 1 - hand : hand;
            costs[hand] = (swap ? change : keep) + local[hand];
            if (!part && hand != owner) costs[hand] = 1e9;
        }
        choices.append(step);
    }
    int hand = costs[owner] <= costs[1 - owner] ? owner : 1 - owner;
    if (costs[hand] >= 1e6 || original - costs[hand] < 1.0) return false;
    QVector<double> exchanges;
    for (int part = int(choices.size()) - 1; part > 0; --part) {
        const int prior = choices.at(part).parent[hand];
        if (hand != prior) exchanges.append(compound ? (times.at(part) - s.start) / duration : 0.5);
        hand = prior;
    }
    if (exchanges.isEmpty()) return false;
    std::reverse(exchanges.begin(), exchanges.end());
    s.exchanges = exchanges;
    return true;
}

} // namespace

bool planRelays(QVector<Stroke>& strokes, QVector<int>& hands)
{
    int begin = 0;
    bool changed = false;
    for (int i = 0; i < strokes.size(); ++i) {
        task::CancellationScope::checkpoint();
        const auto& s = strokes.at(i);
        if (!s.editable || !s.trace || s.crosses() || s.note->type != "slide" || hands.at(i) < 0) continue;
        if (s.relayCandidate && i + 1 < strokes.size() && strokes.at(i + 1).relayCandidate) {
            if (hands.at(i + 1) >= 0 && hands.at(i) != hands.at(i + 1)) {
                const auto& peer = strokes.at(i + 1);
                if (s.note->lane == peer.note->lane && std::abs(s.exit.x() - peer.exit.x()) > 0.25) {
                    // The common star has no left/right ordering. Work
                    // back from the two exits through the exchanges.
                    hands[i] = int(s.exit.x() > peer.exit.x()) ^ int(s.exchanges.size() % 2);
                    hands[i + 1] = 1 - hands.at(i);
                }
                strokes[i].relayCandidate = strokes[i + 1].relayCandidate = false;
                changed = true;
            }
            ++i;
            continue;
        }
        if (i + 1 < strokes.size() && strokes.at(i + 1).trace
            && (i + 2 == strokes.size() || !strokes.at(i + 2).trace
                || strokes.at(i + 2).start > s.start + timingTolerance)
            && sharedEntry(strokes[i], strokes[i + 1], hands[i], hands[i + 1])) {
            changed = true;
            ++i;
            continue;
        }
        if (s.end - s.start < 0.20) continue;
        while (begin < i && strokes.at(begin).end < s.start - 0.20) ++begin;
        int end = i + 1;
        while (end < strokes.size() && strokes.at(end).start < s.end + 0.20) ++end;
        changed |= soloRelay(strokes, hands, i, begin, end);
    }
    return changed;
}

} // namespace miacode::hand_order::phrases
