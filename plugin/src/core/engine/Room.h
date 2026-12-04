#pragma once

// The room's objects that take a share of each grain by where it is (stage 5e, 2026-11-08;
// PRODUCT_SPEC §18.4, the third processing stage): each grain (and tile) sends that share of
// itself (after its place's mix, before the voice's filter and envelope, which the sends go
// through as the grain does) to the object's processor, one for the whole instrument (the room
// keeps ringing across notes).
// - fog: the whole room, thicker the further back (core/dsp/Fog.h): a grain at depth z sends
//   sqrt (1 - e^(-4 thicken z^2)) of itself (thin near by: 4 % of its power at a tenth of the
//   depth, 63 % half way, nearly all at the back at full thickening). The send is the grain as
//   placed (its side, its level) before the distance's darkening (the fog is where it is).
// - sympathetic strings (core/dsp/Strings.h): a set of strings tuned to the key (or to the chord
//   of the note played) stretched across the room at a depth; grains near that depth set them
//   ringing (amount x a bell over the distance from it, 0.18 deep each way).
// - coloured glass, up to three panes (core/dsp/Glass.h): a pane at a place, of a size; a grain
//   inside it (fully within 70 % of its radius, fading out to its edge) passes through: that share
//   of it (the pane's density, at most 95 %) is coloured (a vowel's formants, or the chord's notes)
//   and the rest goes on as it was (the grain's own sound less that share). Overlapping panes take
//   their shares one after another; at least 5 % goes on as it was (the panes' shares scaled to
//   the rest), so a grain in two dense panes keeps its level.
// The fog and the strings take their shares of what goes on as it was (inside a pane, less).
// The attacks send nothing (they stay as they are). Off, nothing is sent and nothing computed.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gss
{

struct RoomFog
{
    float thicken = 0.0f;  // how fast it thickens with depth, 0 (none) .. 1
    float tail = 0.5f;     // its decay times 0.25 .. 4 times (0.5: 0.5 s at 120 Hz .. 7 s at 9 kHz)
    float inKey = 0.5f;    // how fast its tail moves into the key, 0 .. 1
    bool inChord = false;  // (2026-11-23) ... into the chord (the chord input's, else the key's triad on the note)
    bool operator== (const RoomFog&) const = default;
    bool on() const noexcept { return std::isfinite (thicken) && thicken > 0.0f; }
};

enum class StringTuning : std::uint8_t
{
    key,    // every note of the key, E2 .. E6
    chord   // only the strings of the chord of the note played take up energy (they ring on after)
};

struct RoomStrings
{
    float amount = 0.0f;  // 0 (none) .. 1
    float z = 0.7f;       // the depth they are stretched at
    StringTuning tuning = StringTuning::key;
    float decay = 0.5f;   // how long they ring: 0.3 .. 3 times (0.5: about 3 s at A3)
    bool operator== (const RoomStrings&) const = default;
    bool on() const noexcept { return std::isfinite (amount) && amount > 0.0f; }
};

enum class GlassColour : std::uint8_t
{
    a, e, i, o, u,  // a vowel's formants
    chord           // the chord of the note played, in every octave
};

// What kind of glass a pane is (2026-11-09, dsp/GlassTypes.h): coloured (the colour above), talking,
// frosted, shattered, shifted.
enum class GlassType : std::uint8_t
{
    colour,
    talk,
    frost,
    shatter,
    shift
};

struct GlassPane
{
    float density = 0.0f;  // 0 (none) .. 1 (95 % of a grain inside is coloured)
    float x = 0.0f, z = 0.5f;
    float size = 0.3f;     // its radius (x units; depth counted double)
    GlassColour colour = GlassColour::a;
    GlassType type = GlassType::colour;
    float tone = 0.5f;          // 0 .. 1: talk, how often a new vowel; frost, how long the ghost; shatter, how far
    float shiftHz = 150.0f;     // shift: by how much (-1000 .. 1000)
    bool shiftRandom = false;   // ... or a new random amount every 150 ms
    bool inKey = false;         // frost, shift: into the key
    bool operator== (const GlassPane&) const = default;
    bool on() const noexcept { return std::isfinite (density) && density > 0.0f; }
};

struct Room
{
    static constexpr int maxPanes = 3;
    RoomFog fog;
    RoomStrings strings;
    std::array<GlassPane, maxPanes> panes {};
    bool operator== (const Room&) const = default;
    bool on() const noexcept { return fog.on() || strings.on() || std::any_of (panes.begin(), panes.end(), [] (const GlassPane& p) { return p.on(); }); }
    // In range, and only what it uses (off: the default exactly).
    Room used() const noexcept
    {
        const auto fit = [] (float v, float lo, float hi, float d) { return std::isfinite (v) ? std::clamp (v, lo, hi) : d; };
        Room r;
        if (fog.on())
            r.fog = { fit (fog.thicken, 0.0f, 1.0f, 0.0f), fit (fog.tail, 0.0f, 1.0f, 0.5f), fit (fog.inKey, 0.0f, 1.0f, 0.5f), fog.inChord };
        if (strings.on())
            r.strings = { fit (strings.amount, 0.0f, 1.0f, 0.0f), fit (strings.z, 0.0f, 1.0f, 0.7f),
                          strings.tuning == StringTuning::chord ? StringTuning::chord : StringTuning::key, fit (strings.decay, 0.0f, 1.0f, 0.5f) };
        for (std::size_t i = 0; i < panes.size(); ++i)
            if (const GlassPane& p = panes[i]; p.on())
                r.panes[i] = { fit (p.density, 0.0f, 1.0f, 0.0f),
                               fit (p.x, -1.0f, 1.0f, 0.0f),
                               fit (p.z, 0.0f, 1.0f, 0.5f),
                               fit (p.size, 0.05f, 1.0f, 0.3f),
                               static_cast<int> (p.colour) <= static_cast<int> (GlassColour::chord) ? p.colour : GlassColour::a,
                               static_cast<int> (p.type) <= static_cast<int> (GlassType::shift) ? p.type : GlassType::colour,
                               fit (p.tone, 0.0f, 1.0f, 0.5f),
                               fit (p.shiftHz, -1000.0f, 1000.0f, 150.0f),
                               p.shiftRandom,
                               p.inKey };
        return r;
    }
};

namespace room
{
constexpr int fogSend = 0, stringsSend = 1, glassSend = 2;  // (the panes: glassSend + pane)
constexpr int numSends = glassSend + Room::maxPanes;

// How long the room sounds on after the last grain, seconds (what the host is told to keep
// rendering for after the release): the longest of the decays (60 dB) of the objects that are
// on, as their processors set them:
// - fog (dsp/Fog.cpp): 7 s at its top band, times 0.25 .. 4 (its tail);
// - strings (dsp/Strings.cpp): the lowest (E2) longest, 3 s x (f / 220 Hz)^-0.35, times
//   0.3 .. 3 (their decay);
// - frosted glass (dsp/GlassTypes.cpp): its ghost's power falls by e^-2 every 0.1 .. 1 s (its
//   tone), 60 dB after 3 ln 10 of those;
// - shattered glass: shards up to 40 ms long thrown up to 50 .. 600 ms later.
// The other panes and the attacks ring no longer than a grain.
inline double tailSeconds (const Room& room) noexcept
{
    const Room r = room.used();
    double longest = 0.0;
    if (r.fog.on())
        longest = std::max (longest, 7.0 * std::exp2 ((static_cast<double> (r.fog.tail) - 0.5) * 4.0));
    if (r.strings.on())
    {
        const double e2 = 440.0 * std::exp2 ((40 - 69) / 12.0);
        longest = std::max (longest, 3.0 * std::pow (e2 / 220.0, -0.35) * std::pow (10.0, static_cast<double> (r.strings.decay) - 0.5));
    }
    for (const GlassPane& p : r.panes)
        if (p.on() && p.type == GlassType::frost)
            longest = std::max (longest, 3.0 * std::log (10.0) * 0.1 * std::pow (10.0, static_cast<double> (p.tone)));
        else if (p.on() && p.type == GlassType::shatter)
            longest = std::max (longest, 0.05 + 0.55 * static_cast<double> (p.tone) + 0.04);
    return longest;
}

// The sends of the objects that are on (a bit each): the only ones anything is done for.
inline unsigned activeSends (const Room& r) noexcept
{
    unsigned mask = (r.fog.on() ? 1u << fogSend : 0u) | (r.strings.on() ? 1u << stringsSend : 0u);
    for (int i = 0; i < Room::maxPanes; ++i)
        if (r.panes[static_cast<std::size_t> (i)].on())
            mask |= 1u << (glassSend + i);
    return mask;
}

// The share (amplitude) of a grain at (x, z) each object takes (out: numSends values), and
// (dry) how much of it goes on as it was (the panes' shares taken out: their sends are of the
// grain as it was, so out[pane] = share / dry); a bit per object that takes any.
inline unsigned sendsAt (const Room& r, float x, float z, float* out, float& dry) noexcept
{
    unsigned mask = 0;
    dry = 1.0f;
    for (int k = 0; k < numSends; ++k)
        out[k] = 0.0f;
    const float zz = std::clamp (z, 0.0f, 1.0f);
    if (r.fog.on() && zz > 0.0f)
    {
        const float s = std::sqrt (std::max (0.0f, 1.0f - std::exp (-4.0f * r.fog.thicken * zz * zz)));
        if (s > 1.0e-3f)
        {
            out[fogSend] = s;
            mask |= 1u << fogSend;
        }
    }
    if (r.strings.on())
    {
        const float d = (zz - r.strings.z) / 0.18f;
        const float s = r.strings.amount * std::exp (-d * d);
        if (s > 1.0e-3f)
        {
            out[stringsSend] = s;
            mask |= 1u << stringsSend;
        }
    }
    float shares[Room::maxPanes] {};
    float taken = 0.0f;
    bool coloured = true;  // (2026-11-09: only coloured panes: as before)
    for (int i = 0; i < Room::maxPanes; ++i)
        if (const GlassPane& p = r.panes[static_cast<std::size_t> (i)]; p.on())
        {
            const float dx = x - p.x, dz = 2.0f * (zz - p.z), radius = std::max (0.05f, p.size);
            const float dist = std::sqrt (dx * dx + dz * dz);
            const float inside = std::clamp ((radius - dist) / (0.3f * radius), 0.0f, 1.0f);
            const float share = std::min (0.95f, p.density) * inside;
            if (share > 1.0e-3f)
            {
                shares[i] = share;
                dry *= 1.0f - share;
                taken += share;
                coloured = coloured && p.type == GlassType::colour;
            }
        }
    if (taken > 0.0f && ! coloured)
    {
        // (2026-11-09) The other kinds: talking and shifted glass by power (no dip at its edge); the
        // ghost and the shards added to the grain, its part through the frost kept at 1 - 0.6 share.
        dry = 1.0f;
        float wet[Room::maxPanes] {};
        for (int i = 0; i < Room::maxPanes; ++i)
            if (const float s = shares[i]; s > 0.0f)
            {
                const GlassType t = r.panes[static_cast<std::size_t> (i)].type;
                const bool byPower = t == GlassType::talk || t == GlassType::shift;
                dry *= byPower ? std::sqrt (1.0f - s) : t == GlassType::frost ? 1.0f - 0.6f * s : 1.0f - s;
                wet[i] = byPower ? std::sqrt (s) : s;
            }
        if (dry < 0.05f)
        {
            // (panes taking nearly all of it: at least 5 % as it was, the wets within the rest)
            float sum = 0.0f;
            for (float w : wet)
                sum += w;
            if (sum > 0.95f)
                for (float& w : wet)
                    w *= 0.95f / sum;
            dry = 0.05f;
        }
        for (int i = 0; i < Room::maxPanes; ++i)
            if (wet[i] > 0.0f)
            {
                out[glassSend + i] = wet[i] / dry;
                mask |= 1u << (glassSend + i);
            }
    }
    else if (taken > 0.0f)
    {
        // (the panes take 1 - dry between them, in proportion to their shares; dry at least 5 %)
        dry = std::max (dry, 0.05f);
        const float scale = (1.0f - dry) / taken;
        for (int i = 0; i < Room::maxPanes; ++i)
            if (shares[i] > 0.0f)
            {
                out[glassSend + i] = shares[i] * scale / dry;
                mask |= 1u << (glassSend + i);
            }
    }
    return mask;
}

inline unsigned sendsAt (const Room& r, float x, float z, float* out) noexcept
{
    float dry = 1.0f;
    return sendsAt (r, x, z, out, dry);
}
} // namespace room
} // namespace gss
