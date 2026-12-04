#pragma once

// One voice of the time-domain engine (architecture §3 "T"): a LayerStream per timbre layer
// feeding a GrainEngine, with one grain stream per layer, or per layer and sub-band for grain
// shapes above 0 (layouts looked up in a TimeBandLayoutTable shared by all voices). The
// streams are rendered just as far as the grains read.
//
// Note-on (K5): start() puts each stream's first frame where the grains' earliest read needs it
// (pre-roll, spray, octave grains) and no earlier, so no grain is moved for want of source
// (the ring must hold that window plus the guard grains keep from its oldest sample); fill() then renders the frames the first
// block reads: the burst a note-on costs, one layer at a time so helper threads can share it.
// A layer can instead continue from a StartWindow kept from an earlier note with the same
// settings (startFrom, the start-window cache), after which fill() only tops it up.
//
// Classic (S3-5): instead of the layers, the whole sample (every layer together), one stream per
// sub-band, each rendering its band alone at its own playhead from the curves (Curves.h, at the
// band's place along them): bands far apart in time need streams of their own, rings only hold
// a little around each playhead.
//
// Frames ahead between blocks (ARCHITECTURE §11.13, for machines with fewer cores): at the end of
// each render() the voice works out the frames the next piece will render (those it will need and
// those rendered ahead, as fill() and the frame ahead would then) and hands them to the helper
// threads (setHelpers; without helpers it renders them there and then). They render them between
// blocks (a voice's first piece too: none of its frames ahead are rendered in it, 2026-11-13);
// every call that touches the streams first waits for them (taking any still queued
// itself), so the streams are only ever used by one thread at a time and a frame comes out the same
// whichever thread renders it: renders are the same with or without helpers. A change of settings
// between blocks reaches the frames rendered after it, as before; the ones already rendered ahead
// keep the settings they were rendered with.
//
// Catching up (2026-11-12, ARCHITECTURE 13.12): a change between renders that lets the grains read
// further (a wider spray, longer grains, a faster playhead: setLive and the other setters) used to
// have the next render() render every frame of the new range at once, on the audio thread: dozens to
// hundreds of frames in one block. Now each stream is held back by what the change added (its debt,
// source samples; measured as the jump of what its grains need between the end of one render() and
// the start of the next: exactly 0 when nothing was set, and then nothing here differs), and the
// debt is paid a few frames a piece (catchUpRate source seconds a second for each stream that owes,
// and never less than a frame a piece: few streams, or short pieces, catch up
// faster), largest first. Those frames go the usual way: handed to the helpers between blocks, or
// rendered at the block's end. Until a stream is there its grains are held at the edge of what it
// holds (GrainSource::behind, GrainEngine::heldGrains): the range grows as fast as the frames
// arrive. A note's start is not held back (fill, fillSome, framesToFill: all its frames, as
// before). A range set wider between a voice's fill and its first render() is owed like the rest
// (the fill notes what it covered, noteFill: a note-on's or a restart's new voice whose controls
// moved while its streams were filled used to render the difference in its first block, 257
// frames in one block measured); a voice rendered without a fill renders its first block's frames
// there, as before.
// What follows from it: while a range grows, which grains are held depends on how many frames a
// piece renders, so on the block size (the settings land at block starts in any case); and a
// control moving all the time books small debts all the time (within the frame a moving stream is
// kept ahead by: no grain held, until it grows faster than the frames arrive).
//
// A new snap strength (2026-11-13, ARCHITECTURE 13.15): the frames rendered ahead keep the strength
// they were rendered with, and the grains read them for as far as they reach before any frame
// rendered with the new one comes: at a slow playhead for seconds, at a still one for good (the
// instrument used to start the note again for it, on a new voice). Now a stream whose grains would
// take longer than snapAgainAfter to get there, or one slow enough for it to cost no grain
// anything (below), renders again what they read, from their earliest
// read on (LayerStream::renderAgainFrom: over what the ring holds, a crossfade where the two meet,
// everything readable throughout), at the next render(). The frames are owed like a range that grew
// (the stream's debt: none rendered at once; handed to the helpers between blocks or rendered at
// the block's end), paid at snapAgainRate; a stream has one place it renders at, so until it is
// back where it was it renders nothing further on, and grains that would read past that are held
// as above (a still playhead: none; one that moves on by less than the frame the stream is kept
// ahead by meanwhile: none either, and those render again whatever the wait would have been; a
// faster one that would have waited longer than snapAgainAfter: those reaching the last of their
// range, towards the end of it). A new chord to snap to (2026-11-25, setChordMap) has every stream
// render again at once, at chordAgainRate, whatever the playhead's speed, starting a round in
// progress over (waiting for the playhead was 0.3 to 1 s at Speed 0.25 to 1). A strength that moves on meanwhile goes into the frames rendered from then, and
// when the streams are back they start again from the earliest read: one round after another
// while it moves, each grain reading the strengths of one round. Faster playheads are as before
// (the frames rendered next bring it).
//
// The particle stage (stage 5d, ParticleFx.h): each sub-band source of a layer late by its
// dispersion (from the note's start, by the note's seed); a layer's prism copies are streams of
// their own after the random steps' (stream v x layers + k: v < 2 x steps + 1 a random step,
// then copy v - (2 x steps + 1)), moved by the chord's steps, the pitched share alone, their
// grains in the copy's cloud (prismPlace), kept by the amount, late by 10 ms a copy. A layer
// whose chord has fewer copies than were prepared leaves the rest idle (nothing rendered).
//
// prepare() allocates; everything else is real-time safe.

