#pragma once

// Spectral tile engine (grain shape >= 0.6, architecture §3, prototype proto/gss/tiles.py),
// one instance per voice. Reads the slot asset's stored STFT directly: each frequency band of
// each timbre layer runs its own stream of tiles (random length, random source position around
// the playhead); the tiles of one band are power-averaged with their envelopes as weights, the
// bands crossfade with their raised-cosine weights, and the layers' powers add (the prototype
// divides by the summed weights per bin instead; for steady material the expected level is
// the same, and per-band weights need no per-bin divisor or per-layer pass). Only the pitched
// share of each bin moves (PRODUCT_SPEC P2): with power T and pitched share s, s^2 T moves with
// its region and (1 - s)^2 T stays put, rendered only by the voice that owns the static parts;
// where a region does not move the two coincide and the owner gets the whole T. The per-region
// snap correction times the snap strength plus the voice's diatonic
// shift moves each region to its target bins (region-of-influence remap, no extra analysis).
// Phases: identity phase locking to the output peaks, linked stereo (one shared offset per
// peak; both channels keep their source phase difference). Output by overlap-add, `hop`
// samples per frame.
//
// Level (K9): the averaged tiles keep the layers' powers, but the overlap-add of frames whose
// phases do not follow on from each other (noise, whose peaks move from frame to frame) loses
// up to 6 dB. The engine compares the power its frames should have with what the overlap-add
// gives, over about 0.3 s, and makes up the difference (at most 6 dB): only from what it has
// already rendered, so it works in real time and renders the same every time. Each output hop
// is compared with the frames it is made of (their powers weighted by their windows' shares of
// it), counted only once the overlap-add is full and while those frames lie within 10 dB of
// each other (not where sound comes in after silence, or swells fast). The first comparison of a note starts
// from three hops' worth of the ratio the engine's previous note ended on (none: no make-up),
// so a few hops cannot swing it.
//
// Cost notes: how far each region moves depends only on the source frame and the settings, so
// it is computed once per source frame (eight regions at a time) and cached until the snap
// strength or the voice changes. Each tile is first weighted over its band eight bins at a
// time, then moved region run by region run (eight at a time where a run is long enough);
// the per-bin loops are branch-free.
//
// Placement (stage 5a, Placement.h): a layer's tiles (Classic: every band's, from places[0]) can
// sit in a cloud. A placed tile is born at a point of it, and its powers are mixed by the point's
// matrix as amplitudes would be, the two channels' cross term from their phase difference at each
// bin (what the grains' sum of the channels gives); its level and its share of the dark path's
// low-pass go in as that response's power (|1 - d + d H|^2 at each bin). The tiles are not heard
// late (a frame is 43 ms). Unplaced tiles add as before; no draws are made for centred clouds.
//
// Material (stage 5c, Material.h): a layer's stretch, strip and exciter, as the layer streams'.
// Each region's move and strip gain are worked out once per layer and source frame (a small
// cache, filled as tiles read the frame); a tile's region moves then come from them (its band's
// regions only), its pitched powers take the strip's gains (squared), and its strong regions'
// peaks (+-3 bins) are added again at their in-key harmonics, each a record of its own so the
// phase locking knows its frequency. Off, nothing of this runs: the tiles render as before.
//
// Particle stage (stage 5d, ParticleFx.h): each band of a layer can run late by its dispersion
// (whole frames, from the note's start: its tiles spawn and read on a clock that many frames
// behind); a layer's prism has each tile draw its copies (kept with the amount's chance), each
// added as the tile is, its pitched share alone, moved by the copy's steps (tables of their own
// after the random steps'), mixed at the copy's cloud's point; the layer and its copies at
// 1 / sqrt (1 + copies x amount). Off, the tiles render as before (no draws made).
//
// prepare() allocates; start(), setSnapStrength() and renderFrame() do not (real-time safe).

#include "core/asset/SlotAsset.h"
#include "core/dsp/RealFft.h"
#include "core/engine/Curves.h"
#include "core/engine/GrainEngine.h"  // GrainProgram
#include "core/engine/GrainShape.h"
#include "core/engine/Material.h"
#include "core/engine/NoiseTune.h"
#include "core/engine/ParticleFx.h"
#include "core/engine/Particles.h"
#include "core/engine/Placement.h"
#include "core/engine/RegionRun.h"
#include "core/engine/Room.h"

