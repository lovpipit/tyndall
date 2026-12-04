#pragma once

// Per-grain glitches (2026-11-09; ARCHITECTURE §12.12-12.13, prototype proto/run_wild_demo.py): a
// source's grains each roll their own dice, a fixed number of draws per glitch that is on (none
// for a glitch that is off, so a source without glitches draws, and sounds, as before):
// - ratchet: the grain becomes a piece (60 ms, or shorter: its own length, 90 % of the step) played
//   2..8 times on 1/32 notes (60 %) or 1/64 notes, each 0.88 of the last, a little left and right
//   in turn (one grain holding its repeats: no more of the pool);
// - crush: held every 3..28 samples (log-even; no filter, so it folds back) and kept to 4..9 bits
//   of its own peak;
// - zip: it sweeps 7..19 semitones up or down over its life (0.12..0.3 s), quicker towards its
//   end (f^1.6), heard to its end (a short fade-out) and as much energy as an untouched grain; it
//   reads back into what its source has already played, its read ending where an untouched
//   grain's would (its source rendered no further ahead).
// - jump (2026-11-09, the user's choice: recent): it reads from up to 1.5 s before where it would,
//   in what its source has played this note (and its ring still holds), and sits anywhere left to
//   right (the order of what was played broken up); not the attacks' plain buffers.
// In key (2026-11-09, batch 4; prototypes proto/run_wild_demo2.py): the zip runs 3..6 scale steps
// up or down instead of sliding (each step's rate the note's scale's, quicker towards its end); the
// crush samples exactly k times a period of the note played (P / k apart, read between samples;
// 6..10 bits): what it folds back lands on the note's harmonics.
// A ratcheted grain does not also sweep; crush goes with either; jump with any.

#include <algorithm>
#include <array>
#include <cmath>

namespace gss
{

struct GrainGlitch
{
    float ratchet = 0.0f;  // chances, 0 .. 1
    float crush = 0.0f;
    float zip = 0.0f;
    float jump = 0.0f;
    bool crushInKey = false, zipInKey = false;
    // (2026-11-23) In chord (with in key): the crush's period a chord note's, picked for each grain;
    // the zip's run through the chord's notes; the chord the voice's (GrainEngine::setChordTones),
    // without one as in key.
    bool crushInChord = false, zipInChord = false;
    bool operator== (const GrainGlitch&) const = default;
    bool on() const noexcept { return used().any(); }
    // In range (anything not finite: off).
    GrainGlitch used() const noexcept
    {
        const auto fit = [] (float v) { return std::isfinite (v) ? std::clamp (v, 0.0f, 1.0f) : 0.0f; };
        return { fit (ratchet), fit (crush), fit (zip), fit (jump), crushInKey, zipInKey, crushInKey && crushInChord, zipInKey && zipInChord };
    }

private:
    bool any() const noexcept { return ratchet > 0.0f || crush > 0.0f || zip > 0.0f || jump > 0.0f; }
};

namespace glitch
{
constexpr double ratchetPieceSec = 0.06;
constexpr int ratchetFewest = 2, ratchetMost = 8;
constexpr double ratchetDecay = 0.88;
constexpr double ratchetBalance = 0.3;  // (each repeat this far left, then right, of the grain's balance)
constexpr double ratchetLongestSec = 0.6;  // (fewer repeats past this: slow tempos)
constexpr double crushFewestSamples = 3.0, crushMostSamples = 28.0;
constexpr double crushFewestBits = 4.0, crushMostBits = 9.0;
constexpr double zipLeastSemitones = 7.0, zipMostSemitones = 19.0;
constexpr double zipShortestSec = 0.12, zipLongestSec = 0.3;
constexpr double zipCurve = 1.6;
constexpr double jumpMostSec = 1.5;
// The beat (a quarter note) the ratchet counts in, while the host gives none: 120 BPM; and the range.
constexpr double defaultBeatSec = 0.5, shortestBeatSec = 0.15, longestBeatSec = 2.0;

// Of a zipped grain's life, the share f read as far as: integral of 2^(s x^1.6 / 12) over [0, f]
// (s its sweep in semitones), by 8-point Gauss-Legendre (the integrand is smooth: within 1e-6).
inline double zipIntegral (double semitones, double f) noexcept
{
    static constexpr std::array<double, 4> x { 0.1834346424956498, 0.5255324099163290, 0.7966664774136267, 0.9602898564975363 };
    static constexpr std::array<double, 4> w { 0.3626837833783620, 0.3137066458778873, 0.2223810344533745, 0.1012285362903763 };
    f = std::clamp (f, 0.0, 1.0);
    if (f <= 0.0)
        return 0.0;
    const double c = semitones / 12.0, h = 0.5 * f;
    double sum = 0.0;
    for (std::size_t i = 0; i < x.size(); ++i)
        for (const double side : { -1.0, 1.0 })
        {
            const double u = h * (1.0 + side * x[i]);
            sum += w[i] * std::exp2 (c * std::pow (u, zipCurve));
        }
    return h * sum;
}
// How much further than its own course (output samples' worth of reading) a zipped grain of
// `length` samples reads by share f of its life.
inline double zipExtra (double semitones, double f, double length) noexcept
{
    return length * (zipIntegral (semitones, f) - std::clamp (f, 0.0, 1.0));
}
// The most a zipped grain reads, in its life's samples (the widest sweep up).
inline double zipMostRead() noexcept { return zipIntegral (zipMostSemitones, 1.0); }

// The zip in key: a run of `steps` scale steps (rates[j]: step j's read rate, 1 first), step j over
// [(j / (steps + 1))^(1 / 1.6), ((j + 1) / (steps + 1))^(1 / 1.6)) of its life (quicker towards its
// end, as the slide's f^1.6); how much it has read (share of its life) by share f.
constexpr int runFewestSteps = 3, runMostSteps = 6;
inline double runRead (double f, int steps, const double* rates) noexcept
{
    f = std::clamp (f, 0.0, 1.0);
    double read = 0.0;
    for (int j = 0; j <= steps; ++j)
    {
        const double from = std::pow (static_cast<double> (j) / (steps + 1), 1.0 / zipCurve);
        const double to = j < steps ? std::pow (static_cast<double> (j + 1) / (steps + 1), 1.0 / zipCurve) : 1.0;
        if (f <= from)
            break;
        read += (std::min (f, to) - from) * rates[j];
    }
    return read;
}

// A Tukey window: 1 in the middle, sin^2 up over the first `rise` of it and down over the last
// `fall` (the grain heard to its end).
inline double tukey (double u, double rise, double fall) noexcept
{
    constexpr double halfPi = 1.5707963267948966;
    if (u < rise)
        return std::pow (std::sin (halfPi * u / rise), 2.0);
    if (u > 1.0 - fall)
        return std::pow (std::cos (halfPi * (u - (1.0 - fall)) / fall), 2.0);
    return 1.0;
}
} // namespace glitch

} // namespace gss
