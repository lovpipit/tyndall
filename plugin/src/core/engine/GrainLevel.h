#pragma once

// Expected output power of grain streams (K9: levels from expected powers, not measured after
// rendering), from what is known when a note starts. N grains sound at a time on average, each
// scaled by 1 / sqrt (max (1, N)) (GrainEngine), with envelope mean m1 and mean square m2 (after
// the engine's per-shape gain), per-grain volume v and balance gain pan. Grains that read
// different samples add up in power; grains that read the same samples (no spray, playhead at
// speed 1) add up in amplitude, and so do the layers' streams then: what the layers' split
// lost where they overlap comes back. So, over the source's power:
//
//     apart x share + alike,  apart = N m2 E[v^2] / max (1, N),
//                             alike = c N^2 m1^2 E[v]^2 E[pan]^2 / max (1, N),
//
// with share the part of the source's power the streams carry (1 for one stream; the layers'
// share of the frame energy for layer streams) and c how alike two grains sounding together
// are: the share of pairs that are both plain (no octave, forwards) times, averaged over the
// source's power spectrum, how much a frequency f still adds up in step when their reads lie
// apart by the spray (uniform: sinc^2 (2 pi f S)) and by the playhead's drift from speed 1
// between their onsets (|F (f |1 - speed| L)|^2 / F (0)^2, F the envelope's Fourier transform
// in cycles per grain length L), both averaged over each spectrum bin. Grains of overlapping
// sub-bands (TimeBands: weights whose squares add up to 1) that read alike add up in amplitude
// across the overlap, by (sum of the bands' amplitude weights)^2 at a bin: `excess`, per
// spectrum bin (null: 1, the full band).

#include "core/engine/GrainEngine.h"

namespace gss
{

struct GrainPower
{
    double apart = 0.0, alike = 0.0;
    double factor (double share = 1.0) const noexcept { return apart * share + alike; }
};

// For grains as `engine` was last started, their spray and playhead speed scaled by sprayScale
// and speedScale (a layer's playhead); the source's power spectrum in `bins` bins of binHz
// (null: flat). Real-time safe once prepareGrainPower has run.
GrainPower grainPower (const GrainEngine& engine, const float* spectrum, int bins, double binHz, double sprayScale = 1.0,
                        const float* excess = nullptr, double speedScale = 1.0) noexcept;
// Builds the tables grainPower uses (once per process; call it from a prepare()).
void prepareGrainPower (const GrainEngine& engine);

} // namespace gss