#include <array>
#include <complex>
#include <cstdint>
#include <memory>
#include <vector>

namespace gss
{

struct TileSettings
{
    float shape = 1.0f;         // grain shape s; band width and tile length follow shapeDims
    double startSec = 4.0;      // playhead start in the source
    double speed = 1.0;         // source seconds per output second
    double spraySec = 0.15;     // random source offset of each tile (+-)
    float overlap = 2.0f;       // tiles per band at any time, on average
    float tileJitter = 0.2f;    // random tile length (+-)
    int steps = 0;              // diatonic steps of this voice
    float snapStrength = 1.0f;  // share of each region's snap correction applied, 0..1 (modulatable)
    std::uint16_t chordPcs = 0;  // (2026-11-25) snap to the chord: pitch classes pulled to these (0: none)
    int numLayers = 6;          // layers rendered (the first n of the asset)
    bool withStatic = true;     // also render the static (unpitched) share: the voice that owns it
    float pitchedGain = 1.0f, staticGain = 1.0f;  // the tonal / noise balance (S3-6, amplitude)
    // The unpitched share moved too (S3-6): by this ratio (the root's shift times how far the
    // noise follows it) and its regions' noise corrections times this strength (noise snap).
    float noiseRatio = 1.0f, noiseSnap = 0.0f;
    // (2026-11-26) Tune noise (NoiseTune.h): the unpitched share rung on these pitch classes'
    // notes, this strongly (0: as it was). Live: setNoiseTune.
    float noiseTune = 0.0f;
    std::uint16_t tunePcs = 0;
    // Each tile a random number of scale steps up or down, up to this many (0..3; S3-6, the
    // pitch random: always in the key).
    int randomSteps = 0;
    // Each layer's playhead (per-layer playheads, PRODUCT_SPEC §5): its source position offset,
    // speed and spray multipliers, and gain (amplitude; its tiles' powers scale by its square, a
    // layer at 0 is not rendered). The defaults put every layer on the main playhead.
    std::array<GrainProgram, 16> layers {};
    // Classic (S3-5): every band's playhead from the curves at the band's place along them,
    // instead of the layers' (theirs then unused; the curves are kept by the caller).
    BandCurves curves;
    // Where each layer's tiles are born (stage 5a; Classic: places[0] for every band). Live: for
    // tiles from then on.
    std::array<GrainPlace, 16> places {};
    // How they move while they sound (stage 5b; Classic: motions[0] for every band), for tiles
    // from then on.
    std::array<GrainMotion, 16> motions {};
    // Each layer's material (stage 5c; Classic: materials[0] for every layer). Live.
    std::array<LayerMaterial, 16> materials {};
    // Each layer's particle stage (stage 5d; Classic: particles[0] for every layer): the
    // dispersion and the chords from start(), the prism's width and amount live. particleSeed: the
    // note's (the dispersion's random order, as the grains').
    std::array<LayerParticle, 16> particles {};
    std::uint64_t particleSeed = 0;
    double particleElapsedSec = 0.0;          // how far into the note the voice begins (a restart's: its late bands in already)
    PrismCopies prismCopies = particle::everyLayer (particle::maxPrismVoices);  // the most copies each layer's chord gets (the grains': as many as were prepared)
    // The gravity well (stage 5e): tiles born near it slide towards it and fade (no pitch: a tile's
    // frames are whole). Live, for tiles from then on.
    GravityWell well {};
    // The room's objects (stage 5e, Room.h): each tile sends its share to each by where it is, as
    // a spectrum of its own synthesised with the frame's phases (renderFrame's sends). Live.
    Room room {};
};

class TileEngine
{
    friend struct TileEngineTestAccess;  // the per-bin model test in tests/CoreTests.cpp

public:
    TileEngine();
    ~TileEngine();
    // (2026-11-25) Snap to the chord: the pitch classes pulled to these (0: the key's alone), from now.
    void setChordMap (std::uint16_t pcs) noexcept;
    // (2026-11-26) Tune noise: how strongly, on which notes, from the next frame.
    void setNoiseTune (float strength, std::uint16_t pcs) noexcept;

