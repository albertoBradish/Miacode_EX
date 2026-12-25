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
    int emphasis;
    int pad;
};

// Ignore ordinary releases and trace starts. Chords count distinct heads, not
// the number of slide branches that share a star.
QVector<double> selectSmartAccents(const QVector<Attack>& attacks)
{
    QVector<Attack> groups;
    for (const auto& hit : attacks) {
        if (hit.emphasis < 0) continue;
        if (groups.isEmpty() || hit.second - groups.last().second > kSameHit) {
            groups.append(hit);
            continue;
        }
        auto& group = groups.last();
        group.emphasis = std::max(group.emphasis, hit.emphasis);
        if (hit.pad && group.pad && hit.pad != group.pad) group.emphasis = std::max(3, group.emphasis);
        if (!group.pad) group.pad = hit.pad;
    }
    QVector<double> selected;
    int lastScore = 0;
    for (qsizetype i = 0; i < groups.size(); ++i) {
        const auto& hit = groups.at(i);
        const double beat = 2 * hit.spacing;
        const double before = i ? hit.second - groups.at(i - 1).second : hit.second;
        const double after = i + 1 < groups.size() ? groups.at(i + 1).second - hit.second : beat;
        // A re-entry after silence or a marked rhythmic turn can carry a
        // phrase even when it has no Breaks. Uniform streams add no weight.
        const bool reentry = before >= 1.5 * beat;
        const bool contrast = before >= 0.75 * beat && before > 2.5 * after;
        const int score = hit.emphasis + (reentry ? 3 : 0) + (contrast ? 2 : 0);
        if (score < 2) continue;
        if (!selected.isEmpty() && hit.second - selected.last() < std::max(0.28, beat * 0.85)) {
            if (score <= lastScore) continue;
            selected.last() = hit.second;
        } else {
            selected.append(hit.second);
        }
        lastScore = score;
    }
    return selected;
}

auto nextDrop(const PreviewFrameState& state, double second)
{
    return std::upper_bound(state.beatDrops.cbegin(), state.beatDrops.cend(), second,
        [](double time, const auto& range) { return time < range.endSeconds; });
}

