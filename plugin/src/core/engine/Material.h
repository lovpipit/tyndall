#pragma once

// Each layer's own material (stage 5c, 2026-11-08; PRODUCT_SPEC §18.4, the first of the three
// processing stages): how its partials are reworked before its grains take them. Per layer
// (Classic: the whole sound's), off by default. In the order they act:
// - stretch: the partials pressed together (< 0) or pulled apart (> 0) about the frame's lowest
//   strong partial (its fundamental, for pitched material), by a power of their ratio to it; in
//   key, then snapped into the key again as strongly as the snap is set (pulled apart into other
//   notes of the key, not out of it); free (2026-11-08, the user: both), left where the stretch
//   puts them (out of tune: metallic, bell-like);
// - strip: each frame's partials ranked by loudness; skeleton keeps the loudest (and less of the
//   noise), shadow takes the loudest away (the rest and the noise stay); the amount how far;
// - excite: harmonics of the strong partials added (2 .. 8 times their frequency, fainter going
//   up), only those landing on a note of the key (within a third of a semitone; snapped onto it
//   as strongly as the snap is set); none below a partial (no root added).
// The layer streams apply them (LayerStream) and the tiles (TileEngine), with the same rules
// (partialSemis, harmonicHz).
// Only what it uses: off, nothing is computed and the streams render exactly as before.

