#pragma once

// The panes' other kinds of glass (2026-11-09, ARCHITECTURE §12.16; prototypes proto/run_wild_demo.py
// and run_wild_demo2.py): what is sent through a pane comes out
// - talking: three sharp formants (bandwidths 90 / 110 / 150 Hz, the higher softer) gliding to a new
//   vowel (a i u e o ...) every eighth note (or quarter, sixteenth: the pane's tone), over the
//   first 35 % of it; as loud as it went in (the two powers over about 0.3 s);
// - frosted: a ghost of its spectrum (each bin's power, blurred a bin either way, held and dying
//   over 0.1 .. 1 s: the tone), with random phases (left and right apart: wider), 40 ms in; in
//   key, 85 % of the ghost's power moved to the nearest note of the key;
// - shattered: shards of it (15..40 ms, 1.5 ms edges) thrown 20 ms .. up to 0.6 s later (the tone),
//   anywhere left to right, +-4 dB, 45 % reversed, 20 % an octave up; while something comes in;
// - shifted: every partial moved by the same hertz (single sideband: an allpass Hilbert pair and a
//   complex oscillator), or by a new random amount (-250 .. +350 Hz) every 150 ms, gliding; in key,
//   the shifted sound's power moved to the nearest note of the key, frame by frame.
// Each adds to the outputs; prepare() allocates, the rest is real-time safe; idle when nothing
// comes in and nothing rings.

#include "core/Scale.h"
#include "core/dsp/RealFft.h"

#include <array>
#include <complex>
#include <cstdint>
#include <memory>
#include <vector>

namespace gss::dsp
{

class TalkGlass
{
public:
    void prepare (int sampleRate) noexcept;
    void reset() noexcept;
    // tone 0 .. 1: a vowel every quarter note (< 1/3), eighth, sixteenth (> 2/3). `beats`: the song's
    // beat (quarter notes) at the block's start; beatSamples: a beat's length.
    void process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count, double beats, double beatSamples,
                  float tone) noexcept;
    bool idle() const noexcept { return quiet; }

private:
    void coefficients (double beat, float tone) noexcept;
    struct Band
    {
        double b0 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, gain = 0.0;
        double z1[2] {}, z2[2] {};
    };
    std::array<Band, 3> bands {};
    int sampleRate = 48000;
    double inPower = 0.0, outPower = 0.0, follow = 0.0;
    float level = 1.0f;
    bool quiet = true;
    int silent = 0;
    int untilCoefficients = 0;  // (the coefficients every 32 samples, counted across calls: the same whatever the block size)
};

class FrostGlass
{
public:
    FrostGlass();
    ~FrostGlass();
    void prepare (int sampleRate);
    void reset() noexcept;
    // tone 0 .. 1: the ghost dying over 0.1 .. 1 s (0.5: 0.3 s); inKey: its power to the key's notes.
    void setSettings (float tone, bool inKey, const Key& key) noexcept;
    void process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept;
    bool idle() const noexcept { return quiet; }

private:
    void frame() noexcept;
    float random() noexcept;
    int sampleRate = 48000, n = 2048, hop = 512, bins = 1025;
    std::unique_ptr<RealFft> fft;
    std::vector<float> window, timeIn[2], timeOut, ola[2], ghost[2], blurred, moved;
    std::vector<std::complex<float>> spec;
    std::vector<int> toBin;
    std::vector<float> notes;  // (the key's notes, Hz: room for all, made in prepare)
    float decay = 0.9f, rise = 0.5f;
    float toneSetting = -1.0f;
    bool inKeySetting = false;
    Key keySetting {};
    int filled = 0, silentHops = 0;
    bool hopInput = false, quiet = true;
    std::uint64_t rng = 0x5eed;
};

class ShatterGlass
{
public:
    void prepare (int sampleRate);
    void reset() noexcept;
    // tone 0 .. 1: thrown up to 50 .. 600 ms later (0.5: 300 ms).
    void process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count, float tone) noexcept;
    bool idle() const noexcept { return quiet; }

private:
    struct Shard
    {
        int left = 0;       // samples still to play (0: free)
        int length = 0, at = 0;
        double from = 0.0;  // buffer position (absolute) of its first read
        double step = 1.0;  // read step (negative: reversed; 2: an octave up)
        float gainL = 0.0f, gainR = 0.0f;
        int edge = 1;
        int waiting = 0;    // samples before it begins
    };
    double uniform() noexcept;
    static constexpr int maxShards = 32;
    std::array<Shard, maxShards> shards {};
    std::vector<float> buffer[2];
    std::int64_t written = 0;
    int size = 1, sampleRate = 48000;
    double untilNext = 0.0, follow = 0.0;
    bool quiet = true;
    int silent = 0;
    std::uint64_t rng = 0x5ad;
};

class ShiftGlass
{
public:
    void prepare (int sampleRate);
    void reset() noexcept;
    // hz: the shift (fixed); random: a new one every 150 ms instead; inKey: then into the key.
    void setSettings (float hz, bool random, bool inKey, const Key& key) noexcept;
    void process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept;
    bool idle() const noexcept { return quiet; }

private:
    struct Allpass
    {
        double a = 0.0;
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
        double step (double x) noexcept
        {
            const double y = a * (x + y2) - x2;
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
            return y;
        }
    };
    struct Hilbert
    {
        std::array<Allpass, 4> re, im;
        double delayed = 0.0;
    };
    void intoKey (float* left, float* right, int count) noexcept;
    std::array<Hilbert, 2> hilbert {};
    int sampleRate = 48000;
    double phase = 0.0, hzNow = 150.0, hzTarget = 150.0, untilNew = 0.0;
    float hzSetting = 150.0f;
    bool randomSetting = false, inKeySetting = false;
    Key keySetting {};
    bool quiet = true;
    int silent = 0;
    std::uint64_t rng = 0x5f1f7;
    // In key: a short-time spectrum (4096 at 48 kHz, an eighth a hop), each peak and the bins up to
    // the valleys either side moved to the nearest note of the key, phase carried on.
    std::unique_ptr<RealFft> fft;
    int n = 4096, hop = 512, bins = 2049, filled = 0;
    std::int64_t frames = 0;
    std::vector<float> window, timeIn[2], timeOut, ola[2], wet[2], mag;
    std::vector<std::complex<float>> spec, moved;
    std::vector<float> notesHz;
};

} // namespace gss::dsp