    // Allocates for this asset; must be called again if the asset changes. maxLayers <= 16.
    // Leaves the engine started with default settings (all prepared layers).
    void prepare (const SlotAsset& asset, int maxLayers);
    // Another sample of the same shape (rate, FFT size, hop, layers; regions within what was
    // prepared) from the next start(): its layers' weights, its frames' caches forgotten. False
    // (nothing changed) if it does not fit. Nothing pending (settle first). Real-time safe.
    bool bind (const SlotAsset& asset) noexcept;
    // Note-on: resets the tile streams for these settings. Real-time safe.
    void start (const TileSettings& settings, std::uint64_t seed) noexcept;
    // Modulation of the snap strength, from the next frame on. Real-time safe.
    void setSnapStrength (float strength) noexcept;
    // Pitch bend (S3-7): the voice's steps plus these, and these semitones on top (continuous),
    // for the pitched share, from the next frame on. Real-time safe.
    void setBend (int extraSteps, float semitones) noexcept;
    // Live (a sounding note follows the controls): the spray and each layer's spray scale for
    // tiles spawned from now on, each layer's gain at once, a new speed or layer speed with
    // every layer's playhead going on from where it reads now. The shape, start, offsets,
    // steps and layers stay (those take a new note). Real-time safe.
    void setLive (const TileSettings& settings) noexcept;
    // Adds the next `hop()` samples to outLeft / outRight (and, with the room's objects on, their
    // sends to sendOut: room::numSends pairs, left and right; null: none). Real-time safe.
    void renderFrame (float* outLeft, float* outRight, float* const* sendOut = nullptr) noexcept;
    // The same frame in steps, for a caller with a deadline every block (ARCHITECTURE 13.13):
    // beginFrame() opens it; continueFrame() goes on with it until at least `upTo` of its work is
    // done (0..1, by nominal weights: the bands by their width, the transforms; 1: all of it) and
    // says whether the frame is whole. The same buffers at every call of a frame (they are added
    // to at its last steps only). While a frame is open nothing else of the engine is called but
    // start(), which forgets it (and, for a frame given up, what leads to that start(): bind(),
    // setParticleSink(), setMakeUpRatio(), forgetHistory()). However the steps fall, the samples
    // are renderFrame()'s.
    // continueFrame() with no frame open does nothing (true). Real-time safe.
    void beginFrame() noexcept;
    bool continueFrame (float* outLeft, float* outRight, float* const* sendOut = nullptr, double upTo = 1.0) noexcept;
    // How much of the open frame's work is done (1: none open).
    double frameDone() const noexcept
    {
        return frameStage == FrameStage::none ? 1.0 : static_cast<double> (workDone) / static_cast<double> (workTotal);
    }
    // Display: every tile started (of a layer that sounds) is told to `sink` (null: none).
    void setParticleSink (ParticleSink* sink, int slot = 0) noexcept
    {
        particleSink = sink;
        particleSlot = static_cast<std::uint8_t> (slot);
    }

    int hop() const noexcept { return asset != nullptr ? asset->hop : 0; }
    static constexpr int maxBands = 160;  // bands per layer at most (the narrowest layout)
    int numBands() const noexcept { return static_cast<int> (bands.size()); }
    // Summed power of the last rendered frame per output bin (numBins values), for tests and
    // meters.
    const float* framePower (int channel) const noexcept { return channel == 0 ? powerLeft.data() : powerRight.data(); }
    // The region-move cache is on by default; tests turn it off to check it changes nothing.
    void setRegionCacheEnabled (bool enabled) noexcept;
    // The make-up gain for the overlap-add's loss now (1 = none), and switching it off (tests).
    float synthesisGain() const noexcept { return synthGain; }
    // Forgets what the previous note ended on (the next starts as a fresh engine's would).
    void forgetHistory() noexcept { lastRatio = 0.0; }
    // That history (what the last frame left of the make-up gain's measure; 0: none): read before
    // a frame that may never be heard and put back if it was not, the next start() begins as if
    // the frame had never been rendered.
    double makeUpRatio() const noexcept { return lastRatio; }
    void setMakeUpRatio (double ratio) noexcept { lastRatio = ratio; }
    void setSynthesisMakeUp (bool enabled) noexcept { makeUp = enabled; }

