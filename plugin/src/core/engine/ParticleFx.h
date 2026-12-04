#pragma once

// Each layer's particle stage (stage 5d, 2026-11-08; PRODUCT_SPEC §18.4, the second of the three
// processing stages): what each grain (and tile) is given at its birth. Per layer (Classic: the
// whole sound's), off by default.
// - dispersion: the layer's frequencies arrive one after another, each sub-band of it late by up
//   to `disperseSec` (it reads where the playhead was that long ago and begins that much later),
//   low first, high first, or in an order drawn at random for each note (bands in the same part
//   of the spectrum together: twelve zones from 40 Hz to 16 kHz, so the grains' few wide bands and
//   the tiles' many narrow ones come in alike). Needs bands: a grain shape above 0. From each
//   note on (a strum is a note's).
// - prism: copies of the layer's pitched share moved by a chord's scale steps (a third and a
//   fifth, ...), each a cloud of its own beside the layer's (the first to the left, the second to
//   the right, a third behind), `prismWidth` apart, a little later (10 ms a copy), as dense as
//   `prismAmount` (each grain of a copy kept with that chance); the layer and its copies together
//   as loud as the layer alone (1 / sqrt (1 + copies x amount) each). The grains' copies are
//   streams of their own (allocated when a prism is wanted); the tiles each draw their copies.
// The Doppler shift is the motion's (GrainMotion::doppler, Placement.h); its rule is here too.
// The attacks take none of it.
// Only what it uses: off, the engines render exactly as before.

