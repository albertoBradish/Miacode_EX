#include "core/analysis/hand_order/HandOrderPhrases.h"
#include "common/TaskCancellation.h"
#include "core/chart/model/HandOrderSweepThreshold.h"
#include <QLineF>
#include <algorithm>
#include <cmath>

namespace miacode::hand_order::phrases {

// Link the playable gestures before choosing their entry hands. A link is
// relative, so a manually assigned strike or an occupied hand can flip a
// phrase without forcing a different fingering halfway through it.
void connectPlayerPhrases(QVector<Stroke>& strokes, const QVector<int>& heads, int sweepThreshold)
{
    struct Beat {
        double time;
        QVector<int> keys;
    };
    QVector<Beat> beats;
    QVector<int> traces;
    for (int i = 0; i < strokes.size(); ++i) {
        const auto& s = strokes.at(i);
        if (s.trace) {
            if (s.sector < 0 && std::abs(s.start - s.note->slideTraceSecond) < timingTolerance)
                traces.append(i);
        } else if (!s.touch) {
            if (beats.isEmpty() || s.start - beats.last().time > timingTolerance)
                beats.append(Beat{s.start, {}});
            beats.last().keys.append(i);
        }
    }
    const auto lane = [&](int i) { return strokes.at(i).note->lane; };
    const auto attach = [&](int a, int b, bool alternate, double weight) {
        if (a < 0 || b < 0 || a == b) return;
        if (b < a) std::swap(a, b);
        auto& links = strokes[b].links;
        for (auto& link : links) {
            if (link.previous != a) continue;
            if (link.weight < weight) link = {a, alternate, weight};
            return;
        }
        links.append({a, alternate, weight});
    };
    const auto prefer = [&](int index, int hand, double weight) {
        if (index < 0) return;
        auto& s = strokes[index];
        if (s.fixed >= 0 || s.preference >= weight) return;
        s.preferred = hand;
        s.preference = weight;
    };
    const auto nearHand = [&](int index) { return strokes.at(index).entry.x() < 0 ? 0 : 1; };
    const auto atLane = [&](const Beat& beat, int key) {
        for (int i : beat.keys) if (lane(i) == key) return i;
        return -1;
    };
    const auto gap = [&](int i) {
        return i <= 0 || i >= beats.size() ? 10.0 : beats.at(i).time - beats.at(i - 1).time;
    };
    const auto single = [&](int i) {
        return i >= 0 && i < beats.size() && beats.at(i).keys.size() == 1
            && !strokes.at(beats.at(i).keys.first()).hold;
    };
    const auto key = [&](int i) { return beats.at(i).keys.first(); };
    const auto similar = [](double a, double b) { return std::abs(a - b) < 0.012; };
    const auto step = [](int a, int b) {
        const int d = (b - a + 8) % 8;
        return d == 1 ? 1 : d == 7 ? -1 : 0;
    };

    // Follow both rails of a rotating chord through the 8/1 and 4/5 seams.
    // At the final beat the hands may be on the opposite sides of the ring.
    const double sweepGap = chart::handOrderSweepGapSeconds(sweepThreshold);
    for (int i = 0; i + 2 < beats.size(); ++i) {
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
            if (side > 0) strokes[other].rail = true;
        }
    }

    // A short isolated AAB is a two-hit jack with the free hand already
    // waiting on B. Do not extend that rule into a longer jack or sweep.
    for (int i = 0; i + 2 < beats.size(); ++i) {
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
        const double dt = gap(i + 1);
        if (!single(i) || !single(i + 1) || dt < 0.06 || dt > 0.12
            || gap(i) < 1.5 * dt || gap(i + 2) < 1.5 * dt) continue;
        const int a = key(i), b = key(i + 1);
        if (lane(a) != lane(b)) attach(a, b, true, 16.0);
    }

    // Price a whole run of regularly spaced strikes as one alternating
    // motion. Re-evaluate the starting hand after an actual rhythmic break.
    for (int i = 0; i + 2 < beats.size(); ++i) {
        if (!single(i)) continue;
        const double interval = gap(i + 1);
        if (interval < 0.035 || interval > 0.13) continue;
        int j = i;
        while (single(j + 1) && similar(gap(j + 1), interval)
            && lane(key(j + 1)) != lane(key(j))) ++j;
        if (j - i < 2) continue;
        bool twoLanes = true;
        for (int k = i + 2; k <= j; ++k) twoLanes &= lane(key(k)) == lane(key(k - 2));
        bool hasSweep = false;
        for (int k = i + 2; k <= j; ++k) {
            const auto d = step(lane(key(k - 2)), lane(key(k - 1)));
            hasSweep |= d && d == step(lane(key(k - 1)), lane(key(k)));
        }
        if (!hasSweep && (twoLanes || j - i >= 3)) {
            for (int k = i + 1; k <= j; ++k) attach(key(k - 1), key(k), true, 36.0);
            const double dx = strokes.at(key(i)).entry.x() - strokes.at(key(i + 1)).entry.x();
            if (twoLanes && std::abs(dx) > 0.01) prefer(key(i), int(dx > 0), 12.0);
            i = j;
        }
    }