    // Classic, for display (S3-8): each band's place along the curves, where its playhead reads
    // after `frames` frames (the tiles heard then, source seconds) and its spray, up to `max` of
    // them (evenly spread when there are more); 0 when not Classic. Reads only what start() and
    // setLive() set: safe while another thread renders a frame.
    int displayBands (float* x, double* at, double* spray, int max, int frames) const noexcept;

private:
    struct Band
    {
        int lo = 0, hi = 0;            // bin range [lo, hi)
        std::size_t weightOffset = 0;  // into bandWeights, hi - lo entries
    };
    struct Tile
    {
        int start = 0;   // output frame of the tile's first frame
        int length = 0;  // frames
        int source = 0;  // source frame of the tile's first frame
        bool kept = true;  // drawn by its layer's keep (A/B); not kept: not rendered, nor shown
        std::uint8_t variant = 3;  // its steps' table: maxRandomSteps + its random steps
        bool placed = false;       // in a cloud: its point's matrix and dark share (Placement.h)
        float ll = 1.0f, lr = 0.0f, rl = 0.0f, rr = 1.0f, dark = 0.0f;
        bool moving = false;       // (stage 5b) its point moves, frame by frame, from its offset from its cloud's centre
        float offU = 0.0f, offW = 0.0f, seed = 0.0f;
        std::uint8_t copies = 0;   // (stage 5d) its prism copies kept: bit j for copy j
        float well = 0.0f;         // (stage 5e) the gravity well's pull on it
        std::uint8_t sends = 0;    // (stage 5e) the room's objects it sends to where it was born, and how much
        float send[room::numSends] {};
    };
    static constexpr int maxTilesPerStream = 6;
    struct Stream
    {
        Tile tiles[maxTilesPerStream];
        int count = 0;
        double nextSpawn = 0.0;  // output frame of the next tile
        double shiftSec = 0.0;   // (stage 5d) a late band's read moved by a speed change (it goes on from where it reads, as the grains')
    };
    static constexpr int deltaSlots = 256;  // source frames whose region moves are cached
    static constexpr int maxRandomSteps = 3, numVariants = 2 * maxRandomSteps + 1;
    // (stage 5d) the prism copies' tables after the random steps' (particle::prismIntervals), with
    // fewer cached frames each.
    // (the prism's: one per interval any chord uses, then the chord input's three copies)
    static constexpr int numPrismTables = static_cast<int> (particle::prismIntervals.size()) + particle::maxPrismVoices, numTables = numVariants + numPrismTables;
    static constexpr int prismSlots = 128;

