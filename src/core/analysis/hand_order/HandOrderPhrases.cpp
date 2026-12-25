#include "core/analysis/hand_order/HandOrderPhrases.h"
#include "common/TaskCancellation.h"
#include "core/analysis/hand_order/BasicHandOrder.h"
#include "core/chart/model/HandOrderRhythm.h"
#include "core/chart/model/HandOrderSweepThreshold.h"
#include "core/chart/model/TouchPadAdjacency.h"
#include <QLineF>
#include <algorithm>
#include <cmath>
#include <utility>

namespace miacode::hand_order::phrases {
namespace {

// Only the ambiguous band between fast runs and relaxed taps depends on
// the chart. A high-level Expert can still contain the same fast patterns
// as a Master. The chart slot alone is weak evidence.
double interactionGap(const ChartDifficulty& difficulty)
{
    const double slotBias = difficulty.slot <= 4 ? -0.5 : difficulty.slot == 6 ? 0.5 : 0.0;
    const double grade = difficulty.level + (difficulty.plus ? 0.5 : 0.0) + slotBias;
    const double support = std::clamp((grade - 11.0) / 4.0, 0.0, 1.0);
    return std::lerp(chart::handOrderFastRepeatGapSeconds, 0.162, support);
}

struct PhrasePlan {
    QVector<Stroke>& strokes;
    const QVector<int>& heads;
    double sweepGap;
    double interactionLimit;
    struct Beat {
        double time;
        QVector<int> keys;
        bool occupied = false;
        int pairedTouch = -1;
    };
    QVector<Beat> beats;
    QVector<int> traces;
    QVector<bool> pairedArc;

    PhrasePlan(QVector<Stroke>& actions, const QVector<int>& headIndices, int threshold,
        const ChartDifficulty& difficulty)
        : strokes(actions), heads(headIndices), sweepGap(chart::handOrderSweepGapSeconds(threshold)),
          interactionLimit(interactionGap(difficulty)) {}

    int lane(int i) const { return strokes.at(i).note->lane; }

    void attach(int a, int b, bool alternate, double weight) {
        if (a < 0 || b < 0 || a == b) return;
        if (b < a) std::swap(a, b);
        auto& links = strokes[b].links;
        for (auto& link : links) {
            if (link.previous != a) continue;
            if (link.weight < weight) link = {a, alternate, weight};
            return;
        }
        links.append({a, alternate, weight});
    }

    void prefer(int index, int hand, double weight) {
        if (index < 0) return;
        auto& s = strokes[index];
        if (s.fixed >= 0 || s.preference >= weight) return;
        s.preferred = hand;
        s.preference = weight;
    }

    int nearHand(int index) const { return strokes.at(index).entry.x() < 0 ? 0 : 1; }

    // On one side the outside arm reaches over the inside arm.
    int chordHand(int a, int b) const {
        const auto& p = strokes.at(a).entry;
        const auto& q = strokes.at(b).entry;
        if (std::abs(p.x() - q.x()) > timingTolerance) return int(p.x() > q.x());
        return p.y() < q.y() ? nearHand(a) : 1 - nearHand(a);
    }

    int atLane(const Beat& beat, int key) const {
        for (int i : beat.keys) if (lane(i) == key) return i;
        return -1;
    }

    double gap(int i) const {
        return i <= 0 || i >= beats.size() ? 10.0 : beats.at(i).time - beats.at(i - 1).time;
    }

    bool single(int i) const {
        return i >= 0 && i < beats.size() && beats.at(i).keys.size() == 1
            && !strokes.at(beats.at(i).keys.first()).hold;
    }

    int key(int i) const { return beats.at(i).keys.first(); }

    bool freeTap(int i) const {
        return single(i) && !beats.at(i).occupied && strokes.at(key(i)).note->type == "tap";
    }

    bool consecutiveTaps(int i) const {
        return freeTap(i - 1) && freeTap(i) && key(i) == key(i - 1) + 1;
    }

    static bool similar(double a, double b) { return std::abs(a - b) < 0.012; }

    // Compare physical spacing first. A tempo change can preserve a
    // subdivision even when the gap changes. An empty slot still counts.
    bool samePulse(int first, int next) const {
        const double a = gap(first), b = gap(next);
        if (std::abs(a - b) <= 0.08 * qMin(a, b) + timingTolerance) return true;
        if (qMax(a, b) > qMin(a, b) * 1.25 + timingTolerance) return false;
        const double bpmA = strokes.at(key(first - 1)).note->tempoBpm;
        const double bpmB = strokes.at(key(next - 1)).note->tempoBpm;
        return bpmA > 0 && bpmB > 0 && std::abs(a * bpmA - b * bpmB) < 0.5;
    }

    static int step(int a, int b) {
        const int d = (b - a + 8) % 8;
        return d == 1 ? 1 : d == 7 ? -1 : 0;
    }

    int companion(int b, int origin) const {
        if (b < 0 || b >= beats.size() || beats.at(b).keys.size() != 2) return -1;
        const auto& pair = beats.at(b);
        if (lane(pair.keys.first()) == origin) return pair.keys.last();
        if (lane(pair.keys.last()) == origin) return pair.keys.first();
        return -1;
    }

    int atHead(int head) const {
        return int(std::lower_bound(beats.cbegin(), beats.cend(), strokes.at(head).start - timingTolerance,
            [](const Beat& b, double time) { return b.time < time; }) - beats.cbegin());
    }

    static bool sameLaunch(const Stroke& a, const Stroke& b) {
        return std::abs(a.start - b.start) < timingTolerance && a.note->lane == b.note->lane;
    }

