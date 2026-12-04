#pragma once

// Time-domain grain engine (grain shape <= 0.6, architecture §3 "T", prototype
// proto/gss/granular.py granulate and shape.shape_cloud_time), one instance per voice.
// Every source (one timbre layer's stream; later one sub-band of it) runs its own Poisson
// stream of grains: length from the grain shape x length scale (+- jitter), position at the
// source's playhead (shifted so the playhead marks the grain's content centre) +- spray,
// envelope (5 shapes, skew), volume, balance, direction and octave drawn per grain
// (PRODUCT_SPEC §6). Grains read both channels of the source's ring buffer, with cubic
// interpolation where the position is fractional (octaves, decimated sub-bands).
// Level as the prototype: each source's grains are scaled by 1 / sqrt(overlap).
// Placement (stage 5a, Placement.h): a source's grains can sit in a cloud (setPlace), or every
// source's in one of several clouds picked per grain by weight (setPlaces: the attacks following
// the layers). A placed grain is born at a point of its cloud: its two channels mixed by the
// point's matrix, a share of it through the engine's dark path (a low-pass, added back to the
// output). It is heard late by its cloud's centre's depth, not its own point's (with several
// clouds to pick from, by their centres' mean depth at their weights): grains reading alike (the
// attacks, a playhead without spray) add up as they did instead of smearing into copies a few
// milliseconds apart, and the attacks following layers at different depths come once, not once
// per depth. It reads what it would have read on time. The pool holds grains begun that late.
// Unplaced grains render as before, and no draws are made for centred clouds.
// Stage 5d (ParticleFx.h): a source can run late (setLag: dispersion, a prism copy), its grains
// beginning that much later and reading where its playhead was that long ago; a moving grain
// with the Doppler shift on reads where its source was as long ago as its depth's delay, against
// its birth's (placement::dopplerLag), its pitch following its movement in depth.
// Glitches (2026-11-09, Glitch.h): a source's grains each ratcheted, crushed or zipped by chance
// (setGlitch; none by default, and then no draws: as before).
//
// prepare() allocates; start(), setProgram() and render() do not (real-time safe).

