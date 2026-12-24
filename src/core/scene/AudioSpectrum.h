#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace miacode::preview::scene {

// Immutable once published. Both charts sample the original media timeline.
struct AudioSpectrum {
    static constexpr int kBands = 56;
    static constexpr int kFramesPerSecond = 50;
    using Bands = std::array<float, kBands>;

    std::vector<Bands> frames;
    double durationSeconds = 0.0;

    Bands at(double mediaSeconds) const
    {
        if (frames.empty() || !std::isfinite(mediaSeconds)
            || mediaSeconds < 0.0 || mediaSeconds >= durationSeconds) return {};
        const double position = mediaSeconds * kFramesPerSecond;
        if (position >= frames.size() - 1) return frames.back();
        const auto index = static_cast<std::size_t>(position);
        const float fraction = static_cast<float>(position - index);
        Bands result{};
        for (int i = 0; i < kBands; ++i)
            result[i] = std::lerp(frames[index][i], frames[index + 1][i], fraction);
        return result;
    }
};

} // namespace miacode::preview::scene