    void layoutBands (int bandSemitones);
    // ahead: frames the band's clock is ahead of where it reads (a late band's entry before its lag).
    void spawnTiles (Stream& stream, const GrainProgram& program, int frameIndex, int layer = -1, const Band* band = nullptr, int ahead = 0) noexcept;
    const std::int16_t* regionDeltas (int sourceFrame, int variant = maxRandomSteps) noexcept;
    const std::int16_t* staticRegionDeltas (int sourceFrame) noexcept;  // the unpitched share's (noise follow / snap)
    bool movesStatic() const noexcept { return settings.withStatic && (settings.noiseRatio != 1.0f || settings.noiseSnap > 0.0f); }
    // frameIndex: the tile's clock (its band's, late by its dispersion); clock: the output frame (its
    // movement's time). copy >= 0: the tile's prism copy j instead (stage 5d).
    void accumulateTile (int layer, const Band& band, const Tile& tile, int frameIndex, float envelopeShare, const GrainProgram& program,
                         int clock, int copy = -1) noexcept;
    // A placed tile's powers over its band (source bins from band.lo, `width` of them) mixed by its
    // matrix and dark share (pitchedOnly: only its pitched part, a prism copy's).
    void placeTile (const Tile& tile, int sourceFrame, int bandLo, int width, bool pitchedOnly = false) noexcept;
    // (stage 5d) the frames a layer's band runs late; its prism's gain (the layer and its copies).
    std::vector<std::int16_t> bandLag;    // [layer][band]: frames it reads late
    std::vector<std::int16_t> bandEntry;  // ... and frames until it comes in (as late, or less for a restart's voice)
    void layOutLags() noexcept;
    float prismGainOf (int layer) const noexcept;
    const LayerParticle& particleOf (int layer) const noexcept
    {
        return settings.particles[static_cast<std::size_t> (settings.curves.on() ? 0 : std::clamp (layer, 0, 15))];
    }
    void forgetDeltas() noexcept;
    const GrainPlace& placeOf (int layer) const noexcept
    {
        return settings.places[static_cast<std::size_t> (settings.curves.on() ? 0 : std::clamp (layer, 0, 15))];
    }
    const GrainMotion& motionOf (int layer) const noexcept
    {
        return settings.motions[static_cast<std::size_t> (settings.curves.on() ? 0 : std::clamp (layer, 0, 15))];
    }
    // The playhead band q's tiles of a layer follow: the layer's, or (Classic) the band's.
    const GrainProgram& programOf (int layer, std::size_t q) const noexcept
    {
        return settings.curves.on() ? bandPrograms[q] : settings.layers[static_cast<std::size_t> (layer)];
    }
    // A frame's steps (beginFrame / continueFrame), in this order: each (layer, band)'s tiles; the
    // phases; the left channel's transform; the right one's, the make-up gain and the hop out;
    // each send; the overlap-adds moved on. Their nominal work: a band that sounds four times its
    // width, the phases and each transform the bands' widths together (workUnit), a send that is
    // on twice that, the end a quarter.
    enum class FrameStage { none, bands, phases, left, right, sends, end };
    void bandStep() noexcept;
    void phaseStep() noexcept;
    void leftStep() noexcept;
    void rightStep (float* outLeft, float* outRight) noexcept;
    void sendStep (float* const* sendOut) noexcept;
    void endStep() noexcept;
    std::int64_t bandWork (int layer, std::size_t q) const noexcept
    {
        return programOf (layer, q).gain <= 0.0f ? 0 : 4 * static_cast<std::int64_t> (std::max (1, bands[q].hi - bands[q].lo));
    }
    std::int64_t sendWork (int k) const noexcept
    {
        return settings.room.on() && ((room::activeSends (settings.room) >> k) & 1u) != 0u ? 2 * workUnit : 0;
    }
    std::int64_t endWork() const noexcept { return std::max<std::int64_t> (1, workUnit / 4); }
    FrameStage frameStage = FrameStage::none;
    int frameM = 0, stepLayer = 0, stepSend = 0;  // the open frame's index; the next band's layer, the next send
    std::size_t stepBand = 0;
    double stepPower = 0.0;                       // the frame's power (phaseStep, for the make-up gain)
    float gainStep = 0.0f, gainTarget = 1.0f;     // the make-up gain's ramp over the hop out, where it ends
    std::int64_t workDone = 0, workTotal = 1, workUnit = 1;
    // (stage 5e) each send's power at each output bin this frame, and its overlap-add
    std::vector<float> busLeft[room::numSends], busRight[room::numSends], busOla[room::numSends][2];
    unsigned busUsed = 0;                      // the sends some tile went to this frame
    std::array<int, room::numSends> busLive {};  // frames each send's overlap-add still holds a tail
    // Region of sourceFrame holding sourceBin (absolute index into the region arrays).
    std::size_t regionOf (int sourceFrame, int sourceBin) const noexcept;
    // Output frequency of the peak a contribution from (sourceFrame, sourceBin) carries: the
    // region's measured frequency, moved by its shift unless `unshifted` (the static share,
    // which stays put) or the region is unsnapped.
    float peakOutHz (int sourceFrame, int sourceBin, bool unshifted, int variant = maxRandomSteps) const noexcept;
    // The same for a record's contribution: its layer's material (the region's move, or the
    // harmonic it was added at) where it has one.
    float outHzOf (std::uint32_t record, int sourceBin, bool unshifted) noexcept;
    // The material (stage 5c): a layer's, its frame's regions in the cache (filled if need be:
    // offset of its entries), its tile's region moves for a band (regions [from, to) of the frame;
    // into materialDeltas), its out frequency.
    const LayerMaterial& materialOf (int layer) const noexcept
    {
        return settings.materials[static_cast<std::size_t> (settings.curves.on() ? 0 : std::clamp (layer, 0, 15))];
    }
    std::size_t materialFrame (int layer, int sourceFrame) noexcept;
    void materialMoves (std::size_t at, int sourceFrame, int from, int to, int variant) noexcept;
    float materialOutHz (std::size_t at, std::size_t region, int index, int variant) const noexcept;
    void forgetMaterials() noexcept;
    std::complex<float> phasor (int channel, int sourceFrame, int sourceBin) const noexcept;
    std::uint64_t nextRandom() noexcept;
    double uniform (double lo, double hi) noexcept;