    void indexContacts();
    void connectSweeps();
    void connectWalkingChords();
    void connectDoubleHits();
    void connectRolls();
    void connectTouchAxis();
    void connectSweepPairs();
    void anchorBalancedRuns();
    void connectInteractions();
    void connectSwing();
    void returnToSide();
    void connectEchoes();
    void connectRebounds();
    void connectStarTriplets();
    void connectHoldRelays();
    void connectLaunches();
};

void PhrasePlan::indexContacts()
{
    double occupiedUntil = -1e9;
    for (int i = 0; i < strokes.size(); ++i) {
        task::CancellationScope::checkpoint();
        const auto& s = strokes.at(i);
        if (s.trace || s.touch || s.hold) {
            occupiedUntil = qMax(occupiedUntil, s.end);
            if (!beats.isEmpty() && std::abs(beats.last().time - s.start) <= timingTolerance) {
                auto& beat = beats.last();
                if (s.touch && !s.hold && !s.note->onSlide && !beat.occupied && beat.keys.size() == 1
                    && strokes.at(beat.keys.first()).note->type == "tap"
                    && (i + 1 == strokes.size() || strokes.at(i + 1).start > s.start + timingTolerance))
                    beat.pairedTouch = i;
                beat.occupied = true;
            }
        }
        if (s.trace) {
            if (s.sector < 0 && std::abs(s.start - s.note->slideTraceSecond) < timingTolerance)
                traces.append(i);
        } else if (!s.touch) {
            if (beats.isEmpty() || s.start - beats.last().time > timingTolerance)
                beats.append(Beat{s.start, {}, occupiedUntil >= s.start - timingTolerance});
            beats.last().keys.append(i);
        }
    }
    for (int i = 0; i < beats.size(); ++i)
        if (freeTap(i)) strokes[key(i)].freeTap = true;
}

void PhrasePlan::connectSweeps()
{
    // Full turns include the returning button. For a sweep with a
    // manual anchor, do not let a vote at every pad undo its entry.
    for (int i = 0; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        const double dt = gap(i + 1);
        if (!consecutiveTaps(i + 1) || dt < 0.025 - timingTolerance
            || dt > chart::handOrderMaximumInteractionGapSeconds + timingTolerance
            || gap(i) < 1.5 * dt - timingTolerance) continue;
        const int direction = step(lane(key(i)), lane(key(i + 1)));
        if (!direction) continue;
        int end = i + 1;
        bool fast = dt <= sweepGap + timingTolerance;
        bool anchored = strokes.at(key(i)).fixed >= 0 || strokes.at(key(end)).fixed >= 0;
        while (consecutiveTaps(end + 1) && samePulse(i + 1, end + 1)
            && step(lane(key(end)), lane(key(end + 1))) == direction) {
            ++end;
            fast &= gap(end) <= sweepGap + timingTolerance;
            anchored |= strokes.at(key(end)).fixed >= 0;
        }
        const bool turn = end - i >= 8 && lane(key(end)) == lane(key(i));
        if ((turn || (fast && anchored && end - i >= 2)) && gap(end + 1) >= 1.5 * dt - timingTolerance) {
            if (!anchored) prefer(key(i), nearHand(key(i)), 12.0);
            for (int n = i; n <= end; ++n) {
                auto& hit = strokes[key(n)];
                hit.sweep = true;
                if (anchored) {
                    hit.followsSweepEntry = true;
                    hit.preferred = -1;
                    hit.preference = 0.0;
                }
                if (n > i) attach(key(n - 1), key(n), false, 36.0);
            }
        }
        i = end - 1;
    }

    // Follow both rails of a rotating chord through the 8/1 and 4/5 seams.
    // At the final beat the hands may be on the opposite sides of the ring.
    for (int i = 0; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (beats.at(i).keys.size() != 2 || gap(i + 1) > sweepGap + timingTolerance) continue;
        for (int direction : {-1, 1}) {
            int j = i;
            while (j + 1 < beats.size() && beats.at(j + 1).keys.size() == 2
                && gap(j + 1) <= sweepGap + timingTolerance && similar(gap(j + 1), gap(i + 1))) {
                bool matched = true;
                for (int a : beats.at(j).keys)
                    matched &= !strokes.at(a).hold && atLane(beats.at(j + 1), (lane(a) + direction + 7) % 8 + 1) >= 0;
                if (!matched) break;
                ++j;
            }
            if (j < i + 2) continue;
            for (int k = i; k < j; ++k) {
                for (int a : beats.at(k).keys) {
                    const int b = atLane(beats.at(k + 1), (lane(a) + direction + 7) % 8 + 1);
                    attach(a, b, false, 65.0);
                    strokes[a].sweep = strokes[b].sweep = true;
                    if (k == i) prefer(a, nearHand(a), 12.0);
                    strokes[b].rail = true;
                }
            }
            i = j - 1;
            break;
        }
    }

    // A sweep can begin or end on just one member of a simultaneous pair.
    // Three intervening adjacent strikes establish the direction independently.
    for (int i = 1; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (!single(i) || !single(i + 1) || !single(i + 2)
            || gap(i + 1) > sweepGap + timingTolerance || gap(i + 2) > sweepGap + timingTolerance) continue;
        const int a = key(i), b = key(i + 1), c = key(i + 2);
        const int d = step(lane(a), lane(b));
        if (!d || d != step(lane(b), lane(c))) continue;
        for (int side : {-1, 1}) {
            const int outside = side < 0 ? i - 1 : i + 3;
            if (outside >= beats.size() || beats.at(outside).keys.size() != 2
                || !similar(gap(side < 0 ? i : outside), gap(i + 1))) continue;
            const int anchor = side < 0 ? a : c;
            const int other = atLane(beats.at(outside), (lane(anchor) + side * d + 7) % 8 + 1);
            if (other < 0 || strokes.at(other).hold) continue;
            attach(anchor, other, false, 36.0);
            strokes[other].sweep = true;
            if (side > 0) {
                strokes[other].rail = true;
                const auto& landing = beats.at(outside).keys;
                const int freeKey = landing[0] == other ? landing[1] : landing[0];
                const double separation = strokes.at(other).entry.x() - strokes.at(freeKey).entry.x();
                if (!strokes.at(freeKey).sweep && std::abs(separation) > 1.0)
                    prefer(other, int(separation > 0), 14.0);
            }
        }
    }
}

void PhrasePlan::connectWalkingChords()
{
    // Two adjacent keys can walk around the rim one position per beat.
    // At a moderate pace there is time to lift and reset at the side.
    // Fast twin sweeps have continuous rails and must not be re-gripped.
    const auto adjacent = [&](int n) {
        if (n >= beats.size() || beats.at(n).occupied) return false;
        const auto& keys = beats.at(n).keys;
        return keys.size() == 2 && step(lane(keys.first()), lane(keys.last()))
            && std::all_of(keys.cbegin(), keys.cend(), [&](int k) {
                return strokes.at(k).note->type == "tap" && !strokes.at(k).rail;
            });
    };
    for (int i = 0; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (!adjacent(i)) continue;
        int j = i;
        int direction = 0, steps = 0;
        while (adjacent(j + 1) && gap(j + 1) > qMax(sweepGap, 0.12) + timingTolerance
            && gap(j + 1) <= chart::handOrderMaximumInteractionGapSeconds + timingTolerance
            && samePulse(i + 1, j + 1)) {
            const auto& current = beats.at(j);
            const auto& next = beats.at(j + 1);
            const int a = lane(current.keys.first()), b = lane(current.keys.last());
            const bool keepsA = atLane(next, a) >= 0, keepsB = atLane(next, b) >= 0;
            if (!keepsA && !keepsB) break;
            if (keepsA != keepsB) {
                const int move = keepsB ? step(a, b) : step(b, a);
                if (direction && direction != move) break;
                direction = move;
                ++steps;
            }
            ++j;
        }
        if (steps >= 2) {
            for (int k = i; k <= j; ++k) {
                const auto& pair = beats.at(k).keys;
                const int outside = chordHand(pair.first(), pair.last());
                prefer(pair.first(), outside, 14.0);
                prefer(pair.last(), 1 - outside, 14.0);
            }
        }
        i = qMax(i, j - 1);
    }
}

void PhrasePlan::connectDoubleHits()
{
    // A short isolated AAB is a two-hit jack with the free hand already
    // waiting on B. Do not extend that rule into a longer jack or sweep.
    for (int i = 0; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        const double interval = gap(i + 1);
        if (!single(i) || !single(i + 1) || !single(i + 2) || interval < 0.063 || interval > 0.13
            || !similar(interval, gap(i + 2)) || gap(i) < 1.48 * interval || gap(i + 3) < 1.48 * interval) continue;
        const int a = key(i), b = key(i + 1), c = key(i + 2);
        if (lane(a) != lane(b) || lane(b) == lane(c)) continue;
        attach(a, b, false, 35.0);
        attach(b, c, true, 45.0);
        const double dx = strokes.at(a).entry.x() - strokes.at(c).entry.x();
        prefer(a, std::abs(dx) > 0.01 ? int(dx > 0) : nearHand(a), 14.0);
    }

    // Alternating doubles are played as two-note units. The unused hand
    // can travel to the next lane during both strikes. End at the first
    // missing pair, even when the following trill has the same spacing.
    for (int i = 0; i + 5 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        const double dt = gap(i + 1);
        if (dt < 0.065 || dt > 0.13 || !single(i)
            || (single(i - 1) && lane(key(i - 1)) == lane(key(i)) && similar(gap(i), dt))) continue;
        int end = i;
        while (single(end) && single(end + 1) && similar(gap(end + 1), dt)
            && lane(key(end)) == lane(key(end + 1))) {
            if (end > i && (!similar(gap(end), dt) || lane(key(end)) == lane(key(end - 1)))) break;
            if (single(end + 2) && similar(gap(end + 2), dt) && lane(key(end)) == lane(key(end + 2))) break;
            end += 2;
        }
        if (end - i < 6) continue;
        for (int k = i; k < end; k += 2) {
            attach(key(k), key(k + 1), false, 32.0);
            if (k > i) attach(key(k - 1), key(k), true, 32.0);
        }
        prefer(key(i), nearHand(key(i)), 14.0);
        i = end - 1;
    }

    // Two isolated off-beat singles leave time to set both hands.
    for (int i = 0; i + 1 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        const double dt = gap(i + 1);
        // End at the same boundary as the rapid-strike cost. A hold
        // releasing on the first hit may free a hand for the second.
        if (!single(i) || !single(i + 1) || dt < 0.06 - timingTolerance || dt >= 0.12 - timingTolerance
            || gap(i) < 1.5 * dt || gap(i + 2) < 1.5 * dt) continue;
        const int a = key(i), b = key(i + 1);
        if (lane(a) != lane(b)) attach(a, b, true, 16.0);
    }
}

void PhrasePlan::connectRolls()
{
    // Three or more rapid contacts at one button are a roll. An isolated
    // double remains a rebound. A held hand always wins over this soft link.
    for (int i = 0; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (!freeTap(i) || gap(i + 1) < 0.035 || gap(i + 1) > interactionLimit + timingTolerance) continue;
        int j = i;
        while (consecutiveTaps(j + 1) && lane(key(i)) == lane(key(j + 1))
            && gap(j + 1) <= interactionLimit + timingTolerance && samePulse(i + 1, j + 1)) ++j;
        if (j - i < 2) continue;
        const bool sustained = j - i >= 4;
        const bool isolated = qMin(gap(i), gap(j + 1)) > 1.5 * gap(i + 1);
        const bool rapid = gap(i + 1) <= chart::handOrderFastRepeatGapSeconds + timingTolerance;
        if ((rapid && isolated) || (sustained && (isolated || rapid))) {
            for (int n = i + 1; n <= j; ++n) attach(key(n - 1), key(n), true, 32.0);
            if (gap(i) > 1.5 * gap(i + 1)) prefer(key(i), nearHand(key(i)), 8.0);
        }
        i = j;
    }
}

// A steady outer button can keep the pulse while the other hand travels
// through several inner pads. Do not split a chord or steal slide touches.
void PhrasePlan::connectTouchAxis()
{
    // A repeated outside tap and a moving Touch can also arrive together.
    // Only continue through a single ring with a clear direction. A held
    // key, another contact or a change of direction ends the gesture.
    for (int i = 0; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (beats.at(i).pairedTouch < 0) continue;
        int end = i, direction = 0;
        while (end + 1 < beats.size() && beats.at(end + 1).pairedTouch >= 0
            && key(end + 1) == beats.at(end).pairedTouch + 1
            && lane(key(end + 1)) == lane(key(i)) && gap(end + 1) >= 0.05 - timingTolerance
            && gap(end + 1) <= 0.25 + timingTolerance && samePulse(i + 1, end + 1)) {
            const auto& a = strokes.at(beats.at(end).pairedTouch).note->touchPad;
            const auto& b = strokes.at(beats.at(end + 1).pairedTouch).note->touchPad;
            if (a.size() != 2 || b.size() != 2 || chart::touchPadRingIndex(a) != chart::touchPadRingIndex(b)) break;
            const int move = step(a.at(1).digitValue(), b.at(1).digitValue());
            if (!move || (direction && move != direction)) break;
            direction = move;
            ++end;
        }
        if (end - i < 2) continue;
        prefer(key(i), nearHand(key(i)), 8.0);
        for (int j = i; j <= end; ++j) {
            const int pad = beats.at(j).pairedTouch;
            attach(key(j), pad, true, 24.0);
            if (j > i) attach(key(j - 1), key(j), false, 24.0);
            strokes[pad].rail = true;
            for (int at : {key(j), pad}) {
                if (at == key(i)) continue;
                strokes[at].followsSweepEntry = true;
                strokes[at].preferred = -1;
                strokes[at].preference = 0.0;
            }
        }
        i = end;
    }

    for (int i = 0; i + 4 < strokes.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (!strokes.at(i).freeTap || !strokes.at(i + 1).touch) continue;
        const double dt = strokes.at(i + 1).start - strokes.at(i).start;
        if (dt < 0.035 || dt > interactionLimit + timingTolerance) continue;
        int end = i;
        while (end + 1 < strokes.size()) {
            const auto& next = strokes.at(end + 1);
            const bool sensor = (end - i) % 2 == 0;
            if (sensor ? !next.touch || next.hold || next.note->onSlide || next.chord
                       : !next.freeTap || lane(end + 1) != lane(i)) break;
            if (std::abs(next.start - strokes.at(end).start - dt) > dt * 0.08 + timingTolerance) break;
            ++end;
        }
        if (end - i < 4) continue;
        for (int j = i + 1; j <= end; ++j) attach(j - 1, j, true, 16.0);
        prefer(i, nearHand(i), 8.0);
        i = end;
    }
}

// A balanced moving trill has no net left/right bias. Anchor a fresh
// entry on the near hand, never a suffix inside an occupied phrase.
void PhrasePlan::anchorBalancedRuns()
{
    for (int i = 0; i + 3 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        const double dt = gap(i + 1);
        if (!freeTap(i) || gap(i) <= 1.5 * dt || dt < 0.035
            || dt > chart::handOrderMaximumInteractionGapSeconds + timingTolerance) continue;
        int j = i;
        double balance = strokes.at(key(i)).entry.x();
        while (consecutiveTaps(j + 1) && samePulse(i + 1, j + 1)
            && lane(key(j)) != lane(key(j + 1))) {
            ++j;
            balance += ((j - i) % 2 ? -1 : 1) * strokes.at(key(j)).entry.x();
        }
        if (j - i >= 3 && std::abs(balance) < 0.01 && gap(j + 1) > 1.5 * dt
            && (!strokes.at(key(i)).sweep || !step(lane(key(i)), lane(key(i + 1)))))
            prefer(key(i), nearHand(key(i)), 9.0);
        i = j;
    }
}

void PhrasePlan::connectInteractions()
{
    // Price a whole run of regularly spaced strikes as one alternating
    // motion. Re-evaluate the starting hand after an actual rhythmic break.
    for (int i = 0; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (!single(i)) continue;
        const double interval = gap(i + 1);
        if (interval < 0.035 || interval > interactionLimit + timingTolerance) continue;
        const bool fast = interval <= chart::handOrderFastRepeatGapSeconds + timingTolerance;
        if (!fast && !freeTap(i)) continue;
        int j = i;
        while (single(j + 1) && gap(j + 1) <= interactionLimit + timingTolerance && samePulse(i + 1, j + 1)
            && lane(key(j + 1)) != lane(key(j))
            && ((fast && gap(j + 1) <= chart::handOrderFastRepeatGapSeconds + timingTolerance)
                || consecutiveTaps(j + 1))) ++j;
        if (j - i < 2) continue;
        bool twoLanes = true;
        for (int k = i + 2; k <= j; ++k) twoLanes &= lane(key(k)) == lane(key(k - 2));
        int lastSweep = -1;
        for (int k = i + 2; k <= j; ++k) {
            const auto d = step(lane(key(k - 2)), lane(key(k - 1)));
            if (d && d == step(lane(key(k - 1)), lane(key(k)))) lastSweep = k - 2;
        }
        if (lastSweep < 0 && (twoLanes || j - i >= (fast ? 3 : 4))) {
            const double strength = fast ? 36.0 : 14.0;
            for (int k = i + 1; k <= j; ++k) attach(key(k - 1), key(k), true, strength);
            const double dx = strokes.at(key(i)).entry.x() - strokes.at(key(i + 1)).entry.x();
            const bool axisEntry = j - i >= 3 && lane(key(i)) == lane(key(i + 2))
                && lane(key(i + 1)) == lane(key(i + 3));
            const bool leadsSweep = single(j + 1) && lane(key(j)) == lane(key(j + 1))
                && strokes.at(key(j + 1)).sweep;
            if (!leadsSweep && (twoLanes || axisEntry) && std::abs(dx) > 0.01)
                prefer(key(i), int(dx > 0), std::abs(dx) > 1.0 ? 24.0 : 12.0);
            i = j;
        } else if (lastSweep >= 0 && j - i >= 4) {
            // An axis can sit inside three adjacent keys. In ABACA the
            // middle BAC is not a sweep; A keeps the pulse on one hand.
            for (int k = i; k + 4 <= j; ++k) {
                // A trill that exits to its neighboring key finishes on
                // the moving hand. Only two keys form its outgoing sweep.
                if (k + 4 == j && lane(key(k)) == lane(key(k + 2))
                    && lane(key(k + 1)) == lane(key(k + 3)) && lane(key(k)) != lane(key(j))
                    && step(lane(key(k + 2)), lane(key(k + 3))) != 0
                    && step(lane(key(k + 2)), lane(key(k + 3))) == step(lane(key(k + 3)), lane(key(j)))) {
                    for (int n = k + 1; n < j; ++n) attach(key(n - 1), key(n), true, 48.0);
                    attach(key(j - 1), key(j), false, 25.0);
                    if (k <= lastSweep) prefer(key(k), nearHand(key(k)), 12.0);
                    continue;
                }
                if (lane(key(k)) != lane(key(k + 2)) || lane(key(k)) != lane(key(k + 4))) continue;
                if (lane(key(k + 1)) == lane(key(k + 3))) continue;
                for (int n = k + 1; n <= k + 4; ++n) attach(key(n - 1), key(n), true, 48.0);
                if (k <= lastSweep) prefer(key(k), nearHand(key(k)), 12.0);
            }
            // The suffix after the final sweep can start a new
            // interaction. Avoid rescanning every prefix of a long roll.
            i = lastSweep;
        }
    }
}

void PhrasePlan::connectSweepPairs()
{
    // At very short spacing a hand cannot cross the diameter between
    // two strikes. Look for repeated, alternating two-key brushes.
    for (int i = 0; i + 5 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        const double dt = gap(i + 1);
        if (dt < 0.025 || dt > qMin(0.060, sweepGap) + timingTolerance) continue;
        int end = i;
        while (consecutiveTaps(end + 1) && samePulse(i + 1, end + 1)
            && step(lane(key(end)), lane(key(end + 1)))
            && nearHand(key(end)) == nearHand(key(end + 1))) {
            if (end > i && (!consecutiveTaps(end) || !samePulse(i + 1, end)
                || nearHand(key(end)) == nearHand(key(end - 1))
                || QLineF(strokes.at(key(end - 1)).entry, strokes.at(key(end)).entry).length() < 1.25)) break;
            end += 2;
        }
        if (end - i < 6) continue;
        for (int n = i; n < end; n += 2) {
            attach(key(n), key(n + 1), false, 48.0);
            if (n > i) attach(key(n - 1), key(n), true, 48.0);
            strokes[key(n)].sweep = strokes[key(n + 1)].sweep = true;
        }
        prefer(key(i), nearHand(key(i)), 14.0);
        i = end - 1;
    }
}

void PhrasePlan::connectSwing()
{
    // In a swung stream a neighboring triplet can have an interval
    // longer than a fast sixteenth. Recognize an actual two-lane reach
    // by the direction reversal, not by the Simai subdivision token.
    for (int i = 0; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (!single(i) || !single(i + 1) || !single(i + 2)) continue;
        const int a = key(i), b = key(i + 1), c = key(i + 2);
        const double dt = gap(i + 1);
        if (dt < 0.075 || dt > 0.165 || dt * strokes.at(a).note->tempoBpm > 22.0
            || !similar(dt, gap(i + 2)) || gap(i) < dt * 1.45 || strokes.at(a).sweep) continue;
        const int d = step(lane(a), lane(b));
        if (!d || step(lane(a), lane(c)) != -d) continue;
        const double dx = strokes.at(a).entry.x() - strokes.at(b).entry.x();
        if (std::abs(dx) < 0.01) continue;
        prefer(a, int(dx > 0), 10.0);
        attach(a, b, true, 16.0);
        attach(b, c, true, 16.0);
        // A second triangle can begin on the repeated vertex.
        if (single(i + 3) && single(i + 4) && single(i + 5) && single(i + 6)
            && similar(dt, gap(i + 3)) && similar(dt, gap(i + 4))
            && similar(dt, gap(i + 5)) && similar(dt, gap(i + 6))
            && lane(key(i + 3)) == lane(key(i + 4))
            && step(lane(key(i + 4)), lane(key(i + 5))) == -d
            && step(lane(key(i + 4)), lane(key(i + 6))) == d) {
            attach(c, key(i + 3), true, 16.0);
            attach(key(i + 3), key(i + 4), false, 20.0);
            attach(key(i + 4), key(i + 5), true, 16.0);
            attach(key(i + 5), key(i + 6), true, 16.0);
        }
    }
}

void PhrasePlan::returnToSide()
{
    // Repeated isolated taps release the role of a preceding chord.
    // Keep steady eighth-note lines on their own side when both hands
    // have had time to return. Occupied hands are still checked by search.
    double release = -1e9;
    int played = 0;
    for (int i = 0; i < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        const auto& group = beats.at(i);
        while (played < strokes.size() && strokes.at(played).start <= group.time + timingTolerance) {
            const auto& stroke = strokes.at(played++);
            if (stroke.hold || stroke.trace) release = qMax(release, stroke.end);
        }
        if (release + 0.12 > group.time + timingTolerance || !single(i)) continue;
        const int a = key(i);
        if (strokes.at(a).note->type != "tap" || strokes.at(a).sweep) continue;
        const double dt = qMin(gap(i), gap(i + 1));
        if (dt >= 0.235 - timingTolerance) prefer(a, nearHand(a), 4.0);
        else if (dt >= 0.16 - timingTolerance && !strokes.at(a).chord && strokes.at(a).links.isEmpty())
            prefer(a, nearHand(a), 2.5);
    }
}

void PhrasePlan::connectEchoes()
{
    // Repeated stars at two alternating origins can form two independent
    // rows. At each launch the next star and its off-beat tap belong to the
    // free hand. Require repetition before propagating this relationship.
    const auto echo = [&](int t) {
        const auto& trace = strokes.at(traces.at(t));
        const int h = heads.at(trace.note->parseOrder);
        if (h < 0 || trace.crosses() || strokes.at(h).chord || trace.note->type != "slide") return -1;
        const double wait = trace.start - strokes.at(h).start;
        if (wait <= 0.0 || trace.end > trace.start + wait + timingTolerance) return -1;
        const int next = int(std::upper_bound(beats.cbegin(), beats.cend(), strokes.at(h).start + timingTolerance,
            [](double time, const Beat& b) { return time < b.time; }) - beats.cbegin());
        if (!single(next) || strokes.at(key(next)).note->type != "tap") return -1;
        if (!similar(beats.at(next).time, trace.start - wait * 0.5) || !step(lane(h), lane(key(next)))) return -1;
        if (next + 1 < beats.size() && beats.at(next + 1).time < trace.start - timingTolerance) return -1;
        return key(next);
    };
    for (int i = 0; i + 2 < traces.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (echo(i) < 0) continue;
        int end = i;
        while (end + 1 < traces.size() && echo(end + 1) >= 0) {
            const auto& a = strokes.at(traces.at(end));
            const auto& b = strokes.at(traces.at(end + 1));
            if (!similar(a.start, b.note->second) || a.note->lane == b.note->lane
                || a.note->endLane == b.note->lane || a.entry.x() * b.entry.x() >= 0.0) break;
            if (end > i && b.note->lane != lane(traces.at(end - 1))) break;
            ++end;
        }
        if (end - i < 2) continue;
        for (int t = i; t <= end; ++t) {
            const int body = traces.at(t);
            const int h = heads.at(strokes.at(body).note->parseOrder);
            prefer(h, nearHand(h), 12.0);
            attach(h, body, false, 26.0);
            attach(h, echo(t), false, 22.0);
            if (t > i) attach(traces.at(t - 1), body, true, 32.0);
        }
        i = end;
    }
}

void PhrasePlan::connectRebounds()
{
    // On a slow sequence of alternating short arcs the repeated note
    // between stars is a rebound, not the launch of the next stroke.
    // A new hand can strike the incoming star while the old one traces.
    QVector<int> rebounds(traces.size(), -1);
    pairedArc.fill(false, traces.size());
    for (int i = 0; i < traces.size(); ++i) {
        task::CancellationScope::checkpoint();
        const auto& s = strokes.at(traces.at(i));
        const int h = heads.value(s.note->parseOrder, -1);
        if (h < 0 || s.crosses() || strokes.at(h).chord || s.note->type != "slide"
            || s.note->slideBranchIndex || s.note->slideSegmentKeys.size() != 1) continue;
        const double wait = s.start - strokes.at(h).start;
        if (wait < 0.36 || !similar((s.end - s.start) * 2, wait)) continue;
        const auto next = std::upper_bound(beats.cbegin(), beats.cend(), strokes.at(h).start + timingTolerance,
            [](double time, const Beat& b) { return time < b.time; });
        if (next == beats.cend() || next->keys.size() != 1 || !similar(next->time, s.start - wait * 0.5)) continue;
        const int tap = next->keys.first();
        if (lane(tap) == lane(h) && strokes.at(tap).note->type == "tap") rebounds[i] = tap;
    }
    for (int i = 0; i + 2 < traces.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (rebounds.at(i) < 0) continue;
        int j = i;
        int repeatedOrigins = 0;
        while (j + 1 < traces.size() && rebounds.at(j + 1) >= 0) {
            const auto& a = strokes.at(traces.at(j));
            const auto& b = strokes.at(traces.at(j + 1));
            if (!similar(a.start, b.note->second) || !similar(a.end - a.start, b.end - b.start)) break;
            if (a.note->lane == b.note->lane && a.note->endLane != b.note->endLane) ++repeatedOrigins;
            ++j;
        }
        if (j - i < 2 || !repeatedOrigins) continue;
        // If each arc turns the opposite way, let the tracing hand follow
        // that motion instead of making the wrist reverse on each beat.
        const auto direction = [&](int index) {
            const auto& track = strokes.at(traces.at(index)).note->slideDisplayKey;
            return track.contains('>') ? 1 : track.contains('<') ? -1 : 0;
        };
        bool turns = direction(i) != 0;
        for (int t = i + 1; turns && t <= j; ++t) turns = direction(t) == -direction(t - 1);
        for (int t = i; t <= j; ++t) {
            const int trace = traces.at(t);
            const int h = heads.at(strokes.at(trace).note->parseOrder);
            pairedArc[t] = true;
            attach(h, rebounds.at(t), false, 32.0);
            if (turns) prefer(trace, int(direction(t) > 0), 16.0);
            if (t == i) prefer(h, nearHand(h), 16.0);
            else attach(h, trace, false, 30.0);
            if (t > i) attach(traces.at(t - 1), trace, true, 48.0);
        }
        i = j;
    }
}

void PhrasePlan::connectStarTriplets()
{
    // For a tap-star-tap rebound, keep the striker on the same button.
    // When a previous slide reaches its far end on the opening tap,
    // plan the rebound before choosing a hand for that previous trace.
    QVector<int> traceForHead(strokes.size(), -1);
    for (int t : std::as_const(traces)) {
        const int h = heads.at(strokes.at(t).note->parseOrder);
        if (h >= 0) traceForHead[h] = t;
    }
    int active = 0;
    for (int i = 1; i + 1 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (!single(i - 1) || !single(i) || !single(i + 1)) continue;
        const int first = key(i - 1), middle = key(i), last = key(i + 1);
        const double dt = gap(i);
        if (dt < 0.13 || dt > 0.36 || !similar(dt, gap(i + 1))
            || gap(i - 1) < dt * 1.5 || gap(i + 2) < dt * 1.5) continue;
        const int a = traceForHead.at(first), b = traceForHead.at(middle), c = traceForHead.at(last);
        while (active < traces.size() && strokes.at(traces.at(active)).start < strokes.at(first).start) ++active;
        const int prior = active ? traces.at(active - 1) : -1;
        const bool arriving = prior >= 0 && !strokes.at(prior).crosses()
            && similar(strokes.at(prior).end, strokes.at(first).start)
            && QLineF(strokes.at(prior).exit, strokes.at(first).entry).length() > 1.2;
        if (a >= 0 && c >= 0 && strokes.at(middle).note->type == "tap" && lane(first) == lane(middle)
            && similar(strokes.at(a).end, strokes.at(c).start)
            && strokes.at(a).start > strokes.at(last).start + timingTolerance
            && !strokes.at(a).crosses() && !strokes.at(c).crosses()) {
            // A star, its rebound, then a new star. The hands have
            // already played both heads before either trajectory starts.
            attach(first, middle, false, 25.0);
            if (lane(last) == lane(first)) {
                // The hand returning from a remote tail cannot hit the
                // first key, but has a full wait to take the first path.
                if (arriving) {
                    attach(prior, first, true, 28.0);
                    prefer(a, nearHand(a), 18.0);
                } else {
                    prefer(first, nearHand(first), 18.0);
                    attach(first, a, false, 20.0);
                }
                attach(middle, last, false, 22.0);
                attach(a, c, true, 30.0);
            } else if (nearHand(first) == nearHand(last)) {
                // Keep the hand on its side for all three taps. The
                // spare hand can trace the first of two unconnected paths.
                attach(middle, last, false, 20.0);
                prefer(first, nearHand(first), 16.0);
                attach(a, c, true, 30.0);
                attach(last, c, false, 16.0);
            } else {
                attach(first, a, false, 15.0);
                attach(middle, last, true, 25.0);
                if (similar(strokes.at(a).end - strokes.at(a).start, strokes.at(c).end - strokes.at(c).start))
                    attach(last, c, false, 24.0);
                prefer(first, nearHand(first), 14.0);
            }
            continue;
        }
        if (b < 0 || strokes.at(first).note->type != "tap" || strokes.at(last).note->type != "tap"
            || lane(first) != lane(middle) || lane(last) != lane(middle)) continue;
        attach(first, middle, false, 20.0);
        attach(middle, last, false, 20.0);
        if (!arriving) continue;
        const auto& previous = strokes.at(prior);
        // A straight slide can finish early on the same side as the
        // next rebound. Its wrist turns back while the free hand waits
        // for the next trace. This needs a full pause before the launch.
        const bool returnTrip = previous.note->slideDisplayKey.contains('-')
            && previous.note->slideSegmentKeys.size() == 1
            && previous.entry.x() * previous.exit.x() < 0
            && previous.exit.x() * strokes.at(first).entry.x() > 0
            && std::abs(strokes.at(first).entry.x()) < 0.5
            && step(lane(prior), lane(first))
            && previous.end - previous.start >= 0.24
            && strokes.at(b).start > strokes.at(last).start + 0.18;
        if (returnTrip) strokes[prior].earlyLanding = true;
        attach(prior, first, !returnTrip, 28.0);
        attach(middle, b, returnTrip, 14.0);
        // A side button at the end of the previous run is a better
        // reference than the new triplet close to the top or bottom.
        if (std::abs(previous.entry.x()) > 0.65 && std::abs(strokes.at(first).entry.x()) < 0.5)
            prefer(prior, nearHand(prior), 16.0);
    }
}

void PhrasePlan::connectHoldRelays()
{
    // A chain of tail-to-head holds must alternate. Choose the entry
    // before considering hand preferences of its continuation.
    for (int i = 0; i + 2 < beats.size(); ++i) {
        task::CancellationScope::checkpoint();
        if (beats.at(i).keys.size() != 1 || !strokes.at(key(i)).hold) continue;
        int j = i;
        while (j + 1 < beats.size() && beats.at(j + 1).keys.size() == 1
            && strokes.at(key(j + 1)).hold && lane(key(j)) != lane(key(j + 1))
            && std::abs(strokes.at(key(j)).end - beats.at(j + 1).time) < timingTolerance) ++j;
        if (j > i + 1) prefer(key(i), nearHand(key(i)), 12.0);
        i = j;
    }
}

// The actual launch beat binds the key to the stroke, even when that
// key is itself the star of a following slide. A simultaneous hold takes
// the near outside button and leaves the other hand free to trace.
void PhrasePlan::connectLaunches()
{
    int beat = 0;
    for (int t = 0; t < traces.size(); ++t) {
        task::CancellationScope::checkpoint();
        const int body = traces.at(t);
        auto& s = strokes[body];
        const int head = heads.value(s.note->parseOrder, -1);
        while (beat < beats.size() && beats.at(beat).time < s.start - timingTolerance) ++beat;
        if (beat == beats.size() || std::abs(beats.at(beat).time - s.start) > timingTolerance) {
            // A sweep ending on a star can leave a second, uninterrupted
            // slide line running through its last turn.
            if (t > 0 && head >= 0 && strokes.at(head).sweep && !s.crosses()) {
                const int prior = traces.at(t - 1);
                const auto& previous = strokes.at(prior);
                if (!previous.crosses() && previous.note->endLane == lane(body)
                    && std::abs(previous.end - s.start) < timingTolerance
                    && std::abs(previous.start - strokes.at(head).start) < timingTolerance)
                    attach(prior, body, false, 30.0);
            }
            continue;
        }
        if (pairedArc.at(t)) continue;
        const auto& launch = beats.at(beat);
        const int button = atLane(launch, lane(body));
        const bool interrupted = head >= 0 && beat > 0
            && beats.at(beat - 1).time > strokes.at(head).start + timingTolerance;
        const bool dual = (t > 0 && std::abs(strokes.at(traces.at(t - 1)).start - s.start) < timingTolerance)
            || (t + 1 < traces.size() && std::abs(strokes.at(traces.at(t + 1)).start - s.start) < timingTolerance);
        if (button < 0) {
            // After a rest the outside hand can wait at its own star.
            // Two taps on the opposite half are one free-hand motion.
            if (!dual && interrupted && beat >= 2 && single(beat - 2) && key(beat - 2) == head
                && !beats.at(beat - 2).occupied && gap(beat - 2) >= 0.45
                && freeTap(beat - 1) && single(beat) && strokes.at(key(beat)).note->type == "tap"
                && !s.crosses() && !s.note->slideBranchIndex
                && nearHand(head) != nearHand(key(beat)) && nearHand(key(beat)) == nearHand(key(beat - 1))
                && similar(gap(beat - 1), gap(beat)) && step(lane(key(beat - 1)), lane(key(beat)))) {
                prefer(head, nearHand(head), 14.0);
                attach(head, body, false, 18.0);
                attach(body, key(beat), true, 24.0);
                attach(key(beat - 1), key(beat), false, 10.0);
            }
            // An adjacent tap and star prepare both hands. If another
            // star arrives on the first launch, keep the initial spatial
            // order and let the free hand strike the incoming star.
            if (!dual && head >= 0 && strokes.at(head).chord && !interrupted && !s.crosses()
                && single(beat) && strokes.at(key(beat)).note->type == "slide"
                && s.end - s.start < gap(beat) - timingTolerance && !strokes.at(head).sweep) {
                const int opening = atHead(head);
                const int partner = companion(opening, lane(head));
                if (partner >= 0 && !beats.at(opening).occupied && !strokes.at(partner).sweep
                    && strokes.at(partner).note->type == "tap" && step(lane(partner), lane(head))
                    && gap(opening) >= 0.12 - timingTolerance && gap(beat) >= 0.20 - timingTolerance) {
                    const int hand = chordHand(head, partner);
                    prefer(head, hand, 14.0);
                    prefer(partner, 1 - hand, 14.0);
                    attach(head, body, false, 18.0);
                    attach(body, key(beat), true, 24.0);
                }
            }
            // Strike the far end of a short line as the tracing hand
            // arrives there. The two flanking taps belong to the free
            // hand, which can already move while the star is waiting.
            if (interrupted && single(beat) && single(beat - 1) && single(beat + 1)
                && head >= 0 && !strokes.at(head).chord && !s.crosses()
                && s.note->slideSegmentKeys.size() == 1 && s.note->slideDisplayKey.contains('-')
                && s.note->endLane == lane(key(beat)) && s.end - s.start <= 0.18
                && gap(beat) >= 0.12 - timingTolerance && similar(gap(beat), gap(beat + 1))
                && step(lane(key(beat - 1)), lane(key(beat)))
                && step(lane(key(beat - 1)), lane(key(beat))) == step(lane(key(beat)), lane(key(beat + 1)))
                && beat >= 2 && key(beat - 2) == head) {
                s.earlyLanding = true;
                prefer(head, nearHand(head), 14.0);
                attach(head, body, false, 30.0);
                attach(body, key(beat), false, 32.0);
                attach(head, key(beat - 1), true, 24.0);
                attach(body, key(beat + 1), true, 24.0);
                continue;
            }
            // One hand writes a continuous path while the other plays the
            // moving row of stars. A real gap or a fork ends the phrase.
            if (launch.keys.size() == 1) {
                for (int q = t - 1; q >= 0; --q) {
                    const int prior = traces.at(q);
                    const auto& previous = strokes.at(prior);
                    if (s.start - previous.start > 1.2) break;
                    const bool repeatedStart = lane(prior) == lane(body) && !interrupted
                        && head >= 0 && std::abs(strokes.at(head).start - previous.start) <= timingTolerance;
                    if (previous.crosses() || s.crosses()
                        || std::abs(previous.end - s.start) > (repeatedStart ? 0.21 : 0.025)
                        || s.start <= previous.start + timingTolerance) continue;
                    if (previous.note->endLane == lane(body)) {
                        if (strokes.at(key(beat)).hold) prefer(key(beat), nearHand(key(beat)), 36.0);
                        attach(prior, body, false, 50.0);
                        attach(key(beat), body, true, 52.0);
                    } else if (repeatedStart) {
                        prefer(prior, nearHand(prior), 32.0);
                        attach(prior, body, true, 65.0);
                        attach(key(beat), body, true, 52.0);
                    }
                }
            }
            if (head >= 0 && launch.keys.size() == 1 && strokes.at(head).sweep
                && strokes.at(key(beat)).sweep && !interrupted) {
                // A new sweep starts while the hand ending the first one
                // traces its star. The two sweeps use opposite hands.
                double reach = 0.0;
                for (int k = beat; k < beats.size() && k < beat + 5 && single(k); ++k) {
                    if (k > beat && (gap(k) > sweepGap + timingTolerance
                        || !step(lane(key(k - 1)), lane(key(k))))) break;
                    reach += strokes.at(key(k)).entry.x();
                }
                if (std::abs(reach) > 0.5) prefer(key(beat), int(reach > 0), 32.0);
                attach(head, body, false, 44.0);
                attach(head, key(beat), true, 44.0);
            }
            continue;
        }
        const bool fork = (t > 0 && sameLaunch(strokes.at(traces.at(t - 1)), s))
            || (t + 1 < traces.size() && sameLaunch(strokes.at(traces.at(t + 1)), s));
        if (fork) continue;
        if (strokes.at(button).hold) {
            // Keep the outside hold on the side it was approached from.
            const int side = nearHand(button);
            prefer(button, side, 24.0);
            if (head >= 0 && !strokes.at(head).chord) attach(head, button, false, 8.0);
            attach(button, body, true, 52.0);
        } else {
            attach(button, body, false, 72.0);
            const bool solo = launch.keys.size() == 1;
            const int partner = companion(beat, lane(body));
            const int headBeat = head < 0 ? -1 : atHead(head);
            const int firstPartner = companion(headBeat, lane(body));
            const bool paired = !dual && partner >= 0 && firstPartner >= 0
                && !strokes.at(partner).hold && !strokes.at(firstPartner).hold
                && !strokes.at(head).sweep && !strokes.at(button).sweep && !s.crosses();
            if (paired && !interrupted && lane(firstPartner) == lane(partner)) {
                attach(firstPartner, partner, false, 36.0);
                attach(head, button, false, 36.0);
                continue;
            }
            if (paired) {
                // Do not flip an ordinary opening chord to match the
                // tracing hand chosen by a differently spaced launch.
                const double dx = strokes.at(head).entry.x() - strokes.at(firstPartner).entry.x();
                if (std::abs(dx) > 0.10 && !strokes.at(firstPartner).rail)
                    prefer(head, int(dx > 0), 10.0);
            }
            bool hasExit = false;
            for (int q = t - 1; q >= 0; --q) {
                const int prior = traces.at(q);
                const auto& previous = strokes.at(prior);
                if (s.start - previous.start > 0.75) break;
                if (s.start <= previous.start + timingTolerance || previous.crosses() || s.crosses()) continue;
                const double free = s.start - previous.end;
                // Repeated short launches at the same origin may have
                // another star between their heads. If a hand cannot
                // return from the previous tail, alternate at the launch.
                const bool rapidReturn = solo && !dual && lane(prior) == lane(body)
                    && previous.note->endLane != lane(body) && free >= -timingTolerance
                    && free < QLineF(previous.exit, s.entry).length() / 20.0 + 0.008;
                if (free < -0.025 || free > 0.210 || (interrupted && free > 0.025 && !rapidReturn)) continue;
                const bool parallel = (q > 0 && std::abs(strokes.at(traces.at(q - 1)).start - previous.start) < timingTolerance)
                    || (q + 1 < traces.size() && std::abs(strokes.at(traces.at(q + 1)).start - previous.start) < timingTolerance);
                // Assign both arrivals together. A crossing pair of arcs can
                // leave the hands on opposite sides until the next launch.
                if (parallel && !previous.crosses() && launch.keys.size() == 2 && q > 0) {
                    const int partnerTrace = traces.at(q - 1);
                    const auto& other = strokes.at(partnerTrace);
                    if (!other.crosses() && std::abs(other.start - previous.start) < timingTolerance
                        && std::abs(other.end - previous.end) < timingTolerance
                        && (q < 2 || std::abs(strokes.at(traces.at(q - 2)).start - previous.start) > timingTolerance)) {
                        const int a = launch.keys.first(), b = launch.keys.last();
                        const auto distance = [&](const Stroke& from, int to) {
                            return QLineF(from.exit, strokes.at(to).entry).length();
                        };
                        const double difference = distance(previous, a) + distance(other, b)
                            - distance(previous, b) - distance(other, a);
                        if (std::abs(difference) > 0.75 && !strokes.at(a).rail && !strokes.at(b).rail) {
                            attach(prior, difference < 0 ? a : b, false, 25.0);
                            attach(partnerTrace, difference < 0 ? b : a, false, 25.0);
                            hasExit = true;
                        }
                    }
                }
                const int exit = atLane(launch, previous.note->endLane);
                if (exit >= 0 && !strokes.at(exit).rail && !strokes.at(exit).hold) {
                    if (lane(prior) == lane(body) || std::abs(free) < 0.025) {
                        attach(prior, exit, false, 56.0);
                        hasExit = true;
                    }
                } else if (!parallel && !dual && lane(prior) == lane(body) && previous.note->endLane != lane(body)
                    && (solo || (launch.keys.size() == 2 && !interrupted && head >= 0
                        && strokes.at(head).chord && !strokes.at(head).rail
                        && partner >= 0 && firstPartner >= 0 && lane(firstPartner) != lane(partner)
                        && step(previous.note->endLane, lane(partner))
                        && QLineF(previous.exit, s.entry).length() > 1.25))) {
                    attach(prior, body, true, 46.0);
                    hasExit = true;
                }
            }
            if (head >= 0 && !strokes.at(button).rail && !hasExit) {
                if (solo && !strokes.at(head).rail) {
                    attach(head, button, false, 28.0);
                    if (strokes.at(head).chord) {
                        if (firstPartner >= 0) {
                            const double dx = strokes.at(head).entry.x() - strokes.at(firstPartner).entry.x();
                            if (std::abs(dx) > 0.01) prefer(button, int(dx > 0), 16.0);
                        }
                    } else if (!strokes.at(head).sweep) prefer(button, nearHand(button), 14.0);
                } else if (!solo && !strokes.at(head).chord && !strokes.at(head).sweep) {
                    attach(head, button, false, 10.0);
                }
            }
        }
    }
}

} // namespace

// Link the playable gestures before choosing their entry hands. A link is
// relative, so a manually assigned strike or an occupied hand can flip a
// phrase without forcing a different fingering halfway through it.
void connectPlayerPhrases(QVector<Stroke>& strokes, const QVector<int>& heads, int sweepThreshold,
    const ChartDifficulty& difficulty)
{
    PhrasePlan plan(strokes, heads, sweepThreshold, difficulty);
    plan.indexContacts();
    plan.connectSweeps();
    plan.connectWalkingChords();
    plan.connectDoubleHits();
    plan.connectRolls();
    plan.connectTouchAxis();
    plan.connectInteractions();
    plan.connectSweepPairs();
    plan.anchorBalancedRuns();
    plan.connectSwing();
    plan.returnToSide();
    plan.connectEchoes();
    plan.connectRebounds();
    plan.connectStarTriplets();
    plan.connectHoldRelays();
    plan.connectLaunches();
}

} // namespace miacode::hand_order::phrases
