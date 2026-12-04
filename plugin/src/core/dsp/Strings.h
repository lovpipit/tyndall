#pragma once

// The room's sympathetic strings (stage 5e, 2026-11-08; PRODUCT_SPEC §18.4, the first listening
// demos' "跟调共鸣弦", proto/run_fx_demo.py strings): one string per note of the key from E2 to E6,
// each four modal partials (two-pole resonators; the higher partials and the higher strings die
// sooner: about 3 s at A3, times the decay setting), each string at its own place left to right.
// What is sent in (both channels together) sets them ringing; tuned to the chord, only the strings
// on the chord of the note played take up energy (the others ring on as they were). The key and
// the chord follow the instrument's.
// prepare() allocates; the rest is real-time safe. Idle (nothing in it, nothing ringing) it costs
// nothing.

#include "core/Scale.h"

#include <array>
#include <cstdint>
#include <vector>

namespace gss::dsp
{

class Strings
{
public:
    void prepare (int sampleRate);
    void reset() noexcept;
    // decay 0 .. 1 (0.3 .. 3 times); chord: the pitch classes taking energy (count 0: every string).
    void setTuning (const Key& key, float decay, const int* chordPcs, int chordCount) noexcept;
    void process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept;
    bool idle() const noexcept { return quiet; }

private:
    void retune() noexcept;
    struct Mode
    {
        double a1 = 0.0, a2 = 0.0, gain = 0.0;  // y = gain (x - x2) + a1 y1 - a2 y2 (double: the low strings in tune at high rates)
        double y1 = 0.0, y2 = 0.0;
    };
    static constexpr int partials = 4, maxStrings = 32;
    int sampleRate = 48000;
    std::array<Mode, maxStrings * partials> modes {};
    std::array<float, maxStrings> panL {}, panR {}, gate {}, gateTarget {};
    std::array<int, maxStrings> pcOf {};
    int numStrings = 0;
    double x1 = 0.0, x2 = 0.0;  // the input's last two samples
    Key keySetting {};
    float decaySetting = -1.0f;
    bool quiet = true;
    int silent = 0;  // samples with nothing in
    float gateStep = 0.0f;
};

} // namespace gss::dsp