    const SlotAsset* asset = nullptr;
    int maxLayers = 0;
    TileSettings settings;
    int bandSemitonesLaidOut = -1;
    std::vector<Band> bands;
    std::vector<float> bandX;               // each band's place along the curves
    std::vector<float> bandPlace;           // ... and along frequency (stage 5d: the dispersion's), 0 low .. 1 high
    std::vector<float> spectralPlaces;      // ... and the spectral motion's, in the sample's own range (2026-11-25)
    std::vector<GrainProgram> bandPrograms; // Classic: each band's playhead
    std::vector<float> bandWeights;   // raised-cosine weight of each band at each of its bins
    std::size_t weightStride = 0;     // capacity of bandWeights
    std::vector<float> wSquared;      // [layer][bin] W^2
    std::vector<float> layerWeights;  // [layer][bandWeights index] band weight x W^2
    std::vector<Stream> streams;      // [layer][band]
    int frameIndex = 0;
    double synthMeasured = 0.0, synthExpected = 0.0;  // decaying sums
    double lastRatio = 0.0;                            // expected / measured at the last note's end (0: none)
    std::vector<double> recentPower, segmentWeight;    // the last n / hop frames' powers; each window segment's share
    float synthGain = 1.0f;
    bool makeUp = true;
    std::uint64_t rngState = 0;
    float tileFrames = 1.0f;
    float shiftByPitchClass[numTables][12] {};  // semitones (a bend: not whole), per random steps' table (and prism copy's)
    int bendSteps = 0;
    float bendSemitones = 0.0f;
    void shiftTables() noexcept;
    float shiftRatio[numTables][16] {};  // 2^(shift / 12) per pitch class; [12..15] = 1 (stays put)

    std::vector<std::int16_t> deltaCache;          // [variant][slot][maxRegionsPerFrame]
    std::array<std::array<int, deltaSlots>, numTables> deltaFrame {};  // source frame held by each slot, -1 = none (prism tables: prismSlots of them)
    std::vector<std::int16_t> staticDeltaCache;    // the same for the unpitched share's moves
    std::array<int, deltaSlots> staticDeltaFrame {};
    std::vector<std::int8_t> zeroPc;               // (every region moves with the root)
    // The material's cache (stage 5c): per layer and slot (materialSlots source frames each), per
    // region: the pitch class its shift is by, its semitones from its measured pitch (snap,
    // stretch), its strip gain, strong (an exciter's source); per layer and slot: the frame held
    // (-1: none) and its stretch reference (kept from the frame before while that partial is there).
    static constexpr int materialSlots = 32;
    std::vector<std::int8_t> materialPc;
    std::vector<float> materialSemis, materialGain, materialEnergy;
    std::vector<std::uint8_t> materialStrong;
    std::vector<int> materialHeld;
    std::vector<float> materialEnergyBefore;       // (the frame before's, for the stretch's reference)
    std::size_t harmonicRecordLimit = 0;           // the harmonics' records stop here (the tiles' own always fit)
    // A layer's pitched energy in each region of a frame (into `out`); returns the loudest.
    float frameEnergies (std::size_t layer, int sourceFrame, float* out) const noexcept;
    std::vector<std::int16_t> materialDeltas;      // a tile's region moves
    std::vector<float> exciteLeft, exciteRight;    // a harmonic's powers
    // (2026-11-26) Tune noise: its comb (amplitudes a bin) and a run list's powers through it.
    noisetune::Comb tuneComb;
    std::vector<float> tuneMask, tuneLeft, tuneRight;
    bool tuneOn = false;
    void buildTune() noexcept;
    float staticShiftRatio[16] {};
    bool regionCacheEnabled = true;
    ParticleSink* particleSink = nullptr;
    std::uint8_t particleSlot = 0;

