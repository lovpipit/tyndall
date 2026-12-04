#pragma once

// Modulation (S3-7, PRODUCT_SPEC §10): the sources' signals, worked out once per block on the
// audio thread (nothing allocated): 4 LFOs (sine, triangle, square, random steps, smooth
// random; free in Hz or a note value of the song's tempo; started again by every note or
// running free), 2 envelopes (ADSR, every note), 8 macros, velocity, mod wheel, aftertouch, the
// key, pitch bend. The matrix (16 slots: source, target, depth) adds each target's share up in
// its parameter's 0..1 range. The random shapes: each LFO its own sequence (seed; 2026-11-13:
// they all drew the same one, so two of them at one rate moved as one).
// (2026-11-28, docs/art/mod_drunk_polarity.html) Random each: every route of the LFO its own
// sequence (a route by its slot); Drunk, on any random shape: each step near the one before.
// A route's two ends: where the target goes from the control when its source is at its lowest
// and at its highest (offset + depth x the source's value; routeEnds / routeFromEnds).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gssmod
{

enum class Source : int
{
    none,
    lfo1, lfo2, lfo3, lfo4,
    env1, env2,
    macro1, macro2, macro3, macro4, macro5, macro6, macro7, macro8,
    velocity, modWheel, aftertouch, key, pitchBend,
    count
};
constexpr int numSources = static_cast<int> (Source::count);
constexpr int numLfos = 4, numEnvelopes = 2, numMacros = 8, numSlots = 16;
constexpr const char* sourceNames[numSources] { "None", "LFO 1", "LFO 2", "LFO 3", "LFO 4", "Env 1", "Env 2", "Macro 1", "Macro 2", "Macro 3",
                                                 "Macro 4", "Macro 5", "Macro 6", "Macro 7", "Macro 8", "Velocity", "Mod wheel",
                                                 "Aftertouch", "Key", "Pitch bend" };

enum class LfoShape : int
{
    sine,
    triangle,
    square,
    randomSteps,
    smoothRandom,
    randomEach  // (2026-11-28: after the others, so that a saved shape keeps its place)
};
constexpr int numLfoShapes = 6;
constexpr const char* lfoShapeNames[numLfoShapes] { "Sine", "Triangle", "Square", "Random steps", "Smooth random", "Random each" };
constexpr bool randomShape (LfoShape s) noexcept { return s == LfoShape::randomSteps || s == LfoShape::smoothRandom || s == LfoShape::randomEach; }
// Drunk: how far a step goes at most (of -1 .. 1: a third of the whole way), turned back at the ends.
constexpr float drunkStep = 2.0f / 3.0f;
// Synced rates: the note values, in beats, slowest first (2026-11-19: a continuous parameter of
// its own, `lfoNBeat`, so that a macro can turn through them step by step; the triplets between
// their neighbours). Default: 1/4.
constexpr int numSyncSteps = 12, defaultSyncStep = 5;
constexpr const char* syncNames[numSyncSteps] { "4 bars", "2 bars", "1 bar", "1/2", "1/2T", "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
constexpr double syncBeats[numSyncSteps] { 16.0, 8.0, 4.0, 2.0, 4.0 / 3.0, 1.0, 2.0 / 3.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125 };
// The step a value of the parameter stands for (a macro between two steps: the nearer).
inline int syncStepOf (float value) noexcept
{
    return std::isfinite (value) ? std::clamp (static_cast<int> (std::lround (value)), 0, numSyncSteps - 1) : defaultSyncStep;
}
// Before 2026-11-19 the note was a choice in this order: a project's choice, as a step now.
constexpr int oldSyncChoices = 10;
constexpr int syncStepOfOldChoice[oldSyncChoices] { 0, 1, 2, 3, 5, 7, 9, 6, 8, 10 };

// (2026-11-23) Jump on the beat: every so long, a note value or so many beats (a float, so that a
// macro can hold it; was "beatJumpBeats", 1 .. 16 beats: step 5 + n now, ProcessorState's
// keepOldJumpBeats).
constexpr int numJumpSteps = 22, defaultJumpStep = 9;  // (4 beats)
constexpr const char* jumpNames[numJumpSteps] { "1/32",    "1/16T",   "1/16",    "1/8T",     "1/8",      "1/4T",     "1 beat",   "2 beats",
                                                "3 beats", "4 beats", "5 beats", "6 beats",  "7 beats",  "8 beats",  "9 beats",  "10 beats",
                                                "11 beats", "12 beats", "13 beats", "14 beats", "15 beats", "16 beats" };
inline int jumpStepOf (float value) noexcept
{
    return std::isfinite (value) ? std::clamp (static_cast<int> (std::lround (value)), 0, numJumpSteps - 1) : defaultJumpStep;
}
inline double jumpBeats (int step) noexcept
{
    constexpr double short_[6] { 0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0 };
    step = std::clamp (step, 0, numJumpSteps - 1);
    return step < 6 ? short_[step] : static_cast<double> (step - 5);
}

class Lfo
{
public:
    Lfo() noexcept
    {
        nextRandom();
        nextRandom();
    }
    // -1 .. 1 now.
    float value() const noexcept
    {
        constexpr double twoPi = 6.283185307179586;
        switch (shape)
        {
            case LfoShape::sine: return static_cast<float> (std::sin (twoPi * phase));
            case LfoShape::triangle:  // (in step with the sine: up at a quarter, down at three)
                return static_cast<float> (phase < 0.25 ? 4.0 * phase : phase < 0.75 ? 2.0 - 4.0 * phase : 4.0 * phase - 4.0);
            case LfoShape::square: return phase < 0.5 ? 1.0f : -1.0f;
            case LfoShape::randomSteps: return current;
            case LfoShape::smoothRandom:
            {
                const double u = 0.5 - 0.5 * std::cos (3.141592653589793 * phase);
                return static_cast<float> (current + (next - current) * u);
            }
            case LfoShape::randomEach: return each[0].current;  // (shown: a route reads its own, valueFor)
        }
        return 0.0f;
    }
    // A route's value now (its slot): Random each's own sequence; any other shape, the one value.
    float valueFor (int slot) const noexcept
    {
        if (shape != LfoShape::randomEach)
            return value();
        return each[static_cast<std::size_t> (std::clamp (slot, 0, numSlots - 1))].current;
    }
    void setShape (LfoShape s) noexcept { shape = s; }
    void setDrunk (bool on) noexcept { drunk = on; }
    // On by `cycles` (its rate x the time); a phase of its own (synced to the song), or not.
    void advance (double cycles) noexcept
    {
        if (! (cycles > 0.0) || ! std::isfinite (cycles))
            return;
        phase += cycles;
        while (phase >= 1.0)
        {
            phase -= 1.0;
            nextRandom();
        }
    }
    void setPhase (double p) noexcept
    {
        if (! std::isfinite (p))
            return;
        const double wrapped = p - std::floor (p);
        if (wrapped < phase - 0.5)
            nextRandom();  // (a new cycle)
        phase = wrapped;
    }
    void restart() noexcept
    {
        phase = 0.0;
        if (drunk)
        {
            // (a note starts each walk somewhere new: anywhere, then on from there)
            next = draw (state);
            for (auto& e : each)
                e.next = draw (e.state);
        }
        nextRandom();
    }
    // Its random sequence: one per `index`, from its start (0: the one every LFO drew before); each
    // route's its own (2026-11-28).
    void seed (int index) noexcept
    {
        state = 0x9e3779b97f4a7c15ull + static_cast<std::uint64_t> (index) * 0xd1b54a32d192ed03ull;
        current = next = 0.0f;
        for (int k = 0; k < numSlots; ++k)
        {
            auto& e = each[static_cast<std::size_t> (k)];
            e.state = 0x2545f4914f6cdd1dull + static_cast<std::uint64_t> (index * numSlots + k + 1) * 0x9e3779b97f4a7c15ull;
            e.current = e.next = 0.0f;
        }
        nextRandom();
        nextRandom();
    }

private:
    struct Walk
    {
        float current = 0.0f, next = 0.0f;
        std::uint64_t state = 0;
    };
    static float draw (std::uint64_t& s) noexcept
    {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<float> (static_cast<double> (s >> 11) * (2.0 / 9007199254740992.0) - 1.0);
    }
    // Drunk: from `from`, a step of at most drunkStep either way, turned back at -1 and 1.
    static float wander (float from, float r) noexcept
    {
        float v = from + drunkStep * r;
        if (v > 1.0f)
            v = 2.0f - v;
        if (v < -1.0f)
            v = -2.0f - v;
        return std::clamp (v, -1.0f, 1.0f);
    }
    void nextRandom() noexcept
    {
        // (Drunk off: the same draws as before 2026-11-28, so the sequence an old project heard)
        current = next;
        const float r = draw (state);
        next = drunk ? wander (current, r) : r;
        for (auto& e : each)
        {
            e.current = e.next;
            const float q = draw (e.state);
            e.next = drunk ? wander (e.current, q) : q;
        }
    }

    LfoShape shape = LfoShape::sine;
    bool drunk = false;
    double phase = 0.0;
    float current = 0.0f, next = 0.0f;
    std::uint64_t state = 0x9e3779b97f4a7c15ull;
    std::array<Walk, numSlots> each {};
};

// ADSR, 0 .. 1; times in seconds, linear segments.
class Envelope
{
public:
    void noteOn() noexcept { stage = Stage::attack; }
    void noteOff() noexcept
    {
        if (stage != Stage::idle)
        {
            stage = Stage::release;
            releaseFrom = level;
        }
    }
    float value() const noexcept { return static_cast<float> (level); }
    void advance (double seconds, double attack, double decay, double sustain, double release) noexcept
    {
        sustain = std::clamp (std::isfinite (sustain) ? sustain : 1.0, 0.0, 1.0);
        switch (stage)
        {
            case Stage::idle: level = 0.0; break;
            case Stage::attack:
                level += attack > 1e-4 ? seconds / attack : 1.0;
                if (level >= 1.0)
                {
                    level = 1.0;
                    stage = Stage::decay;
                }
                break;
            case Stage::decay:
                level -= decay > 1e-4 ? seconds / decay * (1.0 - sustain) : 1.0;
                if (level <= sustain)
                {
                    level = sustain;
                    stage = Stage::sustain;
                }
                break;
            case Stage::sustain: level = sustain; break;
            case Stage::release:
                level -= release > 1e-4 ? seconds / release * std::max (releaseFrom, 1e-6) : 1.0;
                if (level <= 0.0)
                {
                    level = 0.0;
                    stage = Stage::idle;
                }
                break;
        }
    }

private:
    enum class Stage { idle, attack, decay, sustain, release };
    Stage stage = Stage::idle;
    double level = 0.0, releaseFrom = 0.0;
};

// The targets (the matrix's choices, in this order): parameter IDs and their names.
enum Target : int
{
    position, speed, spray, shape, grainLength, density, snap, protect, mixB, randomAmount, volumeRandom, panRandom, filterCutoff,
    filterResonance, noiseTune, balance,  // (2026-11-30: noiseTune where noiseSnap was, merged into it)
    width, outputGain, layerRandomOffset, curveOffsetTilt, curveSpeedTilt, curveVolumeTilt, curveABTilt,
    layerVolume1, layerMixB1 = layerVolume1 + 8,
    // (2026-11-13) ALL LAYERS' effect masters, in the effects' order (Stretch, Strip, Excite,
    // Disperse, Prism, Ratchet, Crush, Zip, Jump): after the others, so that slots saved before
    // keep their targets.
    fxMaster1 = layerMixB1 + 8,
    numFxMasters = 9,
    // (2026-11-18) the eight macros, after the others again: a macro moved by an LFO, an envelope
    // or what is played (any source but a macro) moves all it holds and all it is routed to.
    macroTarget1 = fxMaster1 + numFxMasters,
    numTargets = macroTarget1 + numMacros
};
constexpr bool isMacroTarget (int target) noexcept { return target >= macroTarget1 && target < macroTarget1 + numMacros; }
constexpr bool isMacroSource (int source) noexcept
{
    return source >= static_cast<int> (Source::macro1) && source < static_cast<int> (Source::macro1) + numMacros;
}
// A source that swings both ways about nothing (-1 .. 1); the others go from 0 to 1.
constexpr bool bipolar (int source) noexcept
{
    return (source >= static_cast<int> (Source::lfo1) && source < static_cast<int> (Source::lfo1) + numLfos) || source == static_cast<int> (Source::key)
           || source == static_cast<int> (Source::pitchBend);
}
// (2026-11-28) A route's two ends, from the control (of its whole travel, -1 .. 1): where the
// target goes when the source is at its lowest (-1, or 0 for a source that goes from 0) and at its
// highest; and back: the offset and depth that make them (the depth no more than the whole way).
struct RouteEnds
{
    float atLowest = 0.0f, atHighest = 0.0f;
};
inline RouteEnds routeEnds (int source, float offset, float depth) noexcept
{
    return bipolar (source) ? RouteEnds { offset - depth, offset + depth } : RouteEnds { offset, offset + depth };
}
struct RouteSetting
{
    float offset = 0.0f, depth = 0.0f;
};
inline RouteSetting routeFromEnds (int source, float atLowest, float atHighest) noexcept
{
    const float a = std::clamp (atLowest, -1.0f, 1.0f), b = std::clamp (atHighest, -1.0f, 1.0f);
    if (bipolar (source))
        return { 0.5f * (a + b), std::clamp (0.5f * (b - a), -1.0f, 1.0f) };
    return { a, std::clamp (b - a, -1.0f, 1.0f) };
}
// Where a route's ends go back to (a double click): the same width, as the source has it by
// default (an LFO's either side of the control, the others' up from it).
inline RouteSetting routeAsDefault (int source, float offset, float depth) noexcept
{
    const auto e = routeEnds (source, offset, depth);
    const float width = std::abs (e.atHighest - e.atLowest), sign = e.atHighest < e.atLowest ? -1.0f : 1.0f;
    return { 0.0f, sign * std::min (1.0f, bipolar (source) ? 0.5f * width : width) };
}
inline const char* targetId (int t) noexcept
{
    static const char* fixed[] { "position", "speed", "spray", "shape", "grainLength", "density", "snap", "transientProtect", "mixB", "randomAmount",
                                 "volumeRandom", "panRandom", "filterCutoff", "filterResonance", "noiseTune", "tonalBalance", "width", "outputGain",
                                 "layerRandomOffset", "curveOffsetTilt", "curveSpeedTilt", "curveVolumeTilt", "curveABTilt" };
    static const char* volumes[] { "layer1Volume", "layer2Volume", "layer3Volume", "layer4Volume", "layer5Volume", "layer6Volume", "layer7Volume", "layer8Volume" };
    static const char* mixes[] { "layer1MixB", "layer2MixB", "layer3MixB", "layer4MixB", "layer5MixB", "layer6MixB", "layer7MixB", "layer8MixB" };
    static const char* masters[] { "fxStretchMaster", "fxStripMaster", "fxExciteMaster", "fxDisperseMaster", "fxPrismMaster", "fxRatchetMaster",
                                   "fxCrushMaster", "fxZipMaster", "fxJumpMaster" };
    static const char* macros[] { "macro1", "macro2", "macro3", "macro4", "macro5", "macro6", "macro7", "macro8" };
    if (t < layerVolume1)
        return fixed[t];
    if (t < layerMixB1)
        return volumes[t - layerVolume1];
    if (t < fxMaster1)
        return mixes[t - layerMixB1];
    if (t < macroTarget1)
        return masters[std::clamp (t - fxMaster1, 0, numFxMasters - 1)];
    return macros[std::clamp (t - macroTarget1, 0, numMacros - 1)];
}
inline const char* targetName (int t) noexcept
{
    static const char* fixed[] { "Position", "Speed", "Spray", "Grain shape", "Grain length", "Density", "Snap", "Protect attacks", "A/B mix",
                                 "Total randomness", "Volume random", "Pan random", "Filter cutoff", "Filter resonance", "Tune noise", "Tonal / noise",
                                 "Width", "Output gain", "Layer random offset", "Curve offset tilt", "Curve speed tilt", "Curve volume tilt",
                                 "Curve A/B tilt" };
    static const char* volumes[] { "Layer 1 volume", "Layer 2 volume", "Layer 3 volume", "Layer 4 volume", "Layer 5 volume", "Layer 6 volume",
                                   "Layer 7 volume", "Layer 8 volume" };
    static const char* mixes[] { "Layer 1 A/B", "Layer 2 A/B", "Layer 3 A/B", "Layer 4 A/B", "Layer 5 A/B", "Layer 6 A/B", "Layer 7 A/B", "Layer 8 A/B" };
    static const char* masters[] { "All layers stretch", "All layers strip", "All layers excite", "All layers disperse", "All layers prism",
                                   "All layers ratchet", "All layers crush", "All layers zip", "All layers jump" };
    static const char* macros[] { "Macro 1", "Macro 2", "Macro 3", "Macro 4", "Macro 5", "Macro 6", "Macro 7", "Macro 8" };
    if (t < layerVolume1)
        return fixed[t];
    if (t < layerMixB1)
        return volumes[t - layerVolume1];
    if (t < fxMaster1)
        return mixes[t - layerMixB1];
    if (t < macroTarget1)
        return masters[std::clamp (t - fxMaster1, 0, numFxMasters - 1)];
    return macros[std::clamp (t - macroTarget1, 0, numMacros - 1)];
}

} // namespace gssmod