#include "core/dsp/Half.h"
#include "core/engine/Glitch.h"
#include "core/engine/Particles.h"
#include "core/engine/Placement.h"
#include "core/engine/Room.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gss
{

enum class GrainEnvelope : std::uint8_t
{
    smooth,      // Hann (default)
    gaussian,
    trapezoid,
    percussive,  // fast attack, slow decay
    reversed     // slow attack, fast decay
};

// Where a source's grains read: a ring of both channels addressed by ring position =
// source sample position x rate (rate 1 for a full-band stream, < 1 for a decimated
// sub-band), valid over [validFrom, readyEnd) ring samples. Once the ring is full its oldest
// kept sample, `wrapFrom`, moves on as the stream renders (validFrom then follows it):
// grains keep `guard` (how far it may move between their start and their last piece) plus
// their own span at the source's speed clear of it, so they are not overwritten while they
// sound. While the ring is far from full, wrapFrom lies well below validFrom and the bound is
// validFrom's; left unset, the guard counts from validFrom (a ring that may wrap at any time).
// The ring is float (`ring`) or half precision (`ring16`, the layer streams), which must be
// followed by a copy of its first 16 samples (grains read samples in pairs, also across its
// end); with neither it is an empty source (no grains).
// A source can instead be a plain buffer of `linearLength` samples (the transient PCM, read in
// place): ring position = source sample position x rate + `origin`, silent outside the buffer.
// Its grains are never moved: only the part of a grain that reads inside the buffer sounds
// (the buffer's first two samples and its last twelve are padding: the interpolation reads one
// before and two after, the eight-wide reads seven more). mask then needs every index bit
// (linearMask) and validFrom, readyEnd, wrapFrom and guard are not used.
// behind (2026-11-12, ARCHITECTURE 13.12): ring samples the source is still to render of what its
// grains now reach (a range that grew, rendered a few frames a block: TimeVoice); 0: all there. A
// grain that reaches into them is held at the edge of what the source holds so far (cut to it if
// it does not fit at all) and counted apart (heldGrains), not as displaced.
struct GrainSource
{
    static constexpr std::int64_t unknown = INT64_MIN;
    static constexpr std::size_t linearMask = 0x7fffffff;  // indices go through 32-bit gathers
    const float* ring[2] = {};
    const dsp::half* ring16[2] = {};
    std::size_t mask = 0;
    double rate = 1.0;
    std::int64_t validFrom = 0, readyEnd = 0;
    std::int64_t wrapFrom = unknown;
    std::int64_t guard = 0;
    double origin = 0.0;
    std::int64_t linearLength = 0;  // > 0: a plain buffer (see above)
    std::int64_t behind = 0;        // (see above)
};

struct GrainSettings
{
    float shape = 0.0f;                // grain shape s: base duration from shapeDims
    float lengthScale = 1.0f;          // x0.25 .. x4
    float lengthJitter = 0.2f;         // +- share of the length
    float overlap = 2.0f;              // grains per source at any time, on average
    double startSec = 4.0;             // playhead start in the source
    double speed = 1.0;                // source seconds per output second (>= 0: the layer
                                       // streams render forwards only)
    double spraySec = 0.15;            // +- position spray
    GrainEnvelope envelope = GrainEnvelope::smooth;
    float skew = 0.0f;                 // -1 .. 1: the envelope's peak earlier .. later
    float skewRandom = 0.0f;           // +- added per grain
    float volumeRandomDb = 0.0f;       // +- dB per grain
    float balanceRandom = 0.0f;        // +- balance offset per grain, 0 .. 1
    float reverseProbability = 0.0f;   // chance a grain plays backwards
    float octaveProbability = 0.0f;    // chance a grain is an octave up or down (read 2x / 0.5x)
    bool preroll = true;               // start with the cloud already full (grains begun before
                                       // the note), as the prototype's MIDI voices
    float onsetJitter = 1.0f;          // the onsets' randomness: 1 at random (Poisson), 0 evenly spaced (last: tests fill these in order)
    float pitchRatio = 1.0f;           // every grain read this much faster (the attacks following the key, S3-6)
};

// Per-source playhead program (per-layer playheads, Classic curves): offset, speed and spray
// multipliers, gain; and the chance a grain is kept (A/B, S3-4: each grain from A with
// probability 1 - p, from B with p, is the same as A's cloud keeping each grain with 1 - p and
// B's with p: a thinned Poisson stream is one of that rate). 1: every grain, no draw made.
struct GrainProgram
{
    double offsetSec = 0.0;
    double speedScale = 1.0;  // >= 0
    double sprayScale = 1.0;
    float gain = 1.0f;
    float keep = 1.0f;        // 0 .. 1
};

class GrainEngine
{
public:
    static constexpr int envelopePoints = 1024;
    // The settings' envelope shapes (GrainEnvelope), then the glitches' own: a ratchet's piece
    // (Tukey, 5 % edges) and a zipped grain (Tukey, 8 % in, 20 % out).
    static constexpr int numEnvelopes = 9, ratchetEnvelope = 5, zipEnvelope = 6, holeEnvelope = 7, fallEnvelope = 8;

    // Allocates for up to maxSources sources at this sample rate.
    void prepare (int sampleRate, int maxSources);
    // Note-on: resets the grain streams and programs. Real-time safe.
    void start (const GrainSettings& settings, std::uint64_t seed, int numSources) noexcept;
    void setProgram (int source, const GrainProgram& program) noexcept;
    // Where a source's grains are born from now on (a centred cloud: not placed). start() puts
    // every source back at the centre. Setting many: all but the last with `more` (the longest
    // lateness is worked out once, over every source). Real-time safe.
    void setPlace (int source, const GrainPlace& place, bool more = false) noexcept;
    // Instead, every source's grains each in one of these clouds, picked with chances in
    // proportion to `weights` (null or all 0: alike); count 0 (or only centred clouds): back to
    // the sources' own. At most maxChoices. Real-time safe.
    static constexpr int maxChoices = 16;
    // With `motions` (stage 5b): each cloud's own movement (orbit, swing, drift, breathing,
    // swarm) moves the grains born in it (the attacks with the layers they follow; the grains'
    // own motions and flows not: the attacks are short).
    void setPlaces (const GrainPlace* places, const float* weights, int count, const GrainMotion* motions = nullptr) noexcept;
    // How a source's grains move while they sound (stage 5b, Placement.h: GrainMotion), and its
    // band's place along frequency (0 low .. 1 high: the spectral motion). start() stops them.
    // A moving source's grains are placed even in a centred cloud. Real-time safe.
    void setMotion (int source, const GrainMotion& motion, float bandPlace = 0.5f) noexcept;
    // A source late by `seconds` (stage 5d; 0 .. 1 s): its grains read where its playhead was that
    // long ago, and begin `entrySeconds` later (default: as late; a restart's voice, the note
    // already that far on: less), coming in then, full (its pre-roll's grains sound from there on),
    // over 10 ms. After start(), before the first render (a note's).
    void setLag (int source, double seconds, double entrySeconds = -1.0) noexcept;
    // The gravity well (stage 5e, Placement.h) for grains born from now on (every source's; the
    // attacks' engines are never given one). Real-time safe.
    void setWell (const GravityWell& well) noexcept { gravity = well.used(); }
    // A source's glitches for grains born from now on (Glitch.h); start() turns them off. And the
    // beat (a quarter note, seconds) the ratchet counts in (kept across notes). Real-time safe.
    void setGlitch (int source, const GrainGlitch& glitch) noexcept;
    // How far back (source seconds) a source's rings keep what it played beyond what its grains
    // need: the most a jumped grain reads back (with what the note has played, and 1.5 s). Set from
    // the settings (TimeVoice: ring less its needed span), so where grains jump never follows the
    // rings' timing. 0 (start()'s): no jump.
    void setJumpRoom (int source, double seconds) noexcept
    {
        if (source >= 0 && source < maxSources)
            streams[static_cast<std::size_t> (source)].jumpRoom = std::isfinite (seconds) ? std::max (0.0, seconds) : 0.0;
    }
    void setGlitchAll (const GrainGlitch& glitch) noexcept
    {
        for (int i = 0; i < maxSources; ++i)
            setGlitch (i, glitch);
    }
    void setBeat (double seconds) noexcept;
    // The fall in key's steps (2026-11-09): semitones of the note's scale steps down, 0 first
    // (placement::fallMostSteps + 1). Kept across notes (the caller sets each note's). Real-time safe.
    void setFallSteps (const float* semis) noexcept
    {
        for (std::size_t j = 0; j < fallSemis.size(); ++j)
        {
            fallSemis[j] = semis != nullptr && std::isfinite (semis[j]) ? std::clamp (semis[j], -48.0f, 0.0f) : fallSemis[j];
            fallRates[j] = std::exp2 (static_cast<double> (fallSemis[j]) / 12.0);
        }
    }
    // ... its steps up (the zip in key's runs up; 0 first, then up) and the note's pitch (Hz: the
    // crush in key's period). Kept across notes. Real-time safe.
    void setRiseSteps (const float* semis) noexcept
    {
        for (std::size_t j = 0; j < riseSemis.size(); ++j)
        {
            riseSemis[j] = semis != nullptr && std::isfinite (semis[j]) ? std::clamp (semis[j], 0.0f, 48.0f) : riseSemis[j];
            riseRates[j] = std::exp2 (static_cast<double> (riseSemis[j]) / 12.0);
        }
    }
    void setNoteHz (double hz) noexcept { noteHz = std::isfinite (hz) && hz > 1.0 ? std::min (hz, 20000.0) : noteHz; }
    // (2026-11-23) The chord's notes for the glitches in chord: its runs up and down (semitones, 0
    // first) and its notes above the note played (count 0: none). Kept across notes. Real-time safe.
    void setChordTones (const float* rise, const float* fall, const float* notes, int count) noexcept
    {
        for (std::size_t j = 0; j < chordRiseRates.size(); ++j)
        {
            chordRiseRates[j] = rise != nullptr && std::isfinite (rise[j]) ? std::exp2 (std::clamp (static_cast<double> (rise[j]), 0.0, 48.0) / 12.0) : riseRates[j];
            chordFallRates[j] = fall != nullptr && std::isfinite (fall[j]) ? std::exp2 (std::clamp (static_cast<double> (fall[j]), -48.0, 0.0) / 12.0) : fallRates[j];
        }
        chordCount = notes != nullptr ? std::clamp (count, 0, static_cast<int> (chordRatios.size())) : 0;
        for (int i = 0; i < chordCount; ++i)
            chordRatios[static_cast<std::size_t> (i)] = std::isfinite (notes[i]) ? std::exp2 (std::clamp (static_cast<double> (notes[i]), 0.0, 24.0) / 12.0) : 1.0;
    }
    const GrainGlitch& glitchOf (int source) const noexcept { return streams[static_cast<std::size_t> (std::clamp (source, 0, maxSources - 1))].glitch; }
    // The room's objects (stage 5e, Room.h) for grains born from now on: each grain sends its
    // share to each, by where it is (as it moves), into the send outputs: room::numSends pairs
    // (left, right) for the next render(), added to like the output (null: none). Real-time safe.
    void setRoom (const Room& r) noexcept
    {
        room = r.used();
        roomOn = room.on();
    }
    void setSendOutputs (float* const* outs) noexcept
    {
        for (int k = 0; k < 2 * room::numSends; ++k)
            sendOut[k] = outs != nullptr ? outs[k] : nullptr;
    }
    double lagSeconds (int source) const noexcept;
    // The latest a grain may be heard after its onset (seconds; 0 while nothing is placed far).
    double longestDelaySeconds() const noexcept { return longestDelay / sampleRate; }
    // The +- position spray for grains started from now on (a modulation target). Grains only
    // reach as far as the sources were rendered for the spray at start(): widening it beyond
    // that needs the sources started for the wider one. Real-time safe.
    void setSpray (double seconds) noexcept { settings.spraySec = std::isfinite (seconds) ? std::max (0.0, seconds) : 0.0; }
    double spray() const noexcept { return settings.spraySec; }
    // Live (a sounding note follows the controls), for grains started from now on: the
    // per-grain settings (length, its jitter, overlap, spray, envelope, skew, the per-grain
    // randoms, octaves). The shape, start and speed stay. Real-time safe.
    void setLive (const GrainSettings& s) noexcept;
    // A new playhead speed, or a source's new program (speed and spray scales, gain), every
    // playhead going on from where it reads now (its offset takes up the change). Real-time safe.
    void setSpeedKeepingPlace (double speed) noexcept;
    void setProgramKeepingPlace (int source, const GrainProgram& program) noexcept;
    // Adds the next `count` output samples (any block size: grains are started in steps of
    // at most 512 samples). `sources` holds numSources entries; grains whose span is not inside
    // a source's valid range (less its guard) are moved inside it, or skipped if it is too
    // short. Real-time safe.
    void render (const GrainSource* sources, float* outLeft, float* outRight, int count) noexcept;
    // Tests: render with the portable per-sample code only.
    void setScalarForTests (bool scalar) noexcept { scalarOnly = scalar; }
    // Tests: render with the loop of two fours (dsp/Simd4.h: arm64's) where the build has one for
    // eight too (AVX2), to hold the two against each other. foursCompiled: the build has that loop.
    void setFoursForTests (bool fours) noexcept { foursOnly = fours; }
    static bool foursCompiled() noexcept;

    // Source seconds that grains starting within the next `aheadSeconds` of output may read
    // (for the caller to render the sources far enough), for the given source's program.
    double latestSourceSecond (int source, double aheadSeconds) const noexcept;
    double earliestSourceSecond (int source) const noexcept;
    // The longest grain (output seconds) and a source's playhead speed (source seconds per
    // output second): how far ahead of a source's valid start grains keep (see render).
    double longestGrainSeconds() const noexcept { return lengthSeconds * (1.0 + settings.lengthJitter); }
    // ... and the longest a source's grain sounds (a ratcheted or zipped one may sound longer).
    double longestLifeSeconds (int source) const noexcept;
    double sourceSpeed (int source) const noexcept;
    const GrainProgram& program (int source) const noexcept { return streams[static_cast<std::size_t> (source)].program; }
    const GrainMotion& motionOf (int source) const noexcept { return streams[static_cast<std::size_t> (std::clamp (source, 0, maxSources - 1))].motion; }
    std::int64_t outputPosition() const noexcept { return now; }
    // The settings in use (as start() clamped them) and the nominal grain length (seconds).
    // Display: every grain started is told to `sink` (null: none) as `kind`, its layer the
    // source / bands (or `layer` if it is -1 or more), its band from bandHz (low, high Hz per
    // band; null: the full band). Kept by the caller. Real-time safe.
    void setParticleSink (ParticleSink* sink, Particle::Kind kind = Particle::Kind::grain, int bands = 1, const float* bandHz = nullptr,
                          int layer = -2, int slot = 0, int layers = 0) noexcept
    {
        particleLayers = layers;  // (> 0: sources' layers repeat every this many: random steps' streams)
        particleSink = sink;
        particleSlot = static_cast<std::uint8_t> (slot);
        particleKind = kind;
        particleBands = bands > 0 ? bands : 1;
        particleHz = bandHz;
        particleLayer = layer;
    }
    const GrainSettings& activeSettings() const noexcept { return settings; }
    double grainSeconds() const noexcept { return lengthSeconds; }
    int activeGrains() const noexcept { return static_cast<int> (numActive); }
    // Grains since start() that were moved into a source's valid range or skipped because it
    // was too short: 0 when the sources are rendered far enough (TimeVoice).
    int displacedGrains() const noexcept { return displaced; }
    // Grains since start() the pool had no room for (2026-11-09: 0 by its size; counted to be sure).
    int droppedGrains() const noexcept { return dropped; }
    // Grains since start() the well stretched (2026-11-09: the black hole's and the fall's).
    int stretchedGrains() const noexcept { return stretchedCount; }
    // Grains since start() held at the edge of a source still catching up with a range that grew, or
    // cut to what it holds so far (GrainSource::behind; 2026-11-12): they sound, earlier or shorter.
    int heldGrains() const noexcept { return heldCount; }
    // The grains' work since start() (2026-11-18, ARCHITECTURE 13.36; counted only): the grain-samples
    // rendered (one grain sounding for one output sample; a ratchet's piece once per repeat), and of
    // them those rendered the crushed way (sample by sample), through a matrix (placed, or a late
    // source's entry), in steps of motionStep (moving, pulled or zipped) and, of those, with their
    // read bent between the steps (Doppler, the well, the zip).
    // ... and the grains left out by the work ceiling (below): by its chance, at its hard limit.
    struct Work
    {
        std::int64_t samples = 0, crushed = 0, matrix = 0, stepped = 0, bent = 0;
        std::int64_t thinned = 0, gated = 0;
    };
    const Work& work() const noexcept { return worked; }
    // The work in units of one plain grain-sample (an unplaced grain's, eight samples at a time): what
    // each way of rendering costs more, as measured (2026-11-18, the tester's setting played on a
    // Ryzen 9 9900X3D, ns a grain-sample: plain 3.2, through a matrix 3.5, in steps 5.8, bent 8.9,
    // crushed 7.3 among stepped ones: 11.8 before its samples went eight at a time).
    static constexpr double matrixWork = 0.1, steppedWork = 0.7, bentWork = 0.9, crushedWork = 0.4;
    static double workUnits (const Work& w) noexcept
    {
        return static_cast<double> (w.samples) + matrixWork * static_cast<double> (w.matrix) + steppedWork * static_cast<double> (w.stepped)
             + bentWork * static_cast<double> (w.bent) + crushedWork * static_cast<double> (w.crushed);
    }
    // The work ceiling (2026-11-18, ARCHITECTURE 13.36): how much grain work may sound at a time (units
    // as above; 0, the default: none). What the settings ask for (wantedWork: every source's onsets,
    // lengths, glitches and placement; no state, no timing) against it: past it, each grain is kept
    // with the chance ceiling / wanted (drawn from a sequence of its source's own, apart from the
    // grains' draws: the grains kept are as they would have been) and is louder by as much in power.
    // Below it nothing is drawn and nothing changes. A hard limit besides on what sounds at once, for
    // where the settings' count falls short (hardLimit: half as much again, and never within what
    // the grains' own chance brings: eight deviations of a Poisson cloud of the costliest grains):
    // grains left out there are counted apart; `limitAtOnce`: another hard limit instead (an engine
    // with a share of a ceiling: the whole ceiling's, so that a share that shrinks thins its grains
    // and does not stop them). Kept across start(). Real-time safe.
    void setWorkCeiling (double unitsAtOnce, double limitAtOnce = 0.0) noexcept
    {
        ceiling = std::isfinite (unitsAtOnce) && unitsAtOnce > 0.0 ? unitsAtOnce : 0.0;
        limit = std::isfinite (limitAtOnce) && limitAtOnce > 0.0 ? std::max (limitAtOnce, hardLimit (ceiling)) : hardLimit (ceiling);
    }
    double workCeiling() const noexcept { return ceiling; }
    double wantedWork() const noexcept;
    // The chance a grain is kept (as of the last render; 1: all of them).
    double keepChance() const noexcept { return keepNow; }
    static double hardLimit (double ceiling) noexcept { return std::max (1.5 * ceiling, ceiling + 8.0 * std::sqrt (4.5 * ceiling)); }
    // The shortest a grain is cut to (output samples); shorter than this it is left out.
    static constexpr double shortestHeld = 64.0;

    // Envelope tables (envelopePoints + 1 values over the grain, unit peak) and the gain that
    // gives each shape the same mean power as the smooth (Hann) one (unskewed; skewed grains
    // get their own, from the power of each half).
    const float* envelopeTable (GrainEnvelope shape) const noexcept { return envelopes[static_cast<std::size_t> (shape)].data(); }
    float envelopeGain (GrainEnvelope shape) const noexcept { return envelopeGains[static_cast<std::size_t> (shape)]; }
    // For display (2026-11-30, EACH GRAIN's window): a grain's envelope at u (0..1 of its length),
    // its middle moved to `peak` as skew moves it (0.5 + 0.4 x skew), unit peak; as the tables are.
    static float envelopeAt (GrainEnvelope shape, float u, float peak) noexcept;

    // For display (S3-8): where source `source`'s playhead reads now (source seconds) and its
    // spray (seconds).
    double playheadNow (int source) const noexcept;
    double sprayOf (int source) const noexcept;

private:
    struct Grain
    {
        std::int64_t onset = 0;  // output sample of the first sample
        int length = 0;
        int source = 0;
        double position = 0.0;   // ring position of the first sample
        double step = 1.0;       // ring samples per output sample (negative: backwards)
        float gainLeft = 1.0f, gainRight = 1.0f;
        float peak = 0.5f;       // where the envelope's middle sits (skew)
        std::int16_t placeX = 0, placeZ = -1;  // its point (x 32767, z 32767; z < 0: not placed)
        bool moving = false;   // (stage 5b) its point moves as it sounds: from its offset below
        bool doppler = false;  // (stage 5d) ... and its pitch with its depth
        float well = 0.0f;     // (stage 5e) the gravity well's pull on it (0: none)
        std::uint8_t sends = 0;           // (stage 5e) the room's objects it sends to (a bit each; still grains: where it was born)
        float send[room::numSends] {};    // ... and how much
        float dry = 1.0f;                 // ... and how much of it goes on as it was (the glass's share taken out)
        std::int8_t cloud = -1;  // the cloud picked for it (setPlaces; -1: its source's own)
        float offU = 0.0f, offW = 0.0f, seed = 0.0f;  // its offset from its cloud's centre at birth, its own draw
        // (2026-11-09) Its glitches: how long it sounds in all (its repeats'), its repeats and their
        // spacing, its own envelope (noEnvelope: the settings'), crush (hold in output samples,
        // 0: none; the levels over its peak), zip (its sweep in semitones, 0: none).
        static constexpr std::uint8_t noEnvelope = 0xff;
        int life = 0;
        int repeatHop = 0;
        std::uint8_t repeats = 1;
        std::uint8_t envelope = noEnvelope;
        float crushHold = 0.0f, crushScale = 0.0f;
        float zip = 0.0f;
        std::uint8_t wellMode = 0;  // (2026-11-09: the well's mode when it was born)
        std::uint8_t runSteps = 0;  // (the zip in key: how many steps, 0: the slide)
        bool runChord = false;      // (2026-11-23: ... through the chord's notes)
        bool crushInKey = false;    // (the crush in key: its hold a fraction of samples, read between)
        float work = 0.0f;          // (2026-11-18: its work a sample of its life, units)
    };
    // A placed grain's gains: bright (to the output) and dark (to the dark path), its balance in.
    struct PlacedGains
    {
        float ll, lr, rl, rr;
        float dll, dlr, drl, drr;
        bool dark;
        unsigned sendMask = 0;            // (stage 5e) the room's objects it sends to, and how much
        float send[room::numSends] {};
    };
    // Each source draws from its own random sequence, so its grains do not depend on how the
    // others' draws interleave with it (which follows the caller's block size).
    struct Stream
    {
        double nextOnset = 0.0;  // output samples
        GrainProgram program;
        GrainPlace place;
        GrainMotion motion;
        float bandPlace = 0.5f;
        double lag = 0.0;    // output samples (stage 5d): how late it reads
        double entry = 0.0;  // ... and when it comes in
        GrainGlitch glitch;  // (2026-11-09)
        double jumpRoom = 0.0;  // ... how far back its rings keep more (source seconds)
        double begin = 0.0;     // ... the earliest source second its grains read as the note began
        std::uint64_t rng = 0;
        std::uint64_t thinRng = 0;  // (2026-11-18: the work ceiling's draws, apart from the grains')
    };

    void applyPerGrain (const GrainSettings& s) noexcept;
    void spawn (int source, const GrainSource& src, std::int64_t onset) noexcept;
    void renderChunk (const GrainSource* sources, float* outLeft, float* outRight, int count, int offset) noexcept;
    void renderRepeats (const Grain& grain, const GrainSource& src, float* outLeft, float* outRight, std::int64_t end) noexcept;
    float skewedGain (float peak) const noexcept;
    double nextGap (std::uint64_t& rng) noexcept;  // the next onset gap (samples)
    int particleLayers = 0;
    void renderGrain (const Grain& grain, const GrainSource& src, float* outLeft, float* outRight,
                      std::int64_t from, std::int64_t to) noexcept;
    template <bool placed, typename Ring>
    void renderGrainFrom (const Grain& grain, const Ring& ringL, const Ring& ringR, std::size_t mask, float* outLeft,
                          float* outRight, std::int64_t from, std::int64_t to, const PlacedGains* gains, const PlacedGains* rampTo = nullptr) noexcept;
    void updateDelay() noexcept;
    double playheadSecond (int source, double outputSecond) const noexcept;
    // How far a Doppler grain's read may move (source seconds, its fastest read ratio's).
    double dopplerReachSeconds() const noexcept
    {
        return placement::maxDelaySec * (settings.octaveProbability > 0.0f ? 2.0 : 1.0) * std::max (1.0, static_cast<double> (settings.pitchRatio));
    }
    static std::uint64_t nextRandom (std::uint64_t& state) noexcept;
    static double uniform (std::uint64_t& state, double lo, double hi) noexcept;

    int sampleRate = 48000;
    int maxSources = 0;
    ParticleSink* particleSink = nullptr;
    Particle::Kind particleKind = Particle::Kind::grain;
    int particleBands = 1, particleLayer = -2;
    std::uint8_t particleSlot = 0;
    const float* particleHz = nullptr;
    GrainSettings settings;
    int numSources = 0;
    std::int64_t now = 0;              // output samples rendered since start()
    double lengthSeconds = 0.03;       // nominal grain length
    double gapSamples = 1.0;           // mean onset gap per source
    float baseGain = 1.0f;
    std::vector<Stream> streams;
    std::vector<Grain> grains;         // [0, numActive) active
    std::size_t numActive = 0;
    std::array<std::vector<float>, numEnvelopes> envelopes;
    std::array<float, numEnvelopes> envelopeGains {};
    std::array<float, numEnvelopes> envelopePower {};                         // mean table^2
    std::array<float, numEnvelopes> firstHalfPower {}, secondHalfPower {};  // mean table^2 over each half
    float referencePower = 1.0f;                                 // the smooth shape's mean
    double prerollSamples = 0.0;
    double beatSamples = 24000.0;  // (2026-11-09: the ratchet's quarter note)
    bool beginKnown = false;       // (2026-11-09: each stream's begin taken at the first render)
    std::array<float, placement::fallMostSteps + 1> fallSemis { 0.0f, -1.0f, -3.0f, -5.0f, -7.0f, -8.0f, -10.0f, -12.0f };  // (a major scale's, from its root)
    std::array<float, placement::fallMostSteps + 1> riseSemis { 0.0f, 2.0f, 4.0f, 5.0f, 7.0f, 9.0f, 11.0f, 12.0f };
    std::array<double, placement::fallMostSteps + 1> fallRates { 1.0, 0.94387431268, 0.84089641525, 0.74915353844, 0.66741992708, 0.62996052494, 0.56123102415, 0.5 };
    std::array<double, placement::fallMostSteps + 1> riseRates { 1.0, 1.12246204831, 1.25992104989, 1.33483985417, 1.49830707688, 1.68179283051, 1.88774862536, 2.0 };
    double noteHz = 220.0;
    std::array<double, placement::fallMostSteps + 1> chordRiseRates = riseRates, chordFallRates = fallRates;  // (2026-11-23)
    std::array<double, 8> chordRatios { 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0 };
    int chordCount = 0;
    int displaced = 0;
    int dropped = 0;
    int stretchedCount = 0;
    int heldCount = 0;
    Work worked;
    double ceiling = 0.0;   // (2026-11-18) the work ceiling (0: none), the chance a grain is kept under it
    double limit = 0.0;     // ... its hard limit
    double keepNow = 1.0;
    double workNow = 0.0;   // the work of the grains in the pool (units at a time)
    // What the hard limit looks at: the work sounding over the chunk being rendered (each grain for the
    // share of the chunk it sounds: grains shorter than a chunk, a note's pre-roll, are not all
    // there at once), and where that chunk ends.
    double gateWork = 0.0;
    std::int64_t chunkEnd = 0;
    bool scalarOnly = false;
    bool foursOnly = false;
    // Placement: the clouds to pick from (cumulative weights), the latest grain (samples), the
    // dark path (a chunk's worth per channel, its filter; on once a grain has gone to it).
    std::array<GrainPlace, maxChoices> choices {};
    std::array<GrainMotion, maxChoices> choiceMotions {};
    std::array<double, maxChoices> choiceUpTo {};
    int numChoices = 0;
    float choiceDepth = 0.0f;  // the clouds' centres' mean depth at their weights (their grains' lateness)
    double longestDelay = 0.0;
    std::vector<float> darkPath[2];
    placement::DarkFilter darkFilter;
    bool darkOn = false;
    GravityWell gravity;  // (stage 5e)
    Room room;
    bool roomOn = false;
    std::vector<float> sendPath[room::numSends][2];  // a chunk's sends
    float* sendOut[2 * room::numSends] {};           // where they go (render's)
};

} // namespace gss