    // Tiles rendered in the current frame; a tile's index identifies it in the payloads.
    std::vector<std::int32_t> recordFrame;  // source frame of each record (index 0 unused)
    std::vector<std::uint8_t> recordVariant;  // ... and its steps' table
    std::vector<std::uint8_t> recordLayer, recordHarmonic;  // ... its layer and (material) harmonic: 0 none, 1 the partial
    std::uint32_t numRecords = 1;

    // One tile's weighted powers over its band (indexed by source bin - band.lo), before
    // moving: whole, pitched share, static share; and its runs: moved ones, unmoved ones, and
    // the source ranges of the moved ones (where their static share stays).
    std::vector<float> totalLeft, totalRight, pitchedLeft, pitchedRight, staticLeft, staticRight;
    std::vector<RegionRun> movedRuns, stillRuns, staticRuns;
    std::vector<RegionRun> togetherRuns, staticMovedRuns;  // the unpitched share moving: both at one move / it at its own
    // Whole frame: summed powers and the loudest single contribution per output bin, as
    // (record << 16) | uint16 (delta) (see accumulateRuns).
    std::vector<float> powerLeft, powerRight, loudest, magLeft, magRight, combined;
    std::vector<std::uint32_t> winPayload;
    // Phase state: unit phasors of the previous output frame, per channel.
    std::vector<std::complex<float>> prevLeft, prevRight, specLeft, specRight;
    std::vector<std::complex<float>> binAdvance;  // rotation for one hop at each bin centre
    std::vector<std::complex<float>> phaseTable;  // 4096 unit phasors for the stored phases
    std::vector<float> darkRe, darkPower;         // the dark path's response at each bin: real part, power
    std::vector<float> timeBuffer, window, olaLeft, olaRight;
    std::unique_ptr<dsp::RealFft> fft;
};

// Adds one tile's weighted powers (tileLeft / tileRight, indexed by source bin - bandLo) to the
// frame at source bin + delta for each run, and keeps the loudest single contribution per
// output bin in loudest / winners as (record << 16) | uint16 (delta), or with the delta field set
// to staticPayloadMark for a static share (which has delta 0; real deltas never reach -32768).
// Runs go in two passes,
// even then odd, so neighbouring runs are not written back to back. The AVX2 version reads and
// writes whole eight-bin windows (the lanes past a run's end add zero), so the tile arrays
// need 8 floats past the band and the frame arrays 8 past numBins; runs must keep
// lo + delta >= 0 and hi + delta <= numBins. Both versions give identical results.
constexpr std::uint32_t staticPayloadMark = 0x8000u;
void accumulateRuns (const RegionRun* runs, int numRuns, const float* tileLeft, const float* tileRight, int bandLo,
                     std::uint32_t record, float* powerLeft, float* powerRight, float* loudest,
                     std::uint32_t* winners, bool markStatic = false) noexcept;
void accumulateRunsScalar (const RegionRun* runs, int numRuns, const float* tileLeft, const float* tileRight, int bandLo,
                           std::uint32_t record, float* powerLeft, float* powerRight, float* loudest,
                           std::uint32_t* winners, bool markStatic = false) noexcept;


// Bins each of n regions moves: round (hz * (ratio - 1) / binHz) with ratio =
// shiftRatio16[pc & 15] * 2^(strength * correction / 12), saturated to int16. Eight regions at
// a time with AVX2; the scalar version is the reference for the tests.
void computeRegionDeltas (const float* hz, const std::int8_t* pc, const dsp::half* correction, int n,
                          const float* shiftRatio16, float strength, float invBinHz, std::int16_t* out) noexcept;
void computeRegionDeltasScalar (const float* hz, const std::int8_t* pc, const dsp::half* correction, int n,
                                const float* shiftRatio16, float strength, float invBinHz, std::int16_t* out) noexcept;

} // namespace gss
