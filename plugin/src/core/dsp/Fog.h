#pragma once

// The room's fog (stage 5e, 2026-11-08; PRODUCT_SPEC §18.4, the first listening demos' "散射" /
// Tyndall scattering, proto/run_fx_demo.py scatter): what is sent into it (the grains far in the
// room, more the further) rings on as a spectral haze. Each frequency's power decays on its own,
// the highs far longer than the lows (0.5 s at 120 Hz to 7 s at 9 kHz, times the tail), a little
// brighter (its steady level -6 dB in the lows to +3 dB in the highs); the phases wander, the more
// so the higher (diffuse); with in-key the energy off the key moves to the nearest note in it
// (time constant 0.7 s / in-key), so the longer the fog rings the more it is in key.
// A short-time spectrum per channel: Hann analysis and synthesis, 4096 points at 48 kHz (the
// size follows the rate), an eighth of it a hop; heard a window later (a predelay of about 85 ms:
// nothing of the fog comes before what it is made from).
// prepare() allocates; the rest is real-time safe. Idle (nothing in it, nothing sent) it does no
// transforms.

#include "core/Scale.h"
#include "core/dsp/RealFft.h"

#include <complex>
#include <cstdint>
#include <memory>
#include <vector>

namespace gss::dsp
{

class Fog
{
public:
    Fog();
    ~Fog();
    void prepare (int sampleRate);
    void reset() noexcept;
    // tail: 0 .. 1 (0.25 .. 4 times the decay times, 0.5: as above); inKey: 0 .. 1; the key it
    // pulls towards. Real-time safe.
    // (2026-11-23) pcs: the notes it settles onto instead of the key's (a chord; 0: the key's).
    void setSettings (float tail, float inKey, const Key& key, std::uint16_t pcs = 0) noexcept;
    // Adds the fog of the sends (inLeft / inRight, count samples) to outLeft / outRight.
    void process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept;
    bool idle() const noexcept { return quiet; }
    int latency() const noexcept { return n; }

private:
    void frame() noexcept;
    void tables() noexcept;      // the decays and levels (the tail)
    void keyTables() noexcept;   // where each bin's energy goes in key (the key)
    float gaussian() noexcept;

    int sampleRate = 48000, n = 4096, hop = 512, bins = 2049;
    std::unique_ptr<RealFft> fft;
    std::vector<float> window, timeIn[2], timeOut, ola[2];
    std::vector<std::complex<float>> spec;
    std::vector<float> power[2], phase[2];
    std::vector<float> decay, inject, jitter, advance, moves;
    std::vector<int> toBin;
    float tailSetting = 0.5f, inKeySetting = 0.0f, pullRate = 0.0f;
    Key keySetting {};
    std::uint16_t pcsSetting = 0;
    bool tablesDirty = true, keyDirty = true;
    int filled = 0;          // samples into the current hop
    bool hopInput = false;   // anything came in during this hop
    bool quiet = true;       // nothing ringing and nothing coming in
    int silentHops = 0;      // hops in a row with no input
    std::uint64_t rng = 0x5eedf06ull;
};

} // namespace gss::dsp
