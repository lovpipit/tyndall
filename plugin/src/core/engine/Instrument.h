#pragma once

// The playing engine of one slot (stage 2, K6). One note at a time (PRODUCT_SPEC §7, mono):
// every note is a fresh voice made of the time-domain part (TimeVoice, grain shapes below
// 0.6) and the spectral tiles (TileEngine, shapes above 0.4), crossfaded over 0.4..0.6 with
// constant power, plus the transient part (TransientStream, at every shape), under a linear
// ADSR. Levels (K9): both parts are brought to the source's power around the playhead, from
// the asset's level tables and the grains' expected power (GrainLevel.h): the layers' powers
// add up to less than the frames' where they overlap (by the share in the tables), grains that
// read different samples add up in power, the tiles keep the layers' powers (and make up their
// own overlap-add's loss). The transient part keeps its own level (TransientStream). A new note releases the one before, whose tail keeps
// sounding; at most two voices sound, and an older tail fades out within 15 ms.
//
// Two samples (A / B, S3-4, PRODUCT_SPEC §8): with a second asset, each note also plays B's
// engines (only when it is mixed in), its playheads where A's are by percentage of the length
// (B's seconds = A's x B's length / A's). Each grain, tile and attack comes from B with layer
// k's probability p_k (the main A/B plus the layer's own push, 0..1), from A otherwise: A's
// clouds keep each with 1 - p_k, B's with p_k (a thinned stream is one of that rate), so the
// power is (1 - p) A's + p B's. B is brought to A's loudness at load (level matching, on by
// default; off: each sample's gain).
//
// A note-on takes effect `latency` samples after it arrives (the latency the plug-in
// reports). The voice is set up at once and its layer streams are filled in the meantime, one
// job per layer, by the helper threads (or right away on the calling thread without them); a
// job renders a frame at a time, on a helper with the frames ahead (below) run in between. The
// audio thread helps with them, a frame at a time, while it waits for them (and, if asked, with
// the time it has to spare: helpShare; ARCHITECTURE §11.14). If the fill is not done when the note's time
// comes, the time-domain part starts once it is, fading in over 10 ms, and the note counts as
// late (the transients and the tiles start on time). Offline the instrument waits for the fill
// instead, so renders never depend on timing.
//
// Frames ahead (ARCHITECTURE §11.13, §11.14): the layer streams' (TimeVoice) and the tiles' next
// frames are rendered between blocks on the helpers. A tile frame is asked for a frame ahead (at
// the end of the block in which the one before it was taken) and taken when the one playing runs
// out; with no helper to take it (none, no room, or the frames taken back: watchWaits) the audio
// thread renders it a slice a block until then (ARCHITECTURE §13.13). Changes for the tiles (live,
// bend) that come meanwhile reach the frames after it, and the tiles it started reach the display
// when it is taken. Whichever thread renders a frame, and in however many slices, it comes out
// the same: renders do not depend on the helpers.
//
// prepare() allocates; everything else is real-time safe. All calls come from one thread (the
// audio thread); the helpers only run the jobs handed to them.