#include "core/engine/Curves.h"
#include "core/engine/GrainEngine.h"
#include "core/engine/LayerStream.h"
#include "core/engine/NoiseTune.h"
#include "core/engine/ParticleFx.h"
#include "core/engine/TimeBands.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace gss
{

class RealtimeWorkers;

#ifdef _MSC_VER
  #pragma warning (push)
  #pragma warning (disable : 4324)  // padded for pendingAhead's own cache line, on purpose
#endif
class TimeVoice
{
public:
    TimeVoice() = default;
    ~TimeVoice();  // (waits for its frames ahead)
    TimeVoice (const TimeVoice&) = delete;
    TimeVoice& operator= (const TimeVoice&) = delete;

    // Streams run up to one frame further ahead than the grains need, rendered a frame at a
    // time between blocks (spreading the work); grains keep this many hops from a stream's
    // valid start, which moves on as the ring fills.
    static constexpr int guardFrames = 2;
    static constexpr int maxPiece = 512;  // output samples rendered between stream updates
    // Catching up with a range that grew (see the top): source seconds a second, for each stream.
    static constexpr double catchUpRate = 1.0;
    // A new snap strength (see the top): rendered again by the streams whose grains would take
    // longer than this to read their way to the frames rendered next (seconds: what they read,
    // over the playhead's speed), at this many source seconds a second each; and by those whose
    // playhead moves on by no more than a frame while they do.
    static constexpr double snapAgainAfter = 2.0;
    static constexpr double snapAgainRate = 2.0;
    // A new chord to snap to (2026-11-25, setChordMap): every stream renders again at once, whatever
    // the playhead's speed (a chord changes on the beat), at this rate.
    static constexpr double chordAgainRate = 8.0;

    // Every layer of the asset; rings of ringSamples per stream (as LayerStream::prepare) and
    // sub-band layouts from `layouts` (built for the asset's rate and FFT size, kept by the
    // caller; null: the full band only).
    // classic: the Classic streams (the whole sample, a stream per band) instead of the layers'.
    // randomSteps (Modern): room for grains a random number of scale steps up or down, up to this
    // many (S3-6, the pitch random): a stream per layer and steps, each grain from one of them.
    // copies (Modern): room for each layer's prism copies (stage 5d), each a stream; the copy streams
    // of a layer with fewer are left empty (no memory; idle).
    void prepare (const SlotAsset& asset, int ringSamples, const TimeBandLayoutTable* layouts, bool classic = false, int randomSteps = 0,
                  const PrismCopies& copies = {});
    // Another sample of the same shape read from the next start() (LayerStream::bind; waits for
    // its helpers first). False (nothing changed) if it does not fit. Real-time safe.
    bool bind (const SlotAsset& asset) noexcept;
    // Note-on: the grain streams (programs: one per layer, null = defaults; Classic: one per
    // band from `curves`, null = the main playhead), the layout for the grain shape and each
    // stream's first frame. Renders nothing.
    // particles: each layer's particle stage (stage 5d; Classic: the first for every band; null or
    // past its count: off): the dispersion and the prism's chords for this note, by the note's seed,
    // the voice beginning that far into the note (null: none).
    void start (const GrainSettings& grains, const LayerStreamSettings& stream, std::uint64_t seed,
                const GrainProgram* programs = nullptr, const BandCurves* curves = nullptr, int randomSteps = 0,
                const NoteParticles* particles = nullptr) noexcept;
    // Continues layer `layer` from a cached window instead (after start(), before the layer's
    // first fill or render). The window must come from a stream of this asset, layer and ring
    // size with this voice's layout, steps and snap strength, rendered without the unpitched
    // share, start no later than this note needs and reach at least its first frame; a voice
    // that renders the unpitched share also needs `staticPart` (that share alone, same frames;
    // ignored by other voices). Returns false and leaves the layer as start() left it otherwise.
    bool startFrom (int layer, const StartWindow& window, const StartWindow* staticPart = nullptr) noexcept;
    // Frames stream `layer` (a layer's; Classic: a band's) still has to render before the next
    // `blockSamples` of output, and rendering them (a stream is independent of the others:
    // helper threads may fill some).
    int framesToFill (int layer, int blockSamples) const noexcept;
    void fill (int layer, int blockSamples) noexcept;
    // The same a few frames at a time: at most maxFrames of them; returns the frames still to
    // render (0: filled).
    int fillSome (int layer, int blockSamples, int maxFrames) noexcept;
    // Adds the next `count` samples, rendering the streams as far as the grains read; then hands
    // the next piece's frames to the helpers (see the top).
    void render (float* left, float* right, int count) noexcept;
    // The helper threads the frames ahead go to (null: rendered at the end of render() itself);
    // kept by the caller, set before rendering.
    void setHelpers (RealtimeWorkers* workers) noexcept
    {
        settle();
        helpers = workers;
    }
    // The frames ahead to the helpers (default) or rendered at the end of render() itself, from
    // the next render() on (the same frames either way; jobs already handed out are waited for as
    // usual). Real-time safe.
    void setAheadOnHelpers (bool onHelpers) noexcept { aheadOnHelpers = onHelpers; }
    // The longest settle() waited (steady-clock ticks) since the last call, and starting over.
    std::int64_t takeWaited() noexcept
    {
        const std::int64_t w = waited;
        waited = 0;
        return w;
    }
    // Benchmarks: what render() did on its own thread since the last takeWork() (counted only):
    // the frames its grains needed at once (how many, steady-clock ticks), the frames ahead no
    // helper took, the grains' time; settle()'s waits, summed (waitedSoFar: so far since then);
    // the frames booked to be rendered again for a new snap strength (whoever renders them).
    struct Work
    {
        std::int64_t fillFrames = 0, fillTicks = 0, aheadFrames = 0, aheadTicks = 0, grainTicks = 0, waitTicks = 0;
        std::int64_t againFrames = 0;
        // (2026-11-18) the grains' work (GrainEngine::Work) and the grains in the pool after the last render
        GrainEngine::Work grains;
        int grainsNow = 0;
        double keep = 1.0;  // (the work ceiling: the chance a grain was kept at the last render)
    };
    Work takeWork() noexcept
    {
        Work w = work;
        work = {};
        w.waitTicks = waitedAll.exchange (0, std::memory_order_relaxed);
        return w;
    }
    std::int64_t waitedSoFar() const noexcept { return waitedAll.load (std::memory_order_relaxed); }
    // Waits for the frames handed to the helpers, running any still queued (urgent jobs only, none
    // of the long note-on fills). Every call that touches the streams does this first. Real-time
    // safe (it spins while a helper finishes a frame).
    void settle() const noexcept;
    // Live (a sounding note follows the controls): the per-grain settings, the speed, the
    // layers' programs (speed and spray scales, gains; every playhead going on from where it
    // reads, the offsets not used), sprays narrowed again to fit the rings, the snap strength.
    // Real-time safe.
    void setLive (const GrainSettings& grains, const GrainProgram* programs, float snapStrength, const BandCurves* curves = nullptr) noexcept;
    // Where each layer's grains are born (stage 5a; Classic: places[0] for every band; null or
    // past `count`: the centre), from now on; start() puts them all at the centre. Real-time safe.
    void setPlaces (const GrainPlace* places, int count) noexcept;
    // How each layer's grains move while they sound (stage 5b; Classic: motions[0] for every
    // band; null or past `count`: still), from now on; start() stops them. Each source's band's
    // place along frequency goes with it (its sub-band's middle; a whole layer: its rank, dark
    // to bright). Real-time safe.
    void setMotions (const GrainMotion* motions, int count) noexcept;
    // Each layer's material (stage 5c, Material.h; Classic: materials[0] for every band; null or
    // past `count`: off), from the frames rendered next; start() turns them off. Real-time safe.
    void setMaterials (const LayerMaterial* materials, int count) noexcept;
    // Each layer's glitches (2026-11-09, Glitch.h; Classic: glitches[0] for every band; null or
    // past `count`: none), for grains from now on; start() turns them off. Ratcheted and zipped
    // grains sound longer, zipped ones read further back: the sprays are fitted again, and at a
    // note's start its streams begin early enough. The beat the ratchet counts in (seconds).
    // Real-time safe.
    void setGlitches (const GrainGlitch* glitches, int count) noexcept;
    void setBeat (double seconds) noexcept
    {
        settle();
        engine.setBeat (seconds);
    }
    // The note's scale steps down for the well's fall (2026-11-09; semitones, 0 first). Real-time safe.
    void setFallSteps (const float* semis) noexcept
    {
        settle();
        engine.setFallSteps (semis);
    }
    // ... its scale steps up and its pitch (the glitches in key). Real-time safe.
    void setRiseSteps (const float* semis, double noteHz) noexcept
    {
        settle();
        engine.setRiseSteps (semis);
        engine.setNoteHz (noteHz);
    }
    // (2026-11-25) Snap to the chord: the streams' pitch classes pulled to these (0: the key's
    // alone); the frames rendered already rendered again as for a new snap. Real-time safe.
    void setChordMap (std::uint16_t pcs) noexcept;
    // (2026-11-26) Tune noise (NoiseTune.h): the unpitched share rung on these pitch classes'
    // notes, this strongly (0: as it was); the frames rendered already rendered again as for a new
    // chord. Real-time safe.
    void setNoiseTune (float strength, std::uint16_t pcs) noexcept;
    // (2026-11-23) The chord's notes for the glitches in chord: its runs up and down (semitones,
    // 0 first, placement::fallMostSteps + 1 each) and its notes above the note (0 .. 11; count 0:
    // none, the glitches in key as before). Real-time safe.
    void setChordTones (const float* rise, const float* fall, const float* notes, int count) noexcept
    {
        settle();
        engine.setChordTones (rise, fall, notes, count);
    }
    // The gravity well (stage 5e), for grains from now on. Real-time safe.
    void setWell (const GravityWell& well) noexcept
    {
        settle();
        const double before = engine.longestLifeSeconds (0);
        engine.setWell (well);
        if (engine.longestLifeSeconds (0) != before)  // (2026-11-09: the black hole's and the fall's longer lives: the sprays fitted again)
            fitSprays();
    }
    // The room's objects (stage 5e, Room.h), for grains from now on; their sends go to `outs`
    // (room::numSends pairs, render()'s length, added to; null: none) from the next render().
    void setRoom (const Room& r) noexcept
    {
        settle();
        engine.setRoom (r);
    }
    void setSendOutputs (float* const* outs) noexcept
    {
        for (int k = 0; k < 2 * room::numSends; ++k)
            sendOuts[k] = outs != nullptr ? outs[k] : nullptr;
    }
    // Live (stage 5d): each layer's prism width and amount, for grains from now on (the dispersion
    // and the chords stay the note's). Real-time safe.
    void setParticles (const LayerParticle* particles, int count) noexcept;
    // The prism copies prepared for, and in use by this note (per layer at most).
    int prismVoices() const noexcept { return prism; }
    int preparedPrismVoices() const noexcept { return preparedPrism; }
    int preparedCopies (int layer) const noexcept { return layer >= 0 && layer < 16 ? preparedPerLayer[static_cast<std::size_t> (layer)] : 0; }
    // A stream with nothing to render (a prism copy its layer's chord does not have).
    bool idle (int stream) const noexcept
    {
        return stream >= 0 && static_cast<std::size_t> (stream) < dormant.size() && dormant[static_cast<std::size_t> (stream)] != 0;
    }
    // Live: the pitched and unpitched shares' gains (the tonal / noise balance), from the frames
    // rendered next.
    void setBalance (float pitchedGain, float staticGain) noexcept;
    // Live: the unpitched share's move (noise follow / snap), from the frames rendered next.
    void setNoiseMove (float ratio, float snap) noexcept;
    // Pitch bend (S3-7), from the frames rendered next.
    void setBend (int extraSteps, float semitones) noexcept;
    // Display: the grains started from the next start() on are told to `sink` (null: none).
    void setParticleSink (ParticleSink* sink, int slot = 0) noexcept
    {
        particleSink = sink;
        particleSlot = slot;
    }

    // The layers (Classic: the bands of the layout now), and the streams in use (a layer's random
    // steps each a stream of their own, after the layers': stream v x layers + k).
    int numLayers() const noexcept { return classicMode ? active : active / variants; }
    int numStreams() const noexcept { return active; }
    // Classic, for display (S3-8): each stream's band, its place along the curves, where its
    // playhead reads now (source seconds) and its spray, up to `max` of them (evenly spread when
    // there are more); 0 when not Classic or not started.
    int displayBands (float* x, double* at, double* spray, int max) const noexcept;
    int numBands() const noexcept { return bands; }
    bool classic() const noexcept { return classicMode; }
    const TimeBandLayout* layout() const noexcept { return bandLayout; }
    // The first frame start() chose for a layer.
    int firstFrame (int layer) const noexcept { return firstFrames[static_cast<std::size_t> (layer)]; }
    LayerStream& stream (int layer) noexcept
    {
        settle();
        return streams[static_cast<std::size_t> (layer)];
    }
    const LayerStream& stream (int layer) const noexcept
    {
        settle();
        return streams[static_cast<std::size_t> (layer)];
    }
    GrainEngine& grains() noexcept { return engine; }
    // Tests: see LayerStream::setReportedRingForTests.
    void setReportedRingForTests (std::size_t samples) noexcept
    {
        settle();
        for (auto& s : streams)
            s.setReportedRingForTests (samples);
    }
    // The spray a layer's grains got: the one asked for, or less if the window the layer needs
    // would not fit the rings (very long grains, fast scans): start() narrows that layer's
    // spray rather than let its grains pile up at the ring's edge. windowFits: false if some
    // layer does not fit even without spray (its grains are then moved inside).
    double layerSpray (int layer) const noexcept { return engine.spray() * engine.program (layer * perStream).sprayScale; }
    bool sprayNarrowed() const noexcept { return narrowed; }
    bool windowFits() const noexcept { return fits; }
    // Ring samples a stream needs for notes with sprays up to maxSpraySec at the default grain
    // length and speed, at any grain shape (for prepare()).
    static int ringSamplesFor (int sampleRate, int fftSize, int hop, double maxSpraySec) noexcept;
    // Memory the voice allocated, in bytes.
    std::size_t bytes() const noexcept;
    // Tests: keep the spray asked for even if the window does not fit (grains then move).
    void setSprayFittingForTests (bool enabled) noexcept { fitSpray = enabled; }
    // Tests and listening comparisons: a new snap strength left to the frames rendered next, as
    // before 2026-11-13 (Instrument::setSnapRestartsForTests).
    void setSnapAgain (bool on) noexcept { snapAgain = on; }
    // Benchmarks: render streams only as far as needed (no frame ahead).
    void setRenderAhead (bool enabled) noexcept { renderAheadEnabled = enabled; }

private:
    int neededFirstFrame (int layer) const noexcept;
    std::int64_t neededEnd (int layer, int aheadSamples) const noexcept;
    void renderAhead (int piece) noexcept;
    // aheadWant: the frames each moving stream is short of being a frame ahead of the piece after.
    void wantAhead (int piece) noexcept;
    // fill() as render() does it: the same frames less those the stream is held back by, counted (work).
    void fillNeeded (int layer, int piece) noexcept;
    // framesToFill with the stream's target `heldBack` source samples earlier; framesDue: by its
    // debt (what render() renders; the frames ahead too). The caller settles.
    int framesShort (int layer, int blockSamples, std::int64_t heldBack) const noexcept;
    int framesDue (int layer, int blockSamples) const noexcept;
    // Catching up (see the top): at a render()'s start, what the setters since the last one (a
    // fresh voice's first: since its fill, noteFill) added to each stream's reach becomes its debt (piece: the first piece's length); after each piece
    // some of it is paid; at the end what the grains need is noted for the next comparison.
    // catchUpFrames: the frames a piece pays (0: no stream owes). The frames ahead get as many
    // more a piece: a payment uses up the frame a stream was ahead by, and the streams' frame
    // boundaries coincide (renderAhead), so without them every stream's next frame would come
    // due in the same block again while the range grows.
    void noteJumps (int piece) noexcept;
    int catchUpFrames (int piece) const noexcept;
    void payDebts (int piece) noexcept;
    void noteAsked() noexcept;
    // A snap strength set since (snapMoved), once no stream is still rendering again: the streams
    // whose grains would be long in reaching it go back to their earliest read, owing the frames.
    void renderSnapAgain() noexcept;
    bool snapMoved = false, snapAgain = true;
    bool chordMoved = false, chordRound = false;  // (a new chord since; the round in progress is a chord's: chordAgainRate)
    // A fresh voice's fill: what stream `layer` was asked for when its fill began (once a note).
    void noteFill (int layer) noexcept;
    // The next piece's frames (as long as this one), to the helpers or rendered here.
    void planAhead (int piece) noexcept;
    static void aheadJob (void* voice, int index) noexcept;
    void startStreams (const GrainSettings& grains, std::uint64_t seed, const GrainProgram* programs, const BandCurves* curves) noexcept;
    // Classic: band b's playhead from the curves (the main playhead without them).
    GrainProgram bandProgram (int band, const BandCurves* curves) const noexcept;
    void fitSprays() noexcept;
    // (2026-11-09) Each layer's jump room again (the rings less its needed span): after anything that
    // changes the span (the sprays fitted: lengths, sprays, speeds, lateness, lives).
    void refreshJumpRooms() noexcept;
    bool jumpOn = false;

    const SlotAsset* asset = nullptr;
    const TimeBandLayoutTable* layouts = nullptr;
    const TimeBandLayout* bandLayout = nullptr;  // null: the full band
    int bands = 1;      // of the layout in use
    int perStream = 1;  // grain sources per stream: the bands (Classic: 1)
    int active = 0;     // streams in use
    bool classicMode = false;
    int preparedSteps = 0;  // random steps prepared for
    int steps = 0;          // ... and in use (0: none)
    int randomVariants = 1; // 2 x steps + 1
    int preparedPrism = 0;  // prism copies prepared for (stage 5d): the most any layer has
    PrismCopies preparedPerLayer {};  // ... each layer's
    int prism = 0;          // ... and in use
    int variants = 1;       // streams per layer: randomVariants + prism
    std::vector<std::uint8_t> dormant;                       // per stream: idle (a copy its layer's chord lacks)
    std::array<LayerParticle, 16> particleOf {};             // each layer's (used())
    std::array<GrainPlace, 16> placesNow {};                 // the places last set
    std::array<GrainProgram, 16> programsNow {};             // ... and programs (setParticles)
    bool programsGiven = false;
    const BandCurves* curvesNow = nullptr;
    std::uint64_t noteSeed = 0;
    float* sendOuts[2 * room::numSends] {};  // (stage 5e) where the grains' sends go
    double noteElapsed = 0.0;  // seconds into the note the voice began (a restart's)
    // A stream's settings (its random steps, its copy's chord) and its start at the first frame its
    // grains need (start, and again at a note's start once its motions are known: Doppler).
    LayerStreamSettings ownSettings (int stream) const noexcept;
    void startAtNeeded (int stream) noexcept;
    // A stream's layer, its variant (v), its copy (-1: none), its band's place along frequency.
    int layerOf (int stream) const noexcept { return classicMode ? 0 : stream % std::max (1, asset->numLayers); }
    int copyOf (int stream) const noexcept;
    float placeAlong (int stream, int band) const noexcept;
    void setLags() noexcept;
    // The earliest / latest a layer's sources read (over its bands: their lags differ).
    double earliestRead (int layer) const noexcept;
    double latestRead (int layer, double aheadSeconds) const noexcept;
    // A stream's grain program (its layer's, shared out among the random steps' streams).
    GrainProgram streamProgram (int stream, const GrainProgram* programs, const BandCurves* curves) const noexcept;
    int coarsest = 1;  // the largest decimation among the bands (source samples per band sample)
    LayerStreamSettings streamSettings;
    std::vector<LayerStream> streams;
    std::vector<int> firstFrames;
    std::vector<GrainSource> sources;
    GrainEngine engine;
    ParticleSink* particleSink = nullptr;
    int particleSlot = 0;
    std::vector<float> bandHz;  // per band of the layout: low, high
    noisetune::Comb tuneComb;     // (2026-11-26) Tune noise: its teeth (prepare), for the notes now
    std::vector<float> tuneMask;  // ... at the strength now, one amplitude a bin
    void applyTune() noexcept;    // ... from streamSettings, given to the streams
    bool renderAheadEnabled = true;
    RealtimeWorkers* helpers = nullptr;
    bool aheadOnHelpers = true;
    mutable std::int64_t waited = 0;  // settle()'s longest wait lately (only the audio thread waits)
    mutable Work work;                // (benchmarks; the audio thread's: render() and what it calls)
    // (benchmarks) settle()'s waits, summed: atomic, as a helper filling a new voice settles too
    // (it finds nothing pending then, and adds nothing: a new voice has no frames ahead yet).
    mutable std::atomic<std::int64_t> waitedAll { 0 };
    std::vector<int> aheadStream, aheadCount;     // the frames handed out: a stream, how many
    std::vector<int> aheadWant;                   // (the audio thread's alone: wantAhead)
    // Catching up, per stream: what its grains needed at the end of the last render() (neededEnd
    // at 0 samples ahead; unknown: none yet) and how much more a piece of maxPiece ahead; the
    // source samples it is held back by.
    std::vector<std::int64_t> asked, askedAhead, debt;
    int plannedPiece = 0;                         // the piece length they were worked out for (0: none)
    bool firstPiece = true;                       // nothing rendered since start(): no frames ahead in that piece (render)
    bool narrowed = false, fits = true, fitSpray = true;
    double neededSpan (int layer) const noexcept;
    alignas (64) mutable std::atomic<int> pendingAhead { 0 };  // jobs not yet done (helpers count it down; a line of its own)
};
#ifdef _MSC_VER
  #pragma warning (pop)
#endif

} // namespace gss
