#pragma once

// ENVELOPE's line and EACH GRAIN's window (2026-11-30, docs/art/envelope_grain_views.html; the
// user: "两个都选 B"). Small pictures of what the knobs beside them do, in the plug-in's own
// material: lines of beads, lit in the warm light; no numbers, no axes. Drawn in software on both
// views (small, and repainted only while something moves).

#include "core/engine/GrainEngine.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <random>
#include <vector>

namespace gssui
{

// Under ENVELOPE's knobs: the note's level over its life as a line of beads (Attack, Decay and
// Release as wide as the logarithm of their times, Sustain a fixed stretch; straight lines, as the
// engine's envelope is), lit as far as the sounding note has come, a bright bead there; at its
// start a short upright shadow: how high a soft press reaches (Velocity's depth).
class EnvelopeLine final : public juce::Component
{
public:
    struct Shape
    {
        double attack = 0.02, decay = 0.0, release = 0.5;  // seconds
        float sustain = 1.0f;                              // 0..1
        float velocity = 0.5f;                             // the depth, 0..1
        bool operator== (const Shape& o) const noexcept
        {
            return attack == o.attack && decay == o.decay && release == o.release && sustain == o.sustain && velocity == o.velocity;
        }
    };
    struct Note
    {
        bool sounding = false;  // a note is in its envelope (held or let go)
        double seconds = 0.0;   // how far into it
        bool released = false;  // let go: its level falling
        float level = 0.0f;     // its level now, 0..1
    };
    EnvelopeLine();
    // Each tick: what the knobs say (as heard) and where the latest note is.
    void set (const Shape& shape, const Note& note);
    void paint (juce::Graphics&) override;

    // Tests: the beads' places (component px) and the bright one's (x < 0: none).
    std::vector<juce::Point<float>> pointsForTests() const { return points(); }
    juce::Point<float> markForTests() const noexcept { return mark; }

private:
    struct Widths
    {
        float attack = 0.0f, decay = 0.0f, hold = 0.0f, release = 0.0f;
    };
    juce::Rectangle<float> lineArea() const noexcept;
    Widths widths() const noexcept;
    float levelAt (float x) const noexcept;  // x along the line (0 .. its width)
    std::vector<juce::Point<float>> points() const;
    float markAlong() const noexcept;        // where the note is along the line, < 0 none
    Shape shape;
    Note note;
    float releasedFrom = 1.0f;               // the level the note was let go at (as first seen)
    bool wasReleased = false;
    juce::Point<float> mark { -1.0f, -1.0f };
};

// EACH GRAIN's window (open) and its header (folded): one grain's envelope as the shape and Skew
// make it, the reach of Skew rnd a faint shadow round its peak; while a note sounds, grains drawn
// from the random amounts as it draws them, each lit for a moment and fading (longer or shorter:
// Length rnd; higher or lower: Volume rnd; reversed ones in the cool light, read backwards, their
// envelope as any; an octave up or down: a little above or below), and under them a row of beads,
// left to right, each grain lit where it is placed (Pan rnd).
class GrainGlimpse final : public juce::Component
{
public:
    struct Look
    {
        gss::GrainEnvelope shape = gss::GrainEnvelope::smooth;
        float skew = 0.0f, skewRandom = 0.0f;    // -1..1, 0..2 (as GrainSettings, Total random in)
        float lengthJitter = 0.0f;               // 0..0.9
        float volumeDb = 0.0f;                   // +- dB
        float pan = 0.0f, reverse = 0.0f, octave = 0.0f;  // 0..1
        bool operator== (const Look& o) const noexcept
        {
            return shape == o.shape && skew == o.skew && skewRandom == o.skewRandom && lengthJitter == o.lengthJitter && volumeDb == o.volumeDb && pan == o.pan
                && reverse == o.reverse && octave == o.octave;
        }
    };
    GrainGlimpse();
    // Each tick: what the knobs say (as heard), whether a note sounds, the time (s).
    void set (const Look& look, bool sounding, double now);
    void paint (juce::Graphics&) override;  // the window: cut in, the grain, its shadows, the pan row
    // The folded section's header: the same grains, small, sitting on `line` (the caller's
    // coordinates), at `alpha`. Nothing while no grain is alive.
    void paintLine (juce::Graphics&, juce::Rectangle<float> line, float alpha) const;
    // Grains alive (the folded header is repainted while so).
    bool moving() const noexcept { return ! ghosts.empty(); }
    int ghostsForTests() const noexcept { return static_cast<int> (ghosts.size()); }

    static constexpr double life = 0.9;  // a grain's light, born to gone (s)

private:
    struct Ghost
    {
        double born = 0.0;
        float skew = 0.0f, length = 1.0f, gain = 1.0f, pan = 0.0f, place = 0.5f;
        bool reverse = false;
        int octave = 0;
    };
    float alphaOf (const Ghost& g) const noexcept;
    // One grain's envelope as beads over `area` (its bottom the floor, its top the peak).
    void grainBeads (juce::Graphics&, juce::Rectangle<float> area, float skew, bool cool, float alpha, float bead) const;
    Look look;
    std::vector<Ghost> ghosts;
    double now = 0.0, nextBirth = 0.0;
    std::minstd_rand rng { 0x7a11u };
};

} // namespace gssui
