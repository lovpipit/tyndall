#pragma once

// Playhead curves (S3-5, PRODUCT_SPEC §5; prototype proto/gss/curves.py): six controls along
// frequency (Classic: every band's playhead) or along the layers (Modern past eight layers),
// each a tilt, bent by `bend`, or breakpoints; values from -1 to 1 at x in [0, 1].
//
//     offset  heard later (+) or earlier (-), times the range (2 s)
//     speed   the playhead's speed times 2^(2 y) (+-2 octaves)
//     freeze  the playhead stands still where y > 0
//     spray   the spray times 2^(2 y)
//     volume  12 y dB
//     mixB    added to the A/B mix
//
// Real-time safe (no allocation).

#include "core/engine/GrainEngine.h"  // GrainProgram

#include <array>

namespace gss
{

struct Curve
{
    static constexpr int maxPoints = 16;
    float tilt = 0.0f, bend = 0.0f;  // -1 .. 1
    // Breakpoints (then tilt and bend are not used): the first numPoints of x (ascending, 0..1)
    // and y (-1..1); between them straight lines, outside them the nearest one's value.
    int numPoints = 0;
    std::array<float, maxPoints> x {}, y {};

    float at (float position) const noexcept;
    bool flat() const noexcept;  // 0 everywhere
    bool operator== (const Curve&) const = default;
};

struct PlayheadCurves
{
    Curve offset, speed, freeze, spray, volume, mixB;
    double offsetRangeSec = 2.0;

    bool flat() const noexcept;  // all six: every playhead on the main one
    bool operator== (const PlayheadCurves&) const = default;
    static constexpr int count = 6;
    const Curve& operator[] (int i) const noexcept;
    Curve& operator[] (int i) noexcept;
};

// Curve positions: log frequency from 40 Hz (0) to 16 kHz (1), clipped; a band covering the
// whole range sits at 0.5 (800 Hz, prototype _FULL_BAND_X). A band's position is the centroid
// of its weights in log frequency (prototype _centroid_x).
constexpr float curveLowHz = 40.0f, curveHighHz = 16000.0f, fullBandX = 0.5f;
float frequencyToCurveX (double hz) noexcept;
// The centroid position of weights w over bins [lo, lo + count) of binHz (only bins within the
// curves' range count; none: centreHz's position).
float bandCurveX (const float* w, int lo, int count, double binHz, double centreHz) noexcept;

// The curves as one part of a note plays them: each band's playhead from the curves at its
// position (offset, speed and spray scales, gain), and its chance to sound (keep: the part's,
// pushed by the A/B curve: A's way down, B's up). The scales are held to the limits the main
// playhead sets (as the layers', Instrument::layerPrograms).
struct BandCurves
{
    const PlayheadCurves* curves = nullptr;  // null: no curves (every band on the main playhead)
    float keep = 1.0f;     // before the A/B curve (A: 1 - mix, B: mix)
    float mixSign = 0.0f;  // A -1, B +1, 0: the A/B curve not used (no B)
    double speed = 1.0, spraySec = 0.0;
    double maxSpeed = 4.0, maxSpraySec = 0.4;
    double offsetScale = 1.0;  // the offsets in this part's seconds (B: its length over A's)

    bool on() const noexcept { return curves != nullptr; }
    GrainProgram at (float x) const noexcept;
};

// The largest chance any band gets from B under these curves and mix (0: B is not needed).
float largestMixB (const PlayheadCurves& curves, float mixB) noexcept;

} // namespace gss
