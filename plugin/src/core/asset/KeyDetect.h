#pragma once

// The sample's own key and how to align it to the target key before snapping (PRODUCT_SPEC §3,
// prototype proto/gss/keydetect.py). Load time only (allocates, may start threads).
//
// Detection: a peak-energy pitch-class profile (16384-point Hann STFT, hop 4096, stereo powers
// added before peak picking, peaks in 60 .. 4000 Hz at 5 % of the frame's largest or more,
// parabolic on log magnitude, energy = magnitude squared, by nearest MIDI note) correlated with
// the 24 Krumhansl-Kessler major / minor profiles. Confident when the best correlation is at
// least 0.75 and 0.05 above the best key with a different set of notes (the relative major /
// minor shares the best one's notes, so it is not the runner-up). Not confident: the sample is
// snapped as it is (no shift), and the user is told.
//
// Alignment: semitones the sample moves (in its own key) before it lands on the target key's
// nearest notes, target = snapMidi (snapMidi (midi, source) + shift, target key).

#include "core/Scale.h"

#include <array>
#include <atomic>

namespace gss
{

struct KeyGuess
{
    static constexpr double confidentR = 0.75, confidentMargin = 0.05;
    Key key { 0, Mode::major };
    double r = 0.0;
    Key runnerUp { 0, Mode::major };  // the best key whose notes differ
    double runnerUpR = 0.0;
    bool confident() const noexcept { return r >= confidentR && r - runnerUpR >= confidentMargin; }
};

enum class AlignMode : std::uint8_t
{
    relative,  // the shift whose notes are the target's (F minor -> C major: +4, A minor); else tonic
    tonic,     // tonic onto tonic (the major / minor colour may change)
    none       // snapped as it is
};

// The profile, normalised to sum 1 (all zero without peaks). Channels planar, 1 or 2.
std::array<double, 12> pitchClassProfile (const float* const* channels, int numChannels, int numSamples, int sampleRate,
                                          int threads = 1, const std::atomic<bool>* cancel = nullptr);
// The best key for a profile (major and minor only), and its runner-up. A flat or empty
// profile gives r = 0 (not confident).
KeyGuess guessKey (const std::array<double, 12>& profile) noexcept;
KeyGuess detectKey (const float* const* channels, int numChannels, int numSamples, int sampleRate, int threads = 1,
                    const std::atomic<bool>* cancel = nullptr);
// Semitones in [-6, 5] to move a sample in `source` before snapping it to `target`.
int alignShift (const Key& source, const Key& target, AlignMode mode) noexcept;

} // namespace gss
