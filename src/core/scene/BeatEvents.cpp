#include "core/scene/BeatEvents.h"

#include "core/chart/ChartTiming.h"
#include "core/scene/PreviewFireworkWarmupPolicy.h"
#include "core/scene/PreviewFrameState.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace miacode::preview::scene {
namespace {

constexpr double kSameHit = 1e-6;
constexpr double kPulseSeconds = 0.36;

struct Attack {
    double second;
    double spacing;
    bool isBreak;
};

std::optional<BeatPulse> eventPulse(const PreviewFrameState& state, bool breaksOnly)
{
    if (!state.beatEvents) return std::nullopt;
    const auto& events = *state.beatEvents;
    const auto& hits = breaksOnly ? events.breaks : events.accents;
    const double now = state.playheadSeconds;
    const auto next = std::upper_bound(hits.cbegin(), hits.cend(), now + kSameHit);
    if (next == hits.cbegin()) return std::nullopt;
    const double onset = *std::prev(next);
    if (!breaksOnly) {
        // Merged spans allow a single lookup even when several long notes overlap.
        const auto after = std::upper_bound(events.sustains.cbegin(), events.sustains.cend(), now,
            [](double time, const BeatEvents::Sustain& span) { return time < span.start; });
        if (after != events.sustains.cbegin() && now < std::prev(after)->end) {
            const auto& span = *std::prev(after);
            const double start = std::min(now, std::max(onset, span.start));
            const double beats = state.timingPoints.isEmpty() ? (now - start) * span.bpm / 60.0
                : miacode::chart::timingAt(state.timingPoints, now).quarterBeat
                    - miacode::chart::timingAt(state.timingPoints, start).quarterBeat;
            if (std::isfinite(beats))
                return BeatPulse{beats - std::floor(beats), false};
        }
    }
    const double age = std::max(0.0, now - onset);
    if (age >= kPulseSeconds) return std::nullopt;
    return BeatPulse{age / kPulseSeconds, true};
}

} // namespace

std::shared_ptr<const BeatEvents> buildBeatEvents(const QVector<TimelineNoteMarker>& markers)
{
    auto result = std::make_shared<BeatEvents>();
    QVector<Attack> attacks;
    attacks.reserve(markers.size());
    for (const auto& marker : markers) {
        if (!std::isfinite(marker.second) || isFireworkWarmupMarker(marker)) continue;
        // Keep individual off-beat attacks. Thin fast subdivisions to about
        // one pulse per eighth note, without rate-limiting Break events.
        const double bpm = marker.tempoBpm > 0 && std::isfinite(marker.tempoBpm) ? marker.tempoBpm : 120;
        const double spacing = std::clamp(30.0 / bpm, 0.16, 0.32);
        const auto hit = [&](double time, bool isBreak) {
            attacks.append({time, spacing, isBreak});
        };
        if (marker.type == QLatin1String("slide") || marker.type == QLatin1String("wifi")) {
            // isBreak combines both components. A track scores once at its
            // tail, independently of any star shared by multiple branches.
            if (marker.hasHeadStar && !marker.headMine) hit(marker.second, marker.headBreak);
            if (marker.trackMine) continue;
            const double trace = std::isfinite(marker.slideTraceSecond)
                ? std::max(marker.second, marker.slideTraceSecond) : marker.second;
            if (marker.endSecond > trace && std::isfinite(marker.endSecond)) {
                hit(trace, false);
                result->sustains.append({trace, marker.endSecond, bpm});
                hit(marker.endSecond, marker.trackBreak);
            } else {
                hit(trace, marker.trackBreak);
            }
            continue;
        }
        if (marker.isMine) continue;
        const bool hold = marker.type == QLatin1String("hold") || marker.type == QLatin1String("touch_hold");
        if (!hold && marker.type != QLatin1String("tap") && marker.type != QLatin1String("touch")) continue;
        hit(marker.second, marker.isBreak);
        if (hold && marker.endSecond > marker.second && std::isfinite(marker.endSecond)) {
            result->sustains.append({marker.second, marker.endSecond, bpm});
            hit(marker.endSecond, false);
        }
    }

    std::sort(attacks.begin(), attacks.end(), [](const Attack& a, const Attack& b) {
        return a.second == b.second ? a.spacing < b.spacing : a.second < b.second;
    });
    for (const auto& attack : std::as_const(attacks)) {
        if (attack.isBreak && (result->breaks.isEmpty() || attack.second - result->breaks.constLast() > kSameHit))
            result->breaks.append(attack.second);
        if (result->accents.isEmpty() || attack.second - result->accents.constLast() + kSameHit >= attack.spacing)
            result->accents.append(attack.second);
    }
    auto& spans = result->sustains;
    std::sort(spans.begin(), spans.end(), [](const auto& a, const auto& b) {
        return a.start == b.start ? a.bpm < b.bpm : a.start < b.start;
    });
    qsizetype used = 0;
    for (const auto span : std::as_const(spans)) {
        if (used && span.start <= spans[used - 1].end)
            spans[used - 1].end = std::max(spans[used - 1].end, span.end);
        else
            spans[used++] = span;
    }
    spans.resize(used);
    return result;
}

std::optional<BeatPulse> sampleBeatPulse(const PreviewFrameState& state)
{
    using miacode::preview_video::PreviewEffects;
    const auto& effects = state.render.effects;
    const double now = state.playheadSeconds;
    if (!std::isfinite(now) || !effects.beat.active() || effects.beat.style == 2) return std::nullopt;
    if (effects.beatTrigger == PreviewEffects::Break || effects.beatTrigger == PreviewEffects::Chart)
        return eventPulse(state, effects.beatTrigger == PreviewEffects::Break);
    if (effects.beatTrigger == PreviewEffects::Drop
        && (!state.beatDrop.isValid() || now < state.beatDrop.startSeconds || now >= state.beatDrop.endSeconds))
        return std::nullopt;
    if (state.timingPoints.isEmpty() || !(effects.beatInterval > 0) || !std::isfinite(effects.beatInterval))
        return std::nullopt;
    const auto timing = miacode::chart::timingAt(state.timingPoints, now);
    const double beat = timing.quarterBeat / effects.beatInterval;
    if (!std::isfinite(beat) || !(timing.bpm > 0)) return std::nullopt;
    return BeatPulse{beat - std::floor(beat), false};
}

} // namespace miacode::preview::scene