#include "core/Scale.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gss
{

enum class Strip : std::uint8_t
{
    none,
    skeleton,
    shadow
};

struct LayerMaterial
{
    float stretch = 0.0f;      // -1 pressed together .. 1 pulled apart
    bool stretchInKey = true;  // snapped into the key again (false: free, out of tune)
    Strip strip = Strip::none;
    float stripAmount = 0.5f;  // 0 .. 1
    float excite = 0.0f;       // 0 .. 1
    // (2026-11-23) The exciter's notes the chord's (Instrument::chordOf: the chord input's, else
    // the key's triad on the note) instead of the key's; chordPcs: that chord (set per voice).
    bool exciteInChord = false;
    std::uint16_t chordPcs = 0;
    bool operator== (const LayerMaterial&) const = default;
    bool stretches() const noexcept { return std::isfinite (stretch) && stretch != 0.0f; }
    bool strips() const noexcept { return strip != Strip::none && std::isfinite (stripAmount) && stripAmount > 0.0f; }
    bool excites() const noexcept { return std::isfinite (excite) && excite > 0.0f; }
    bool on() const noexcept { return stretches() || strips() || excites(); }
    // In range, and only what it uses (off: the default exactly).
    LayerMaterial used() const noexcept
    {
        LayerMaterial m;
        if (stretches())
        {
            m.stretch = std::clamp (stretch, -1.0f, 1.0f);
            m.stretchInKey = stretchInKey;
        }
        if (strips())
        {
            m.strip = strip;
            m.stripAmount = std::clamp (stripAmount, 0.0f, 1.0f);
        }
        if (excites())
        {
            m.excite = std::clamp (excite, 0.0f, 1.0f);
            m.exciteInChord = exciteInChord;
            m.chordPcs = static_cast<std::uint16_t> (chordPcs & 0x0fffu);  // (in chord, or snapped to the chord: Instrument::withChord)
        }
        return m;
    }
};

namespace material
{
// The stretch's exponent: a partial n times the reference goes to n^(1 + e) times it (at the
// ends, the 8th harmonic about 9 semitones up, or 9 down).
inline float stretchExponent (float stretch) noexcept { return 0.25f * std::clamp (stretch, -1.0f, 1.0f); }

// The partials within this many dB of the frame's loudest count as strong (the stretch's
// reference, the exciter's sources).
constexpr float strongDb = 30.0f;

// A partial's gain by the strip, `below` dB under the frame's loudest (>= 0), a 6 dB knee.
inline float stripGain (Strip strip, float amount, float below) noexcept
{
    const float a = std::clamp (amount, 0.0f, 1.0f);
    if (strip == Strip::skeleton)
    {
        // (kept within 48 dB of the loudest at the least, 6 dB at the most)
        const float reach = 48.0f - 42.0f * a;
        return std::clamp (1.0f + (reach - below) / 6.0f, 0.0f, 1.0f);
    }
    if (strip == Strip::shadow)
    {
        // (the loudest taken away: within 3 dB of it at the least, 30 dB at the most)
        const float reach = 3.0f + 27.0f * a;
        const float loud = std::clamp (1.0f + (reach - below) / 6.0f, 0.0f, 1.0f);
        return 1.0f - std::min (1.0f, 2.0f * a) * loud;
    }
    return 1.0f;
}

// The unpitched share's gain by the strip (the skeleton has less noise).
inline float stripNoise (Strip strip, float amount) noexcept
{
    return strip == Strip::skeleton ? 1.0f - std::clamp (amount, 0.0f, 1.0f) : 1.0f;
}

// The exciter's harmonics: up to the n-th (2 at the least, 8 at the most) ...
constexpr int maxHarmonic = 8;
inline int harmonics (float excite) noexcept
{
    return excite > 0.0f ? std::clamp (2 + static_cast<int> (std::ceil (6.0f * std::clamp (excite, 0.0f, 1.0f) - 1.0e-4f)), 2, maxHarmonic) : 1;
}
// ... each at this amplitude of its partial.
inline float harmonicGain (int h, float excite) noexcept
{
    return h < 2 ? 0.0f : 0.55f * std::clamp (excite, 0.0f, 1.0f) * std::pow (static_cast<float> (h - 1), -0.8f);
}
// (landing on a note of the key: within this many semitones of it)
constexpr float inKeySemitones = 0.35f;

// Where a pitched partial goes, in semitones from its measured pitch `midi`: its snap
// (correction x snap), its stretch (`stretchSemis`, 0 for none) and, in key, snapped again as
// strongly; `toPc` the pitch class whose diatonic shift it takes (the note it lands on in key,
// its own note otherwise).
inline float partialSemis (float midi, float correction, int pc, float snap, float stretchSemis, bool inKey, const Key& key, int& toPc) noexcept
{
    float target = midi + snap * correction;
    toPc = pc;
    if (stretchSemis != 0.0f && std::isfinite (stretchSemis))
    {
        const float moved = target + stretchSemis;
        if (inKey)
        {
            const int note = snapMidi (moved, key);
            target = moved + snap * (static_cast<float> (note) - moved);
            toPc = ((note % 12) + 12) % 12;
        }
        else
            target = moved;
    }
    return target - midi;
}

// A frame's lowest strong partial (Hz; 0: none) from its regions' frequencies, pitch classes
// (unsnapped: not partials) and pitched energies, `strong` the least energy that counts.
inline float lowestStrong (const float* hz, const std::int8_t* pc, const float* energy, int count, float strong) noexcept
{
    if (! (strong > 0.0f))
        return 0.0f;
    for (int i = 0; i < count; ++i)
        if (pc[i] >= 0 && hz[i] > 0.0f && energy[i] >= strong)
            return hz[i];
    return 0.0f;
}

// The stretch's reference for a frame: the frame before's lowest strong partial (`before`, 0:
// none) where this frame still has it (its partial within a semitone of it, 40 dB of the
// loudest), else this frame's own (so it does not flip from frame to frame; only what the two
// frames hold counts, not what was worked out before).
inline float stretchReference (const float* hz, const std::int8_t* pc, const float* energy, int count, float loudest, float before) noexcept
{
    if (! (loudest > 0.0f))
        return 0.0f;
    if (before > 0.0f)
    {
        float reference = 0.0f, best = 0.06f;
        for (int i = 0; i < count; ++i)
            if (pc[i] >= 0 && hz[i] > 0.0f && energy[i] >= loudest * 1.0e-4f)
                if (const float off = std::abs (hz[i] / before - 1.0f); off < best)
                {
                    best = off;
                    reference = hz[i];
                }
        if (reference > 0.0f)
            return reference;
    }
    return lowestStrong (hz, pc, energy, count, loudest * std::pow (10.0f, -0.1f * strongDb));
}

// The stretch of a partial at `hz` about `referenceHz` (semitones; 0 without a reference).
inline float stretchSemis (float hz, float referenceHz, float exponent) noexcept
{
    return referenceHz > 0.0f && hz > 0.0f && exponent != 0.0f ? 12.0f * exponent * std::log2 (hz / referenceHz) : 0.0f;
}

// The h-th harmonic of a partial heard at `outHz` (its bend, `bendRatio`, in it): the frequency it
// is added at (onto its note of the key as strongly as the snap is set), or 0 when it does not
// land on a note of the key (the bend left out of the test) or lies at `limitHz` or above.
// (2026-11-23: pcs, if any, the notes it lands on instead of the key's: the chord's)
inline float harmonicHz (float outHz, int h, float snap, float bendRatio, const Key& key, float limitHz, std::uint16_t pcs = 0) noexcept
{
    const float up = outHz * static_cast<float> (h);
    if (! (up > 0.0f) || ! (up < limitHz) || ! (bendRatio > 0.0f))
        return 0.0f;
    const float midiUp = 69.0f + 12.0f * std::log2 (up / bendRatio / 440.0f);
    const float note = std::nearbyint (midiUp);
    const int pc = ((static_cast<int> (note) % 12) + 12) % 12;
    if (std::abs (midiUp - note) > inKeySemitones || ! (pcs != 0 ? ((pcs >> pc) & 1u) != 0u : key.contains (pc)))
        return 0.0f;
    return up * std::exp2 (snap * (note - midiUp) / 12.0f);
}
} // namespace material

} // namespace gss