    // The actual launch beat binds the key to the stroke, even when that
    // key is itself the star of a following slide. A simultaneous hold takes
    // the near outside button and leaves the other hand free to trace.
    const auto sameLaunch = [&](const Stroke& a, const Stroke& b) {
        return std::abs(a.start - b.start) < timingTolerance && a.note->lane == b.note->lane;
    };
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
            if (t > 0 && head >= 0 && strokes.at(head).sweep && !s.crossover) {
                const int prior = traces.at(t - 1);
                const auto& previous = strokes.at(prior);
                if (!previous.crossover && previous.note->endLane == lane(body)
                    && std::abs(previous.end - s.start) < timingTolerance
                    && std::abs(previous.start - strokes.at(head).start) < timingTolerance)
                    attach(prior, body, false, 30.0);
            }
            continue;
        }
        const auto& launch = beats.at(beat);
        const int button = atLane(launch, lane(body));
        const bool interrupted = head >= 0 && beat > 0
            && beats.at(beat - 1).time > strokes.at(head).start + timingTolerance;
        if (button < 0) {
            // One hand writes a continuous path while the other plays the
            // moving row of stars. A real gap or a fork ends the phrase.
            if (launch.keys.size() == 1) {
                for (int q = t - 1; q >= 0; --q) {
                    const int prior = traces.at(q);
                    const auto& previous = strokes.at(prior);
                    if (s.start - previous.start > 1.2) break;
                    const bool repeatedStart = lane(prior) == lane(body) && !interrupted
                        && head >= 0 && std::abs(strokes.at(head).start - previous.start) <= timingTolerance;
                    if (previous.crossover || s.crossover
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
            const bool dual = (t > 0 && std::abs(strokes.at(traces.at(t - 1)).start - s.start) < timingTolerance)
                || (t + 1 < traces.size() && std::abs(strokes.at(traces.at(t + 1)).start - s.start) < timingTolerance);
            bool hasExit = false;
            for (int q = t - 1; q >= 0; --q) {
                const int prior = traces.at(q);
                const auto& previous = strokes.at(prior);
                if (s.start - previous.start > 0.75) break;
                if (s.start <= previous.start + timingTolerance || previous.crossover || s.crossover) continue;
                const double free = s.start - previous.end;
                if (free < -0.025 || free > 0.210 || (interrupted && free > 0.025)) continue;
                const bool parallel = (q > 0 && std::abs(strokes.at(traces.at(q - 1)).start - previous.start) < timingTolerance)
                    || (q + 1 < traces.size() && std::abs(strokes.at(traces.at(q + 1)).start - previous.start) < timingTolerance);
                // Assign both arrivals together. A crossing pair of arcs can
                // leave the hands on opposite sides until the next launch.
                if (parallel && !previous.crossover && launch.keys.size() == 2 && q > 0) {
                    const int partner = traces.at(q - 1);
                    const auto& other = strokes.at(partner);
                    if (!other.crossover && std::abs(other.start - previous.start) < timingTolerance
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
                            attach(partner, difference < 0 ? b : a, false, 25.0);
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
                        && QLineF(previous.exit, s.entry).length() > 1.25))) {
                    attach(prior, body, true, 46.0);
                    hasExit = true;
                }
            }
            if (head >= 0 && !strokes.at(button).rail && !hasExit) {
                if (solo && !strokes.at(head).rail) {
                    attach(head, button, false, 28.0);
                    if (strokes.at(head).chord) {
                        const auto it = std::lower_bound(beats.cbegin(), beats.cend(), strokes.at(head).start - timingTolerance,
                            [](const Beat& b, double time) { return b.time < time; });
                        if (it != beats.cend() && it->keys.size() == 2) {
                            const int neighbor = it->keys.first() == head ? it->keys.last() : it->keys.first();
                            const double dx = strokes.at(head).entry.x() - strokes.at(neighbor).entry.x();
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

} // namespace miacode::hand_order::phrases
