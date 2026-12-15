#pragma once

#include "core/analysis/hand_order/HandPlaySettings.h"

#include <algorithm>
#include <cmath>

namespace miacode::hand_order {

struct PlayAbility {
    double reactionSeconds;
    double timingSpreadSeconds;
    // Speeds are measured in playfield radii per second.
    double sustainedSpeed;
    double burstSpeed;
    double burstSeconds;
    double stamina;
    double recoverySeconds;
    double repeatSeconds;
};

// Each stop controls the inputs to motion and replay. The resulting score
// also depends on the particular chart, hand assignments and body settings.
inline constexpr std::array<PlayAbility, playRatingValues.size()> playRatingAbilities{{
    {.255, .104,  4.2,  9.2, .095, .65, 4.8, .146}, // LOW-
    {.230, .085,  5.6, 12.5, .118, .76, 4.5, .119}, // 11000
    {.205, .065,  6.4, 14.9, .145, .86, 4.2, .107},
    {.191, .057,  6.8, 15.5, .152, .94, 4.0, .102},
    {.177, .050,  7.1, 16.1, .159, 1.00, 3.8, .098},
    {.163, .044,  7.5, 16.9, .167, 1.07, 3.6, .094},
    {.151, .039,  7.9, 17.7, .178, 1.15, 3.4, .088},
    {.140, .034,  8.7, 19.2, .196, 1.24, 3.2, .082},
    {.128, .030, 10.1, 23.0, .240, 1.38, 3.0, .072},
    {.119, .027, 10.9, 24.7, .269, 1.50, 2.8, .067},
    {.110, .023, 11.6, 26.2, .304, 1.64, 2.6, .062}, // 15500
    {.105, .022, 11.8, 26.7, .311, 1.69, 2.5, .060},
    {.100, .020, 12.0, 27.2, .318, 1.74, 2.4, .058},
    {.095, .018, 12.2, 27.8, .326, 1.79, 2.3, .056},
    {.090, .017, 12.4, 28.4, .334, 1.84, 2.2, .055},
    {.085, .016, 12.6, 29.0, .340, 1.90, 2.1, .054},
    {.080, .014, 13.1, 30.0, .356, 1.98, 2.0, .051},
    {.075, .012, 13.6, 31.0, .372, 2.06, 1.9, .048}, // 16200
    {.071, .011, 14.2, 32.0, .388, 2.14, 1.8, .046},
    {.067, .010, 14.8, 33.0, .404, 2.22, 1.7, .044},
    {.063, .009, 15.5, 34.0, .420, 2.30, 1.6, .042},
    {.059, .008, 16.2, 35.0, .440, 2.40, 1.5, .040}, // 16600
    {.048, .005, 18.0, 40.0, .500, 2.65, 1.3, .036}, // MAX+
}};

inline const PlayAbility& playAbility(int tier)
{
    return playRatingAbilities[std::clamp(tier, 0, int(playRatingAbilities.size()) - 1)];
}

struct PlayMovement {
    double burst = 1.0;
    double fatigue = 0.0;

    double speed(const PlayAbility& ability) const
    {
        const double load = std::clamp(fatigue / ability.stamina, 0.0, 1.2);
        return ability.sustainedSpeed * (1.0 - 0.23 * load)
            + (ability.burstSpeed - ability.sustainedSpeed) * burst * (1.0 - 0.48 * load);
    }

    void advance(const PlayAbility& ability, double elapsed, double distance, bool pressing)
    {
        const double effort = distance / (elapsed * ability.sustainedSpeed);
        const double burstUse = std::max(0.0, effort - 1.0) * ability.sustainedSpeed
            / (ability.burstSpeed - ability.sustainedSpeed);
        const double rest = std::max(0.0, 1.0 - effort);
        burst = std::clamp(burst + elapsed * (rest / (0.32 * ability.recoverySeconds)
            - burstUse / ability.burstSeconds), 0.0, 1.0);
        // Integrate load over time so brief peaks can spend burst capacity
        // without causing the same slowdown as a sustained dense passage.
        const double work = 0.34 * effort * effort + (pressing ? 0.09 : 0.0);
        const double recovered = -std::expm1(-elapsed / ability.recoverySeconds);
        fatigue += (work * ability.recoverySeconds - fatigue) * recovered;
    }
};

inline double playTimingVariation(int source, int lane)
{
    // Stable per-object impulse with the same sequence across ratings and seeks.
    quint32 value = quint32(source) * 0x9e3779b9u + quint32(lane) * 0x85ebca6bu;
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    value ^= value >> 16;
    const double first = (value & 0xffffu) / 65535.0;
    const double second = (value >> 16) / 65535.0;
    return (first + second - 1.0) * 2.45;
}

} // namespace miacode::hand_order
