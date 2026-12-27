#pragma once

#include <cmath>

namespace base
{
// Distance from the closed end. The same law drives the meters and the audio ramps.
inline float crossfadeGain(float distance, int curve) noexcept
{
    if (distance <= 0.0f)
        return 0.0f;
    constexpr float halfPi = 1.57079632679f;
    const float travel = curve == 1 ? 1.0f : curve == 2 ? 0.04f : 0.5f;
    return distance >= travel ? 1.0f : std::sin(halfPi * distance / travel);
}
} // namespace base