#include "core/engine/GrainEngine.h"
#include "core/engine/GrainLevel.h"
#include "core/engine/RealtimeWorkers.h"
#include "core/engine/TileEngine.h"
#include "core/engine/TimeVoice.h"
#include "core/engine/TransientStream.h"
#include "core/dsp/Fog.h"
#include "core/dsp/Glass.h"
#include "core/dsp/GlassTypes.h"
#include "core/dsp/Strings.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace gss
{

// The layers' share of the source's power around a playhead position (K9), from the asset's
// level tables through prefix sums (any window in constant time). Frames before / after the
// sample count as its first / last (where the tiles read; the layer streams are silent there).
class LayerShareTable
{
public:
    void build (const SlotAsset& asset);  // allocates
    // moved: the pitched regions moved (keys, snapping), parting each cell's pitched and
    // unpitched shares. 1 where the asset has no energy (or no tables).
    double share (double atSec, double halfWidthSec, bool moved) const noexcept;
    // Over the same frames, means per frame: their energy, the layers' together and each
    // layer's (`each`, one per layer; once moved each is scaled as the layers together are).
    // False without tables.
    bool energies (double atSec, double halfWidthSec, bool moved, double& frame, double& layersTogether,
                   double* each) const noexcept;

private:
    bool window (double atSec, double halfWidthSec, int& first, int& last) const noexcept;

    std::vector<double> energy, layers, movedLayers;  // prefix sums over frames, numFrames + 1
    std::vector<double> perLayer;                     // [layer][numFrames + 1] prefix sums
    double framesPerSecond = 1.0;
    int frames = 0, numLayers = 0;
};

// One layer's playhead relative to the main one (PRODUCT_SPEC §5, Modern): heard offsetSec
// later (it reads that much earlier in the source), at speedScale x the main speed (or not
// moving when frozen), its grains spread over sprayScale x the main spray, at `gain`
// (amplitude; 0 = muted, solo is the caller's to resolve). The defaults leave the layer on the
// main playhead.
struct LayerPlayhead
{
    double offsetSec = 0.0;
    double speedScale = 1.0;
    bool frozen = false;
    double sprayScale = 1.0;
    float gain = 1.0f;
    float mixB = 0.0f;  // -1 .. 1: added to the main A/B for this layer (S3-4)
    bool operator== (const LayerPlayhead&) const = default;
};

// Retrigger: every note starts its playheads at the start position. Global sync: notes start
// where a running timeline is (each layer at its own speed along it); it runs while a note is
// held, or all the time with runFree. Hold: like retrigger, but the playheads stay where they
// start (speed 0), the grains scattering around them.
enum class PlayheadMode : std::uint8_t
{
    retrigger,
    globalSync,
    hold
};

// Each note draws its layers' playheads apart at random by up to these (on top of each layer's
// own settings; from the note's seed, so renders repeat): offsets +-offsetSec, speeds and sprays
// x 2^(+-octaves).
struct LayerRandom
{
    double offsetSec = 0.0, speedOctaves = 0.0, sprayOctaves = 0.0;
    bool operator== (const LayerRandom&) const = default;
};

// Modern: the timbre layers, each its own playhead (the first maxControlledLayers from their
// controls, more of them all from the curves along the layers). Classic (S3-5): the whole
// sample in bands, each band's playhead from the curves along frequency (Curves.h); needs an
// instrument prepared for it.
enum class LayerMode : std::uint8_t
{
    modern,
    classic
};

// Where a sample sits on the tracks' shared timeline (2026-11-07, docs/art/tracks.html): from
// `start` (timeline seconds), `length` long, reading [from, to] of the sample (its seconds; to < 0:
// its end) slower or faster as `length` is longer or shorter than to - from (x4 .. x1/4 at most);
// length <= 0: its own length. followA (B only): over A's clip, by percentage of the whole of
// both (as before the tracks: old projects, and the engine's default).
struct Clip
{
    double start = 0.0, length = -1.0, from = 0.0, to = -1.0;
    bool followA = false;
    bool operator== (const Clip&) const = default;
};
// A clip as placed: its span on the timeline, the sample's seconds per timeline second (rate) and
// the sample's second at timeline 0 (origin: a timeline time t reads origin + rate x t). Not on:
// no sample there (it covers nothing).
struct ClipPlace
{
    double start = 0.0, end = 0.0, rate = 1.0, origin = 0.0;
    bool on = false;
    bool covers (double t) const noexcept { return on && t >= start && t <= end; }
};
// The tracks' samples (2026-11-07, step 2: several on each track): track 0 (A) and 1 (B) up to
// maxPieces each, in order (piece 0 first), each on the timeline by its own clip; their clips
// are InstrumentSettings::clips[clipSlot (track, piece)] (A's first sample 0, B's 1, as before).
// Where two clips of a track overlap they crossfade over the overlap (equal power, by where the
// playhead is); between clips (inside the timeline) the track is silent.
constexpr int maxPieces = 4, numClipSlots = 2 * maxPieces;
constexpr int clipSlot (int track, int piece) noexcept { return track + 2 * piece; }
// `seconds`: the sample's length; followA: A's place and B's samples per A's.
ClipPlace placeClip (const Clip& clip, double seconds, const ClipPlace* followed = nullptr, double secondsA = 0.0, double ratioB = 1.0) noexcept;

struct InstrumentSettings
{
    static constexpr int maxLayers = 16;
    static constexpr int maxControlledLayers = 8;  // past this many, the layers follow the curves
    GrainSettings grains;           // grain shape, playhead, spray, grain envelopes ...
    float snapStrength = 1.0f;
    float tileOverlap = 2.0f;       // spectral tiles per band at any time
    float tileJitter = 0.2f;
    float transientProtect = 1.0f;  // how much of the position spray the transients do without: they keep (1 - this)^3 (PRODUCT_SPEC §6)
    double attackSec = 0.02, decaySec = 0.0, releaseSec = 0.5;
    float sustain = 1.0f;
    std::array<LayerPlayhead, maxLayers> layers {};
    LayerRandom layerRandom;
    PlayheadMode playheadMode = PlayheadMode::retrigger;
    bool runFree = false;
    // (2026-11-21) A playhead that passes the timeline's end starts again from its start, each on
    // its own, the note going on (off: it reads on past the end, silent there). Not in Hold.
    bool loop = false;
    // (2026-11-23) Position on the hits: the start goes to the beginning of the hit at or before
    // it (as the clips place them; before the first, the first), so a note, or a jump on the
    // beat, is a whole hit; Position moved into another hit starts from its beginning; a playhead
    // come to the next hit starts its own again (a note never plays on into the loop; after the
    // last hit only with loop). Retrigger only for the last two: Global sync keeps its clock (its
    // notes start on a hit, then run on with the timeline). (2026-11-23, the user) Each track on
    // its own hits: the start is A's hit (a track without hits: Position itself), and B reads
    // hitShiftB later on the timeline (from its own hit; set by setSettings, 0 otherwise).
    bool positionOnHits = false;
    double hitShiftB = 0.0;
    // (2026-11-25, the user: "like Pitchmap") Snap to the chord: the sample's partials pulled to the
    // notes of the chord input (with the note played), as far as the snap goes; no chord held: the
    // key's alone, as before.
    bool snapToChord = false;
    // A / B (S3-4): the chance a grain comes from B (each layer's plus its own push); B brought to
    // A's loudness, or each at its own gain (amplitude).
    float mixB = 0.0f;
    bool matchLevels = true;
    float gainA = 1.0f, gainB = 1.0f;
    LayerMode layerMode = LayerMode::modern;
    PlayheadCurves curves;
    // S3-6: every note with the same random draws; the stereo width (1 as it is, 0 mono, 2
    // twice as wide); the pitched and unpitched shares' gains (the tonal / noise balance); the
    // playheads standing still from the key's release on.
    bool fixedSeed = false;
    float width = 1.0f;
    float pitchedGain = 1.0f, noiseGain = 1.0f;
    bool freezeOnRelease = false;
    // How far the unpitched share and the attacks follow the key (0 stay where they are,
    // PRODUCT_SPEC §7; 1 move by the root's shift), and how far the unpitched share is snapped
    // into the key (noise snap).
    float noiseFollow = 0.0f, transientFollow = 0.0f, noiseSnap = 0.0f;
    // (2026-11-26, the user: noise snap at full is still hard to hear following the chord in)
    // Tune noise: the unpitched share and the attacks rung on the notes of the chord snapped to
    // (snapToChord with a chord held), else of the key's scale (NoiseTune.h). 0 .. 1.
    float noiseTune = 0.0f;
    // Quality (S3-6; ARCHITECTURE §5): eco (both engines only over 0.45..0.55, fewer tiles),
    // standard, high (both over 0.35..0.65, more tiles). Takes effect from the next note.
    enum class Quality : std::uint8_t
    {
        eco,
        standard,
        high
    };
    Quality quality = Quality::standard;
    // Each grain and tile a random number of scale steps up or down, up to this many (0..3,
    // always in the key; the grains' need an instrument prepared for at least as many).
    int randomSteps = 0;
    // The voice's filter: its cutoff (Hz, at middle C and full velocity), resonance (0..1), how
    // far the cutoff follows the key (1: an octave per octave) and the key's velocity (1: down
    // four octaves at none; the velocity as played, whatever velocityDepth is).
    enum class Filter : std::uint8_t
    {
        off,
        lowPass,
        highPass,
        bandPass,
        notch
    };
    Filter filter = Filter::off;
    float filterHz = 20000.0f, filterResonance = 0.0f, filterKeyTrack = 0.0f, filterVelocity = 0.0f;
    // How much softer a softly played note is (2026-11-07; the plugin's Velocity knob, 0.5 by
    // default): a note's level is 1 - velocityDepth x (1 - its velocity), taken at its start.
    // 0: every note as loud; 1 (here by default): its level its velocity.
    float velocityDepth = 1.0f;
    // The samples on the tracks (A's, B's): grains.startSec and the playheads' speeds and offsets
    // are timeline seconds; each part reads its sample through its clip. Where the playhead is
    // over one sample only, all the grains come from it (the A/B mix applies where both are).
    std::array<Clip, numClipSlots> clips { Clip {}, Clip { 0.0, -1.0, 0.0, -1.0, true } };
    // Where the grains and tiles sit in the room (stage 5a, Placement.h; PRODUCT_SPEC §18.3):
    // each layer's cloud (Modern), the whole sample's (Classic), and the attacks': by default
    // each attack grain follows the layers, born in one layer's cloud (picked by the layer's share
    // of the sample's energy at its volume; Classic: the whole sample's), or with attackOwnPlace
    // in a cloud of their own. Live: grains and tiles born from then on.
    std::array<GrainPlace, maxLayers> places {};
    GrainPlace wholePlace {}, attackPlace {};
    bool attackOwnPlace = false;
    // How each cloud's grains and tiles move while they sound (stage 5b, Placement.h): each
    // layer's (Modern), the whole sample's (Classic). The attacks stay where they are born.
    // Live: grains and tiles born from then on.
    std::array<GrainMotion, maxLayers> motions {};
    GrainMotion wholeMotion {};
    // Each layer's material (stage 5c, Material.h): stretch, strip, excite; the whole sample's
    // (Classic). Live, in the layer streams and the tiles alike.
    std::array<LayerMaterial, maxLayers> materials {};
    LayerMaterial wholeMaterial {};
    // Each layer's particle stage (stage 5d, ParticleFx.h): dispersion (from each note on) and
    // prism (its chord: from each note on, a sounding note starts again on a new voice; width and
    // amount live); the whole sample's (Classic: the prism in the tiles only). The prism's copies
    // need an instrument prepared for them (prismVoices); the Doppler shift is each motion's.
    std::array<LayerParticle, maxLayers> particles {};
    LayerParticle wholeParticle {};
    // Per-grain glitches (2026-11-09, Glitch.h): each layer's, the whole sample's (Classic); on the
    // attacks too if glitchAttacks (their chances the layers' mean; ratchet and crush); the beat
    // the ratchet counts in (a quarter note, seconds: the host's tempo). Live, for grains from then on.
    std::array<GrainGlitch, maxLayers> glitches {};
    GrainGlitch wholeGlitch {};
    bool glitchAttacks = false;
    double beatSec = 0.5;
    // The room's objects (stage 5e, PRODUCT_SPEC §18.4): the gravity well. Live, for grains and
    // tiles born from then on; the attacks not.
    GravityWell well {};
    // ... and those that take a share of each grain by where it is (Room.h): the fog, the
    // sympathetic strings, up to three panes of coloured glass, one each for the instrument (they
    // ring on across notes; the strings' and the glass's chord: the note played's, or the chord
    // input's). Live.
    Room room {};
    // (2026-11-23) The chord input's notes held (pitch classes, bits; 0: none). The instrument's
    // own (Instrument::setChord): what a caller sets here is not used.
    std::uint16_t chordHeld = 0;
};

class Instrument
{
public:
    static constexpr int maxVoices = 4;   // two sounding, one fading out, one waiting to start
    static constexpr int fillAhead = 512; // output samples a fresh voice's streams are filled for

    Instrument();
    ~Instrument();

    // The largest position spray (PRODUCT_SPEC §14.1): it sets the rings' length. Also a
    // layer's spray (main x its scale) goes no further.
    static constexpr double maxSpraySec = 0.4;
    // The fastest a playhead moves, main speed x a layer's scale (K6 measured up to it).
    static constexpr double maxSpeed = 4.0;
    // The most a note's layers are drawn apart (LayerRandom).
    static constexpr double maxRandomOffsetSec = 2.0, maxRandomOctaves = 2.0;
    // The source-position programs the layers' playheads get for a note started `elapsedSec`
    // along the global timeline (0 when retriggering): offsets, speed and spray scales within
    // the limits, gains; the layers drawn apart by settings.layerRandom from `seed`. True if any
    // differs from the main playhead's (the default).
    static bool layerPrograms (const InstrumentSettings& settings, int numLayers, double elapsedSec, double sampleSeconds,
                               std::array<GrainProgram, InstrumentSettings::maxLayers>& out, std::uint64_t seed = 0) noexcept;
    // `workers` may be null (fills run on the calling thread). ringSamples 0: long enough for
    // sprays up to maxSpraySec (TimeVoice::ringSamplesFor).
    void prepare (const SlotAsset& asset, const TimeBandLayoutTable& layouts, RealtimeWorkers* workers,
                  int latencySamples = 256, int ringSamples = 0);
    // With a second sample (null: none). B must have A's sample rate and FFT size (else it is
    // left out). Both assets and the layouts are kept by the caller.
    void prepare (const SlotAsset& a, const SlotAsset* b, const TimeBandLayoutTable& layouts, RealtimeWorkers* workers,
                  int latencySamples = 256, int ringSamples = 0, bool classic = false, int randomSteps = 0, const PrismCopies& copies = {});
    // The tracks' samples (2026-11-07): [track][piece], any of the places of a track (gaps
    // allowed; its first present is its first; A needs one). Those not of A's first's rate, FFT
    // size and hop, or not of their track's first's layer count, are left out. All kept by the
    // caller.
    struct Pieces
    {
        std::array<std::array<const SlotAsset*, maxPieces>, 2> asset {};
    };
    // copies: each layer's prism copies the grains' streams have room for (stage 5d; 0 .. 3, Modern).
    void prepare (const Pieces& pieces, const TimeBandLayoutTable& layouts, RealtimeWorkers* workers, int latencySamples = 256,
                  int ringSamples = 0, bool classic = false, int randomSteps = 0, const PrismCopies& copies = {});
    // The prism copies a note's settings want prepared: each layer's chord's.
    static PrismCopies prismCopiesFor (const InstrumentSettings& settings) noexcept;
    // A track's sample (null: none), and its first one's place (-1: none).
    const SlotAsset* pieceAsset (int track, int piece) const noexcept;
    int firstPiece (int track) const noexcept;
    // The piece of `track` whose clip covers timeline time t: `prefer` if its does, else the one
    // that starts latest at or before t (-1: none).
    int pieceAt (int track, const InstrumentSettings& settings, double t, int prefer = -1) const noexcept;
    // Prepared for Classic (its time-domain streams are the bands'; LayerMode::classic needs it).
    bool classicReady() const noexcept { return classicPrepared; }
    bool hasB() const noexcept { return assetB != nullptr; }
    // B's seconds per A second (its length over A's: playheads go by percentage), and the gain
    // that brings it to A's loudness (level matching).
    double lengthRatioB() const noexcept { return ratioB; }
    float matchGainB() const noexcept { return matchB; }
    // The chance a grain of layer k comes from B under these settings (0 without B).
    float mixOf (const InstrumentSettings& settings, int layer) const noexcept;
    // The tracks (2026-11-07): a clip slot's clip as placed (clipSlot (track, piece); not on
    // without its sample), the timeline's length (the latest clip's end), and the settings as they
    // are at timeline time t (over one track's samples only: all from it).
    ClipPlace clipOf (int slot, const InstrumentSettings& settings) const noexcept;
    double timelineSeconds (const InstrumentSettings& settings) const noexcept;
    InstrumentSettings atTimeline (const InstrumentSettings& settings, double t) const noexcept;
    // Memory the voices allocated, in bytes.
    std::size_t bytes() const noexcept;
    // The settings, for notes started from now on and, live, for the one sounding (the next
    // render() call): the envelope, the grains (length, density, spray, envelope and its
    // randoms), speeds, the layers' speeds, sprays and volumes, snapping (at a slow playhead its
    // streams rendered again where the grains read) and attack protection
    // carry on from where they are; a new shape, start position or layer offset starts the note
    // again on a new voice, crossfaded at equal power over 30 ms (at most every 40 ms; with
    // spectral tiles the old voice fades over an FFT window, and restarts are as far apart).
    // Followed every 256 samples at most. Real-time safe.
    void setSettings (const InstrumentSettings& settings) noexcept;
    // (2026-11-23) The beginning of the hit at or before timeline time t (positionOnHits) on a
    // track (0 A, 1 B, -1 either); t itself if its samples have none.
    double hitAtOrBefore (const InstrumentSettings& settings, double t, int track = -1) const noexcept;
    // The beginning of the first hit after timeline time t on a track (-1: either); the
    // timeline's end if none (found: whether there is one).
    double hitAfter (const InstrumentSettings& settings, double t, int track = -1, bool* found = nullptr) const noexcept;
    // Whether a track's samples (as placed) have hits.
    bool hasHits (const InstrumentSettings& settings, int track) const noexcept;
    // Offline: wait for every fill (renders independent of timing).
    void setOffline (bool offline) noexcept { waitForFills = offline; }
    // Tests and listening comparisons (after prepare()): a new snap strength at a slow playhead
    // or a still one starts the note again on a new voice, as it did before 2026-11-13, its
    // streams not rendered again (ARCHITECTURE 13.15).
    void setSnapRestartsForTests (bool on) noexcept;
    // In real time, how long a render() call may wait for a fill that is due, as a share of the
    // call's own duration: large host blocks can absorb the wait, small ones cannot (the note
    // then starts late). It only waits: a fill job runs for milliseconds, longer than a small
    // block. Default 0.25.
    void setWaitShare (double share) noexcept { waitShare = share; }
    // How much of a render() call's duration it may use, all told, to help the helpers with the
    // note-on fills under way, a stream frame at a time (ARCHITECTURE §11.14); 0: never (then it
    // only helps while it waits, as above). Default 0: at small blocks a frame is a large part
    // of the call (K6: fills 10 % sooner, the busiest blocks 5..12 points busier at 64 samples).
    void setHelpShare (double share) noexcept { helpShare = share; }
    // The grains' work ceiling (2026-11-18, ARCHITECTURE 13.36; GrainEngine::setWorkCeiling): how much
    // grain work may sound at a time in all of this instrument (units of one plain grain-sample, at
    // 48 kHz and below; as much less above as the rate is higher: the same share of a block's time),
    // shared out among the time-domain parts sounding by what their settings ask for, so each keeps
    // its grains with the same chance. 0: none. The default: twice what the densest plain setting
    // of six layers asks for (the tester's of 2026-11-17: 845 units). Real-time safe.
    static constexpr double defaultGrainWorkCeiling = 1700.0;
    void setGrainWorkCeiling (double unitsAtOnce) noexcept { workCeiling = std::isfinite (unitsAtOnce) && unitsAtOnce > 0.0 ? unitsAtOnce : 0.0; }
    double grainWorkCeiling() const noexcept { return workCeiling; }
    // Tests and measurements: the ceiling every instrument made from now on begins with (negative: the default).
    static void setFirstGrainWorkCeilingForTests (double unitsAtOnce) noexcept;
    // Events at `offset` samples into the next render() call; key identifies the note (mono:
    // a note-off only releases the note of its key if that note is still the current one).
    // velocity: as played, 0..1 (its level by velocityDepth, the filter's by filterVelocity).
    void noteOn (int key, int steps, float velocity, int offset) noexcept;
    void noteOff (int key, int offset) noexcept;
    // MIDI all-notes-off: whatever note is sounding or due by then is released (its tail plays
    // out). Real-time safe.
    void allNotesOff (int offset) noexcept;
    // (2026-11-23, the user: a MIDI track of chords sent to it, as in Ableton) The chord input's
    // notes held now (pitch classes, bits; 0: none): what "Chord" is wherever the effects have it
    // (the prism's chord, the strings' and the coloured glass's chord, the exciter, crush, zip
    // and fog in chord), with the note played; none held, the key's triad on the note played (as
    // before). Live: the prism's copies with a new voice, the rest as they go. Real-time safe.
    void setChord (std::uint16_t pitchClasses) noexcept;
    // (2026-11-25, the user: "the chords hardly heard: more like one note") The chord input's notes
    // themselves (MIDI, ascending; at most maxChordNotes): its pitch classes as setChord, and the
    // prism's Chord copies where the notes are (semitones from the note sounding, as voiced), not
    // folded into the octave above the bass. Real-time safe.
    void setChordNotes (const int* notes, int count) noexcept;
    std::uint16_t chordNow() const noexcept { return chordHeld; }
    // A voice's prism Chord copies (semitones from its note): the chord input's notes as voiced
    // (the note's own pitch class left out, the highest three; fewer: theirs an octave up), or,
    // with pitch classes alone, the chord's above the note; nothing but the note's own: the key's
    // triad and octave.
    std::array<std::int8_t, 3> prismCopies (int key, int steps, std::uint16_t held) const noexcept;
    // The chord for a note `steps` scale steps from the sample's root: the held chord with the
    // note's pitch class, or the key's triad on it (pitch classes, bits).
    std::uint16_t chordOf (int steps, std::uint16_t held) const noexcept;
    // A chord's notes above the note (0 .. 11, the note's own 0 first, in order), and how many.
    int chordAbove (int steps, std::uint16_t chord, int* semis) const noexcept;
    // Silence at once (the host's reset, a jump in the timeline): every voice and pending event
    // goes; voices a helper is still filling are left to finish it, silent; the global-sync
    // timeline and the notes' seeds start over (a render after it repeats). Real-time safe.
    void reset() noexcept;
    // Global sync: put the shared timeline at this time (the host's song position, so renders
    // and the arrangement agree); it runs on from there as usual. Real-time safe.
    void setTimelineSeconds (double seconds) noexcept;
    // The free movements' clock (MotionClock::free): the host's song time while it plays, in
    // seconds and in bars (a bounce, or playing from a bar, moves the clouds the same way each
    // time; breathing keeps to the bars through tempo changes); it runs on from there (the bars
    // at the settings' bar), and from 0 after a reset. Before the song's start (a count-in)
    // negative. Real-time safe.
    void setSongTime (double seconds, double bars) noexcept;
    // Writes the next `count` samples.
    void render (float* left, float* right, int count) noexcept;
    // Display: every grain, tile and attack grain the voices start from their next note on is
    // told to `sink` (null: none; it must outlive the instrument's use of it; kept through
    // prepare()). Not while rendering (set it before the audio thread plays the instrument).
    void setParticleSink (ParticleSink* sink) noexcept;

    struct Stats
    {
        int notes = 0, lateNotes = 0, droppedNotes = 0;
        int missedNotes = 0;  // ended before their time-domain part could start
        double worstLateMs = 0.0;
        int displacedGrains = 0;
        int restarts = 0;     // sounding notes started again on a new voice (live changes)
        // Note-on fills handed to the helpers (benchmarks): how many, the time from handing them
        // out to the last one done (summed, and the longest), the helpers' time on them (summed).
        int fills = 0;
        double fillWallMs = 0.0, worstFillWallMs = 0.0, fillWorkMs = 0.0;
        // Waits for the frames ahead: the longest, how many were slow, and how often the frames
        // ahead went to the audio thread for a while because of them.
        double longestWaitMs = 0.0;
        int slowWaits = 0, aheadHere = 0;
        int droppedParticles = 0;  // tiles a frame ahead could not hold for the display (none expected)
        // Where the audio thread's time in render() went (benchmarks; ms, summed over the calls;
        // counted only, nothing follows from them):
        // all of it; the voices (those fading out after a restart among them); following the
        // controls (applyLive), within it the continuous changes (how many; their time, and of
        // that the waits for frames ahead that the first touch of the streams takes) and the
        // restarts' new voices set up; a new voice's fills waited for and helped with before its
        // grains start, and helped with in the time to spare at a call's end.
        double renderMs = 0.0, voicesMs = 0.0, fadingMs = 0.0;
        double liveMs = 0.0, changeMs = 0.0, changeWaitMs = 0.0, restartMs = 0.0;
        int changes = 0;
        double readyMs = 0.0, helpMs = 0.0;
        int fillsHere = 0;  // new voices whose fills no helper could take: all of them rendered at once here
        // The time-domain streams' frames rendered on the audio thread: those the grains needed
        // at once (how many, how long: a reading range grown faster than the frames ahead), those
        // ahead that no helper took, the waits for the helpers' (running any still queued); the
        // grains themselves.
        // (waitMs is spread over the others: a wait is within whatever it was taken in.)
        std::int64_t fillFrames = 0, aheadFrames = 0;
        double fillMs = 0.0, aheadMs = 0.0, waitMs = 0.0, grainMs = 0.0;
        // ... and their frames booked to be rendered again for a new snap strength (a slow
        // playhead or a still one: TimeVoice::renderSnapAgain), whoever rendered them.
        std::int64_t againFrames = 0;
        // The tiles' frames rendered on the audio thread (how many): asked ahead with no helper
        // to take them (within tilePlanMs: asking for the next block's frames, after the voices),
        // or not asked for and needed now (tileNowMs: within the voices). The room's objects.
        int tileFramesHere = 0;
        double tilePlanMs = 0.0, tileNowMs = 0.0, roomMs = 0.0;
        // The same in frames' worth of work, counted in the block that did it (a frame asked ahead
        // and rendered here comes a slice a block; one dropped unfinished counts what was done).
        double tileWorkHere = 0.0;
        // Of tileFramesHere: asked of the helpers, whose queue had no room. Whether the frames
        // ahead are with the audio thread now (taken back after a slow wait: watchWaits).
        int tileFramesNoRoom = 0;
        bool aheadHereNow = false;
        // Grains held at the edge of what their stream holds while it catches up with a reading
        // range that grew (TimeVoice, GrainEngine::heldGrains): not among displacedGrains.
        int heldGrains = 0;
        // The grains' work on the audio thread (2026-11-18, ARCHITECTURE 13.36; GrainEngine::Work, summed
        // over the calls: grain-samples rendered, and by the way they were), and the grains in the
        // voices' pools after the last call.
        std::int64_t grainSamples = 0, crushedSamples = 0, matrixSamples = 0, steppedSamples = 0, bentSamples = 0;
        int grainsNow = 0;
        // ... the grains the work ceiling left out (by its chance, at its hard limit), and the chance
        // a grain was kept in the last call (the lowest of the parts'; 1: all).
        std::int64_t thinnedGrains = 0, gatedGrains = 0;
        double grainKeep = 1.0;
        double grainWorkUnits() const noexcept
        {
            GrainEngine::Work w;
            w.samples = grainSamples;
            w.crushed = crushedSamples;
            w.matrix = matrixSamples;
            w.stepped = steppedSamples;
            w.bent = bentSamples;
            return GrainEngine::workUnits (w);
        }
    };
    Stats stats() const noexcept;
    int soundingVoices() const noexcept;
    // For display: where the latest note's playheads read now (source seconds), the main one and
    // each layer's, with each layer's spray (+- seconds) and gain. Returns the layers filled in
    // (at most `max`), 0 when no note sounds. Real-time safe.
    int displayPlayheads (double& main, double* at, double* spray, float* gain, int max) const noexcept;
    // Classic, for display (S3-8): the sounding note's playhead along frequency (A's), at its
    // bands: each one's place along the curves (Curves.h), where it reads now (timeline seconds,
    // through A's clip: its sample's seconds with the default clip) and its spray; from the tiles' bands when they sound (finer), else the time-domain ones,
    // as the engines have them (live changes go on from where they read). 0 when no note sounds
    // or not Classic.
    int displayBands (float* x, double* at, double* spray, int max) const noexcept;
    // For display: the sounding note's level (its envelope, 0..1) and which layers' playheads
    // stand still (frozen, held, the note frozen on release); the number of layers, 0 when no
    // note sounds.
    int displayState (float& level, bool* frozen, int max) const noexcept;
    // For display (2026-11-30, ENVELOPE's line): how far into its envelope the sounding note is
    // (seconds) and whether it is let go (its level falling); false when no note sounds.
    bool displayEnvelope (double& seconds, bool& released) const noexcept;
    // A note is held (its key down, not yet released).
    bool noteHeld() const noexcept;
    // For display (the SPACE page, 2026-11-08): the sounding notes' clouds as their engines move
    // them (NoteMotion), oldest first; returns how many (at most `max`). Real-time safe.
    int displayMotions (NoteMotion* out, int max) const noexcept;
    // Gains of the time-domain part and the tiles at a grain shape: constant power over
    // 0.4..0.6, the time-domain part alone below, the tiles alone above.
    static void crossfadeGains (float shape, float& timeGain, float& tilesGain,
                                InstrumentSettings::Quality quality = InstrumentSettings::Quality::standard) noexcept;
    // Tests: the level gains off (K9), and the latest gains of the current note.
    void setLevelsForTests (bool enabled) noexcept { levels = enabled; }
    // Tests: render only one part of the crossfade (at its crossfade gain).
    void setPartsForTests (bool time, bool tiles) noexcept { timePart = time; tilesPart = tiles; }
    // Tests: the next notes' random seeds (they follow the note count).
    void setNoteCountForTests (std::uint64_t count) noexcept { noteCount = count; }
    float timeLevelForTests() const noexcept;
    float tilesLevelForTests() const noexcept;
    int latency() const noexcept { return latencySamples; }
    // The latency notes start after (the low-latency switch, S3-6): from the next note on.
    void setLatency (int samples) noexcept { latencySamples = std::clamp (samples, 0, 4096); }
    // Beat sync (S3-6): the sounding note's playheads back to where they started (a new voice,
    // crossfaded, as a restart), at the next live update. Real-time safe.
    void jumpToStart() noexcept;
    // Pitch bend (S3-7): the sounding notes' pitched share up or down by whole scale steps
    // (staying in the key) and semitones (continuous, leaving it for a while), from their next
    // frames; new notes start bent. Real-time safe.
    void setPitchBend (int scaleSteps, float semitones) noexcept;
    // Benchmarks: streams rendered only as far as needed (see TimeVoice::setRenderAhead).
    void setRenderAhead (bool enabled) noexcept;
    // Benchmarks: the frames ahead (the layer streams' and the tiles') to the helpers between
    // blocks (default) or rendered at the end of each block on the audio thread (TimeVoice::
    // setHelpers; the same frames either way).
    void setFramesAheadOnHelpers (bool enabled) noexcept;
    // Tests: the fills count as done only this many samples after the note starts.
    void setFillDelayForTests (int samples) noexcept { fillDelay = samples; }
    // Tests: the tiles' overlap-add make-up on or off (every voice's).
    void setTileMakeUpForTests (bool enabled) noexcept;

private:
    struct Part;
    struct Voice;
    static constexpr int allKeys = -1;  // a note-off event for whichever note is current
    struct Event
    {
        std::int64_t time = 0;
        int key = 0;
        bool on = true;
        Voice* voice = nullptr;
        Voice* replaces = nullptr;  // a restart: the voice `voice` takes over from
        bool byPosition = false;    // ... crossfading over a clips' overlap (fadeFrom .. fadeTo)
        double fadeFrom = 0.0, fadeTo = 0.0;
    };
    static void fillJob (void* voice, int layer) noexcept;
    // The tiles' next frame ahead (ARCHITECTURE §11.14, §13.13): asked for at the end of a block,
    // a frame before it is needed (a note's first: when the note is that near), rendered on a
    // helper, or here a slice at the end of each block (planTileFrames) so that it is whole when
    // the next block needs it; taken when the frame playing runs out. Changes for the tiles that
    // come meanwhile wait for it. settleTiles: whole now (a helper's waited for or run here, the
    // rest of a sliced one at once). dropTileFrame: asked and not to be heard (its note is over):
    // a helper's is waited for, a sliced one left as it is, and the make-up gain's history put
    // back, so that the next start() begins as if it had never been asked for.
    static void tileJob (void* part, int) noexcept;
    static void beginTileFrame (Part& p) noexcept;
    static bool sliceTileFrame (Part& p, double upTo) noexcept;
    void planTileFrames (Voice& v, int nextBlock) noexcept;
    void askTileFrame (Part& p) noexcept;
    void takeTileFrame (Part& p) noexcept;
    void settleTiles (Part& p) noexcept;
    void dropTileFrame (Part& p) noexcept;
    // The frames ahead (the layer streams' and the tiles') to the helpers or rendered here.
    void useHelpersAhead (bool onHelpers) noexcept;
    // After each call: a wait for frames ahead that held the audio thread up moves them here for a
    // while (see the .cpp).
    void watchWaits (int count) noexcept;
    void settleAllTiles() noexcept;  // (every part's frame ahead dropped: prepare, the end)
    // The audio thread helping with the fills queued (a stream frame at a time) while there is time
    // before `until` (steady-clock ticks) for one more; true if it did any.
    bool helpFills (std::int64_t until) noexcept;
    void setTilesLive (Part& p, const TileSettings& live, float snapStrength) noexcept;
    void setTilesBend (Part& p) noexcept;
    void startNote (const Event& e) noexcept;
    Voice* takeVoice (const Voice* keep = nullptr, bool any = true) noexcept;
    void setupVoice (Voice& v, int key, int steps, float velocity, const InstrumentSettings& s) noexcept;
    void setupPart (Voice& v, Part& p, const InstrumentSettings& s, int steps, std::uint64_t seed) noexcept;
    // Placement (stage 5a): a part's layers' clouds (Classic: the whole sample's in each), and its
    // attacks' clouds set on its attack streams (after they start).
    static std::array<GrainPlace, InstrumentSettings::maxLayers> layerPlaces (const Part& p, const InstrumentSettings& s) noexcept;
    // Each layer's material (Classic: every one the whole sample's), in range.
    static std::array<LayerMaterial, InstrumentSettings::maxLayers> layerMaterials (const Part& p, const InstrumentSettings& s) noexcept;
    // Each layer's particle stage (Classic: every one the whole sample's), in range.
    static std::array<LayerParticle, InstrumentSettings::maxLayers> layerParticles (const Part& p, const InstrumentSettings& s) noexcept;
    static std::array<GrainGlitch, InstrumentSettings::maxLayers> layerGlitches (const Part& p, const InstrumentSettings& s) noexcept;
    // (2026-11-23) The voice's chord into them: the prism's copies of the chord (semitones above its
    // note), the exciter's notes in chord; and the glitches' chord tones on a part's grains.
    void withChord (const Voice& v, const InstrumentSettings& s, std::array<LayerParticle, InstrumentSettings::maxLayers>* particles,
                    std::array<LayerMaterial, InstrumentSettings::maxLayers>* materials) const noexcept;
    void chordTones (const Voice& v, Part& p, const InstrumentSettings& s) const noexcept;
    std::uint16_t snapChordOf (int steps, const InstrumentSettings& s) const noexcept;  // (2026-11-25: 0 none)
    // (2026-11-26) Tune noise's notes for a voice whose snapped chord is `snapChord`: that chord,
    // else the key's scale.
    std::uint16_t tunePcsOf (std::uint16_t snapChord) const noexcept;
    static void applyAttackGlitch (Part& p, const InstrumentSettings& s, int layers) noexcept;
    static std::array<GrainMotion, InstrumentSettings::maxLayers> layerMotions (const Voice& v, const Part& p, const InstrumentSettings& s) noexcept;
    void placeAttacks (const Voice& v, Part& p, const InstrumentSettings& s) noexcept;
    void deriveB (Voice& v, const InstrumentSettings& s) noexcept;
    void placeParts (Voice& v, const InstrumentSettings& s) noexcept;  // the parts' clips; A's timeline values into its seconds
    // The voice's samples (v.piece) for the settings at timeline time t (as a note starts there),
    // and each part's engines on its sample (no allocation; false: it could not be).
    void choosePieces (Voice& v, const InstrumentSettings& s, double t) const noexcept;
    bool bindPart (Voice& v, int track) noexcept;
    // Over its clips' overlap on a track the current voice and a new one on the next clip
    // crossfade by where the playhead is; between clips (inside the timeline) a voice is silent.
    bool startOverlap (Voice& v, int track, int piece, double from, double to) noexcept;
    void gapGate (Voice& v, const InstrumentSettings& s, double t) const noexcept;
    double timelineNow (const Voice& v) const noexcept;               // where its main playhead is on the timeline
    float partGain (int part, int piece, const InstrumentSettings& s) const noexcept;
    void computePowers (Part& p) noexcept;
    void applyLive (Voice& v) noexcept;
    void applyChanges (Voice& v, const InstrumentSettings& s, const std::array<GrainProgram, InstrumentSettings::maxLayers>& next,
                       int layers) noexcept;
    // false: not now (one at a time, every 40 ms at most). With a track and piece: the new voice
    // plays that sample of it and the two crossfade by where the playhead is from fadeFrom to
    // fadeTo (an overlap of clips; else over 30 ms as ever).
    bool restart (Voice& v, bool toStart = false, int track = -1, int piece = -1, double fadeFrom = 0.0, double fadeTo = 0.0) noexcept;
    void setupFilter (Voice& v, const InstrumentSettings& s) noexcept;
    void releaseKey (int key, int offset) noexcept;
    // The note's root shift (semitones) times a follow amount, as a read ratio.
    double followRatio (int steps, float follow) const noexcept;
    void freezeVoice (Voice& v) noexcept;  // its playheads stand still (freeze on release)
    void releaseVoice (Voice& v) noexcept;
    void fadeOverlaps (double sampleRate) noexcept;  // a voice fading out over an overlap: over 30 ms now
    double restartFadeOut (const Voice& newVoice) const noexcept;
    void queue (const Event& e) noexcept;
    void retire (Voice& v) noexcept;
    void renderVoice (Voice& v, float* left, float* right, int count) noexcept;
    void layeredLevels (const Voice& v, const Part& p, float& time, float& tiles) const noexcept;
    bool classicFor (const InstrumentSettings& s) const noexcept { return classicPrepared && s.layerMode == LayerMode::classic; }
    // Classic: each part's curves (its keep and its way along the A/B curve) for these settings.
    void bandCurvesOf (Voice& v, const InstrumentSettings& s) noexcept;
    void partLevels (const Voice& v, const Part& p, float& time, float& tiles) const noexcept;
    bool timeReady (Voice& v) noexcept;

    const SlotAsset* asset = nullptr;   // A's first sample (firstPiece (0))
    const SlotAsset* assetB = nullptr;  // B's (null: B has none)
    Pieces pieces;
    double ratioB = 1.0;
    float matchB = 1.0f;
    std::array<std::array<float, maxPieces>, 2> pieceMatch {};  // each sample to A's loudness (Match B to A); A's first 1
    bool classicPrepared = false;
    RealtimeWorkers* workers = nullptr;
    int latencySamples = 256;
    InstrumentSettings pending;
    std::array<std::unique_ptr<Voice>, maxVoices> voices;
    Voice* current = nullptr;   // the latest note
    Voice* tail = nullptr;      // the one before, releasing
    std::array<Event, 256> events {};
    int numEvents = 0;
    std::int64_t now = 0;       // internal samples rendered
    double timeline = 0.0;      // global sync: samples the shared timeline has run
    double motionSong = 0.0;    // samples on the free movements' clock (the song's while the host plays)
    double motionBar = 0.0;     // bars on it (breathing's: the song's bar while the host plays)
    double barSamples() const noexcept;  // a bar at the settings' tempo
    ParticleSink* particleSink = nullptr;
    bool restartPending = false;
    bool jumpPending = false;   // jumpToStart() asked
    int bendSteps = 0;          // the pitch bend now
    float bendSemitones = 0.0f;
    std::int64_t nextRestart = 0;  // not before (at most one every 40 ms)
    std::int64_t nextLive = 0;     // the controls followed next (every 256 samples at most)
    std::uint64_t noteCount = 0;
    bool waitForFills = false;
    bool snapRestarts = false;  // (tests: setSnapRestartsForTests)
    bool tilesOnHelpers = true;  // the tiles' frames ahead to the helpers (else here)
    bool aheadAllowed = true;    // frames ahead on the helpers at all (benchmarks: never)
    double workCeiling = firstGrainWorkCeiling();  // (2026-11-18) the grains' work ceiling (0: none)
    static double firstGrainWorkCeiling() noexcept;
    void shareWorkCeiling() noexcept;
    bool aheadHere = false;      // ... rendered here for now (a slow wait)
    std::int64_t aheadUntil = 0, aheadTried = 0;  // until when (samples); when last tried again
    int aheadSteps = 0;          // times the while doubled
    mutable std::int64_t tileWaited = 0;  // settleTiles' longest wait in this call (ticks)
    mutable std::int64_t tileWaitedAll = 0;  // ... and all of them (Stats::waitMs)
    double waitShare = 0.25, helpShare = 0.0;
    std::int64_t waitDeadline = 0;  // steady-clock ticks until which this render() may wait
    int fillDelay = 0;
    bool levels = true, timePart = true, tilesPart = true;
    Stats counters;
    // Keys held, oldest first (releasing the newest while an older one is held goes back to it).
    struct Held
    {
        int key = 0, steps = 0;
        float velocity = 1.0f;
    };
    std::array<Held, 16> heldKeys {};
    int numHeld = 0;
    std::vector<float> timeBuffer[2][2], transientBuffer[2][2];  // [part][channel], a chunk each
    // (stage 5e) the room's sends: each part's time-domain grains' [part][send][channel], and the
    // voices' together after their envelopes [send][channel], a chunk each; the fog.
    std::vector<float> timeSend[2][room::numSends][2], roomSend[room::numSends][2];
    dsp::Fog fog;
    dsp::Strings strings;
    std::array<dsp::Glass, Room::maxPanes> glass;
    std::array<dsp::TalkGlass, Room::maxPanes> talkGlass;  // (2026-11-09: the panes' other kinds)
    std::array<dsp::FrostGlass, Room::maxPanes> frostGlass;
    std::array<dsp::ShatterGlass, Room::maxPanes> shatterGlass;
    std::array<dsp::ShiftGlass, Room::maxPanes> shiftGlass;
    std::uint16_t lastChord = 0;  // the chord of the latest note (pitch classes, bits; renderRoom's)
    std::uint16_t chordHeld = 0;  // (2026-11-23) the chord input's (setChord)
    std::array<int, maxChordNotes> chordNotes {};  // (2026-11-25) ... its notes (setChordNotes)
    int numChordNotes = 0;
    void renderRoom (float* left, float* right, int count) noexcept;
    std::array<std::array<LayerShareTable, maxPieces>, 2> shares;  // each sample's
    std::array<std::array<std::array<float, InstrumentSettings::maxLayers>, maxPieces>, 2> layerEnergy {};  // each sample's layers' mean energy per frame
};

} // namespace gss
