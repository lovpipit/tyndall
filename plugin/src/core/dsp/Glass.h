#pragma once

// A pane of the room's coloured glass (stage 5e, 2026-11-08; PRODUCT_SPEC §18.4): what passes
// through it comes out coloured. A vowel: its three formants (a 800 / 1150 / 2900 Hz, e 400 / 1600
// / 2700, i 280 / 2250 / 2900, o 450 / 800 / 2830, u 325 / 700 / 2530; bandwidths 80 / 90 / 120
// Hz, the higher ones softer); the chord: the chord of the note played, every octave from 110 Hz
// to 3.5 kHz, narrow (Q 25). Band-pass filters (unity at their centres). What comes out follows
// what goes in, about 3 dB under it (glass takes a little): the two powers over about 0.3 s, the
// boost between 1 and 6 times (0 .. +15.5 dB; it starts where white noise over 20 Hz .. 20 kHz
// would put it, at most +9.5 dB): broadband grains come out about as loud, a tone right on a
// formant is not pushed past the rest.
// prepare() allocates nothing; real-time safe throughout (setColour works the filters out again).

#include "core/Scale.h"
#include "core/engine/Room.h"

#include <array>

namespace gss::dsp
{

class Glass
{
public:
    void prepare (int sampleRate) noexcept;
    void reset() noexcept;
    // Its colour; the chord's pitch classes (the chord colour).
    void setColour (GlassColour colour, const Key& key, const int* chordPcs, int chordCount) noexcept;
    void process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept;
    bool idle() const noexcept { return quiet; }

private:
    struct Band
    {
        double b0 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;  // (double: the low bands stay in tune at high rates)
        float gain = 0.0f, hz = 0.0f;
        double z1[2] {}, z2[2] {};
    };
    static constexpr int maxBands = 40;  // (2026-11-23: a chord of up to eight notes over five octaves)
    std::array<Band, maxBands> bands {};
    int numBands = 0;
    int sampleRate = 48000;
    float makeUp = 1.0f, makeUpNow = 1.0f, makeUpStep = 0.0f;  // (the colour's own estimate, ramped over 10 ms)
    double inPower = 0.0, outPower = 0.0, follow = 0.0;          // (what goes in and comes out, over about 0.3 s)
    float level = 1.0f;                                          // ... the boost they give
    GlassColour colourSetting = GlassColour::a;
    std::array<int, maxChordNotes> chordSetting { -1, -1, -1, -1, -1, -1, -1, -1 };
    bool configured = false;
    bool quiet = true;
    int silent = 0;
};

} // namespace gss::dsp
