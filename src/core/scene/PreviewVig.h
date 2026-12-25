#pragma once

#include "core/chart/ChartTiming.h"

#include <algorithm>
#include <cmath>

namespace miacode::preview::scene {

// Each cue starts a one-quarter-note fade from the value at that beat.
// Store the start values once so seeks never have to replay earlier cues.
class PreviewVig
{
    struct Fade {
        double beat;
        double from;
        double target;

        double at(double quarterBeat) const
        {
            const double t = std::clamp(quarterBeat - beat, 0.0, 1.0);
            return std::lerp(from, target, t * t * (3.0 - 2.0 * t));
        }
    };
    QVector<Fade> fades_;

public:
    PreviewVig() = default;
    explicit PreviewVig(const QVector<TimelineVigCue>& cues)
    {
        fades_.reserve(cues.size());
        for (const auto& cue : cues) {
            const double from = fades_.isEmpty() ? 1.0 : fades_.constLast().at(cue.quarterBeat);
            fades_.append({cue.quarterBeat, from, cue.focus ? 0.0 : 1.0});
        }
    }

    bool isEmpty() const { return fades_.isEmpty(); }

    // Radius is measured in half-widths and half-heights of this chart's viewport.
    static double edgeOpacity(double radius)
    {
        const double t = std::clamp((radius - 0.40) / 0.75, 0.0, 1.0);
        return 0.96 * t * t * (3.0 - 2.0 * t);
    }

    double opacity(const QVector<TimelineTimingPoint>& timingPoints, double mediaSecond) const
    {
        if (fades_.isEmpty() || timingPoints.isEmpty() || !std::isfinite(mediaSecond)) return 1.0;
        const double beat = miacode::chart::timingAt(timingPoints, mediaSecond).quarterBeat;
        const auto it = std::upper_bound(fades_.cbegin(), fades_.cend(), beat,
            [](double value, const Fade& fade) { return value < fade.beat; });
        return it == fades_.cbegin() ? 1.0 : (it - 1)->at(beat);
    }
};

} // namespace miacode::preview::scene