std::optional<BeatPulse> smartPulse(const PreviewFrameState& state)
{
    constexpr double guard = 0.18;
    const double now = state.playheadSeconds;
    const auto drop = nextDrop(state, now);
    const auto& points = state.timingPoints;
    if (drop != state.beatDrops.cend() && now >= drop->startSeconds && !points.isEmpty()) {
        const auto timing = miacode::chart::timingAt(points, now);
        if (!std::isfinite(timing.quarterBeat) || !(timing.bpm > 0)) return {};
        // Find the actual onset, even across a BPM change within the beat.
        const double stride = std::max(1.0, std::ceil(guard * timing.bpm / 60.0));
        const double origin = miacode::chart::timingAt(points, drop->startSeconds).quarterBeat;
        const double beat = origin + std::floor((timing.quarterBeat - origin + kSameHit) / stride) * stride;
        auto point = std::upper_bound(points.cbegin(), points.cend(), beat,
            [](double quarter, const auto& item) { return quarter < item.quarterBeat; });
        if (point != points.cbegin()) --point;
        if (!(point->bpm > 0)) return {};
        const double onset = point->second + (beat - point->quarterBeat) * 60.0 / point->bpm;
        const double age = std::max(0.0, now - onset);
        if (!std::isfinite(onset) || onset + kSameHit < drop->startSeconds || age >= kPulseSeconds) return {};
        if (drop != state.beatDrops.cbegin() && onset - std::prev(drop)->endSeconds < guard) {
            const auto& previous = *std::prev(drop);
            const double start = miacode::chart::timingAt(points, previous.startSeconds).quarterBeat;
            const double end = miacode::chart::timingAt(points, previous.endSeconds).quarterBeat;
            const double last = start + std::ceil(end - start - kSameHit) - 1;
            if (last >= miacode::chart::timingAt(points, onset - guard).quarterBeat) return {};
        }
        return BeatPulse{age / kPulseSeconds, true, 0.82};
    }
    if (!state.beatEvents) return {};
    const auto& hits = state.beatEvents->smartAccents;
    const auto after = std::upper_bound(hits.cbegin(), hits.cend(), now + kSameHit);
    if (after == hits.cbegin()) return {};
    const double onset = *std::prev(after);
    const double age = std::max(0.0, now - onset);
    if (age >= kPulseSeconds) return {};
    // Test the onset, never the current frame, so a muted hit cannot reappear
    // on exiting a Drop or when seeking backwards through its boundary.
    if (drop != state.beatDrops.cend() && drop->startSeconds - onset < guard) return {};
    if (drop != state.beatDrops.cbegin() && onset - std::prev(drop)->endSeconds < guard) return {};
    return BeatPulse{age / kPulseSeconds, true, 0.58};
}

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
        const auto hit = [&](double time, bool isBreak, bool head = false) {
            const bool touch = marker.type == QLatin1String("touch") || marker.type == QLatin1String("touch_hold");
            const bool chord = marker.isEach || marker.headEach;
            const int emphasis = isBreak ? 7 : !head ? -1 : touch && marker.isFirework ? 6 : chord ? 3 : 0;
            const int pad = head ? (touch ? 100 + marker.lane : marker.lane) : 0;
            attacks.append({time, spacing, isBreak, emphasis, pad});
        };
        if (marker.type == QLatin1String("slide") || marker.type == QLatin1String("wifi")) {
            // isBreak combines both components. A track scores once at its
            // tail, independently of any star shared by multiple branches.
            if (marker.hasHeadStar && !marker.headMine) hit(marker.second, marker.headBreak, true);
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
        hit(marker.second, marker.isBreak, true);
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
    result->smartAccents = selectSmartAccents(attacks);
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

DropEffectSample sampleDropEffects(const PreviewFrameState& state)
{
    const auto& effects = state.render.effects;
    const double now = state.playheadSeconds;
    if (!effects.hasDropEffects() || !std::isfinite(now) || now < 0.0) return {};
    const auto drop = nextDrop(state, now);
    if (drop == state.beatDrops.cend() || now < drop->startSeconds) return {};

    // Derive both envelopes from the source clock so seeks and parallel renders agree.
    const double age = now - drop->startSeconds;
    const double remaining = drop->endSeconds - now;
    const double fade = std::min({1.0, age / 0.08, remaining / 0.16});
    DropEffectSample sample;
    sample.spectrum = effects.dropSpectrum.strength() * fade * (2.0 - fade);
    // Closely spaced annotations must not turn the single entry glow into a strobe.
    if (effects.dropFlash.active() && age < kPulseSeconds
        && (drop == state.beatDrops.cbegin() || drop->startSeconds - std::prev(drop)->startSeconds >= 0.75)) {
        const double tail = 1.0 - age / kPulseSeconds;
        sample.flash = effects.dropFlash.strength() * tail * tail * std::min(1.0, remaining / 0.08);
    }
    return sample;
}

std::optional<BeatPulse> sampleBeatPulse(const PreviewFrameState& state)
{
    using miacode::preview_video::PreviewEffects;
    const auto& effects = state.render.effects;
    const double now = state.playheadSeconds;
    if (!std::isfinite(now) || !effects.beat.active() || effects.beat.style == 2) return std::nullopt;
    if (effects.beatTrigger == PreviewEffects::Break || effects.beatTrigger == PreviewEffects::Chart)
        return eventPulse(state, effects.beatTrigger == PreviewEffects::Break);
    if (effects.beatTrigger == PreviewEffects::Smart) return smartPulse(state);
    if (effects.beatTrigger == PreviewEffects::Drop) {
        const auto drop = nextDrop(state, now);
        if (drop == state.beatDrops.cend() || now < drop->startSeconds) return {};
    }
    if (state.timingPoints.isEmpty() || !(effects.beatInterval > 0) || !std::isfinite(effects.beatInterval))
        return std::nullopt;
    const auto timing = miacode::chart::timingAt(state.timingPoints, now);
    const double beat = timing.quarterBeat / effects.beatInterval;
    if (!std::isfinite(beat) || !(timing.bpm > 0)) return std::nullopt;
    return BeatPulse{beat - std::floor(beat), false};
}

} // namespace miacode::preview::scene