#include "core/engine/Placement.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gss
{

enum class DisperseOrder : std::uint8_t
{
    random,
    lowFirst,
    highFirst
};

enum class PrismChord : std::uint8_t
{
    off,
    thirdFifth,        // +2, +4 scale steps
    fifthOctave,       // +4, +7
    thirdOctave,       // +2, +7
    lowOctaveFifth,    // -7, +4
    thirdFifthOctave,  // +2, +4, +7
    // (2026-11-23, the user: "a mode that plays the MIDI chord it is sent") The chord: the notes
    // held on the chord input (else the key's triad on the note played), in semitones above the
    // note (chordSemis, each voice's own: Instrument::chordCopies), three copies.
    chord
};

struct LayerParticle
{
    float disperseSec = 0.0f;  // 0 .. particle::maxDisperseSec
    DisperseOrder order = DisperseOrder::random;
    PrismChord prism = PrismChord::off;
    float prismWidth = 0.5f;   // 0 .. 1
    float prismAmount = 0.5f;  // 0 .. 1
    std::array<std::int8_t, 3> chordSemis {};  // (chord) each copy's semitones above the note played
    bool operator== (const LayerParticle&) const = default;
    bool disperses() const noexcept { return std::isfinite (disperseSec) && disperseSec > 0.0f; }
    bool prisms() const noexcept
    {
        return prism != PrismChord::off && static_cast<int> (prism) <= static_cast<int> (PrismChord::chord);
    }
    bool on() const noexcept { return disperses() || prisms(); }
    // In range, and only what it uses (off: the default exactly).
    LayerParticle used() const noexcept;
};

namespace particle
{
constexpr double maxDisperseSec = 0.3;
constexpr int maxPrismVoices = 3;
constexpr double prismLagSec = 0.010;  // each copy this much later than the one before
constexpr int zones = 12;

// The copies a chord makes, and copy j's scale steps.
inline int prismVoices (PrismChord c) noexcept
{
    switch (c)
    {
        case PrismChord::thirdFifth:
        case PrismChord::fifthOctave:
        case PrismChord::thirdOctave:
        case PrismChord::lowOctaveFifth: return 2;
        case PrismChord::thirdFifthOctave:
        case PrismChord::chord: return 3;
        case PrismChord::off:
        default: return 0;
    }
}

// (the chord's: the key's triad and octave, where steps are asked of it)
inline int prismSteps (PrismChord c, int j) noexcept
{
    static constexpr std::array<std::array<int, 3>, 6> steps { { { 0, 0, 0 }, { 2, 4, 0 }, { 4, 7, 0 }, { 2, 7, 0 }, { -7, 4, 0 }, { 2, 4, 7 } } };
    const auto i = static_cast<std::size_t> (std::clamp (static_cast<int> (c), 0, 5));
    return j >= 0 && j < prismVoices (c) ? steps[i][static_cast<std::size_t> (j)] : 0;
}

// The copies each layer's streams have room for (the grains': a stream per copy, allocated only for
// the layers whose chord has them).
using PrismCopies = std::array<std::uint8_t, 16>;
inline PrismCopies everyLayer (int copies) noexcept
{
    PrismCopies c {};
    c.fill (static_cast<std::uint8_t> (std::clamp (copies, 0, maxPrismVoices)));
    return c;
}
inline int mostCopies (const PrismCopies& c) noexcept
{
    int most = 0;
    for (const auto n : c)
        most = std::max (most, static_cast<int> (n));
    return most;
}

// The tiles' tables of the copies' steps: one per interval any chord uses.
constexpr std::array<int, 4> prismIntervals { 2, 4, 7, -7 };
inline int prismTable (int steps) noexcept
{
    for (std::size_t i = 0; i < prismIntervals.size(); ++i)
        if (prismIntervals[i] == steps)
            return static_cast<int> (i);
    return 0;
}

// Copy j's cloud: the layer's moved aside (left, right, behind) by the width.
inline GrainPlace prismPlace (const GrainPlace& layer, const LayerParticle& p, int j) noexcept
{
    const float w = std::clamp (std::isfinite (p.prismWidth) ? p.prismWidth : 0.5f, 0.0f, 1.0f);
    GrainPlace c = layer;
    const auto reflect = [] (float v, float lo, float hi) {
        for (int i = 0; i < 4 && (v < lo || v > hi); ++i)
            v = v < lo ? 2.0f * lo - v : 2.0f * hi - v;
        return std::clamp (v, lo, hi);
    };
    if (j == 0)
        c.x = reflect (layer.x - 0.9f * w, -1.0f, 1.0f);
    else if (j == 1)
        c.x = reflect (layer.x + 0.9f * w, -1.0f, 1.0f);
    else
        c.z = reflect (layer.z + 0.35f * w, 0.0f, 1.0f);
    return c;
}

// The chance each grain (tile) of a copy is kept, and the gain the layer and its copies all take.
inline float prismKeep (const LayerParticle& p) noexcept
{
    return p.prisms() ? std::clamp (std::isfinite (p.prismAmount) ? p.prismAmount : 0.5f, 0.0f, 1.0f) : 0.0f;
}
inline float prismGain (const LayerParticle& p, int copies = maxPrismVoices) noexcept
{
    const int n = std::min (std::max (0, copies), prismVoices (p.prism));
    return p.prisms() && n > 0 ? 1.0f / std::sqrt (1.0f + static_cast<float> (n) * prismKeep (p)) : 1.0f;
}

// A place along frequency (0 at 40 Hz .. 1 at 16 kHz): the dispersion's (2026-11-25: the spectral
// motion's own is in the sample's range, placement::spectralPlace).
inline float bandPlace (double hz) noexcept
{
    return static_cast<float> (std::clamp (std::log (std::max (1.0, hz) / 40.0) / std::log (400.0), 0.0, 1.0));
}

// How late a band at `place` comes (seconds): low first, high first, or its zone's draw for this
// note and layer.
inline double disperseLag (const LayerParticle& p, float place, std::uint64_t noteSeed, int layer) noexcept
{
    if (! p.disperses())
        return 0.0;
    const double most = std::clamp (static_cast<double> (p.disperseSec), 0.0, maxDisperseSec);
    const double x = std::clamp (static_cast<double> (place), 0.0, 1.0);
    switch (p.order)
    {
        case DisperseOrder::lowFirst: return most * x;
        case DisperseOrder::highFirst: return most * (1.0 - x);
        case DisperseOrder::random:
        default:
        {
            const int zone = std::min (zones - 1, static_cast<int> (x * zones));
            return most * placement::seedOf (noteSeed ^ (0x5d1e7ull * static_cast<std::uint64_t> (layer + 1)), static_cast<std::uint64_t> (zone) + 977u);
        }
    }
}
} // namespace particle
using PrismCopies = particle::PrismCopies;

// A note's particle stage as a voice starts it: each layer's (count of them), the note's seed (the
// dispersion's random order: the same through a restart's voice) and how far into the note the
// voice begins (a restart's: its late bands are already in, not coming in again).
struct NoteParticles
{
    const LayerParticle* layers = nullptr;
    int count = 0;
    std::uint64_t seed = 0;
    double elapsedSec = 0.0;
};

inline LayerParticle LayerParticle::used() const noexcept
{
    LayerParticle p;
    if (disperses())
    {
        p.disperseSec = static_cast<float> (std::min (static_cast<double> (disperseSec), particle::maxDisperseSec));
        p.order = static_cast<int> (order) <= static_cast<int> (DisperseOrder::highFirst) ? order : DisperseOrder::random;
    }
    if (prisms())
    {
        p.prism = prism;
        p.prismWidth = std::clamp (std::isfinite (prismWidth) ? prismWidth : 0.5f, 0.0f, 1.0f);
        p.prismAmount = std::clamp (std::isfinite (prismAmount) ? prismAmount : 0.5f, 0.0f, 1.0f);
        if (prism == PrismChord::chord)
            for (std::size_t j = 0; j < chordSemis.size(); ++j)
                p.chordSemis[j] = static_cast<std::int8_t> (std::clamp (static_cast<int> (chordSemis[j]), -36, 36));
    }
    return p;
}

} // namespace gss
