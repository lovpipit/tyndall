#pragma once

#include <algorithm>
#include <cmath>

namespace gss
{

// Grain duration (ms) and band width (semitones) for a grain shape s in [0, 1] (prototype
// shape_dims): 30 ms over the whole layer at 0, 800 ms over one semitone at 1.
inline void shapeDims (float s, float& durationMs, float& bandSemitones) noexcept
{
    const float v = std::clamp (std::isfinite (s) ? s : 0.0f, 0.0f, 1.0f);
    durationMs = std::pow (30.0f, 1.0f - v) * std::pow (800.0f, v);
    bandSemitones = std::pow (120.0f, 1.0f - v);
}

} // namespace gss
