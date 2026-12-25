#pragma once

#include "core/chart/model/TimelineData.h"

#include <memory>
#include <optional>

namespace miacode::preview::scene {

struct PreviewFrameState;

// Media seconds, already shifted by &first. All indices are sorted.
struct BeatEvents {
    struct Sustain {
        double start;
        double end;
        double bpm;
    };
    QVector<double> breaks;
    QVector<double> accents;
    QVector<double> smartAccents;
    QVector<Sustain> sustains;
};

struct BeatPulse {
    double phase;
    bool oneShot;
    double strength = 1.0;
};

struct DropEffectSample {
    double spectrum = 0.0;
    double flash = 0.0;
};

DropEffectSample sampleDropEffects(const PreviewFrameState& state);
std::shared_ptr<const BeatEvents> buildBeatEvents(const QVector<TimelineNoteMarker>& markers);
std::optional<BeatPulse> sampleBeatPulse(const PreviewFrameState& state);

} // namespace miacode::preview::scene
