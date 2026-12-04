#pragma once
// Instrument's private parts, shared by its source files (Instrument.cpp: preparing, notes, rendering,
// live changes, tiles; InstrumentTimeline.cpp; InstrumentNoteSetup.cpp; InstrumentDisplay.cpp): the
// engine constants, the parts and voices of a note. Include only from those files.

#include "core/engine/Instrument.h"
#include "core/dsp/AttackTune.h"
#include "core/engine/NoiseTune.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <thread>

#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
  #include <immintrin.h>
#endif


namespace gss
{
namespace instrumentdetail
{
inline constexpr double halfPi = 1.57079632679489661923;
inline constexpr double fadeOutSec = 0.015;  // an older tail when a third note comes
inline constexpr double lateFadeSec = 0.010; // the time-domain part starting late
inline constexpr double restartFadeSec = 0.030;  // a note started again on a new voice (live changes)
inline constexpr double restartEverySec = 0.040; // ... at most this often
inline constexpr double overlapLeastSec = 0.05;   // two clips of a track overlapping less: one after the other (a restart's crossfade)
inline constexpr double loopLeastSec = 0.05;      // a timeline shorter than this is not looped (InstrumentSettings::loop)
inline constexpr int liveEverySamples = 256;     // the controls followed at most this often (K6: small blocks)
inline constexpr int chunk = 512;            // rendering steps (the grain engine's spawn step)
inline constexpr int levelStep = 256;        // level gains: new targets every this many samples of a note
inline constexpr double maxLevelGain = 4.0;  // +12 dB at most (very sparse grains, nearly silent frames)
inline constexpr std::uint64_t seedOfB = 0xb5b5b5b5b5b5b5b5ull;  // B's engines draw apart from A's

using Ticks = std::int64_t;  // steady-clock ticks

inline Ticks ticksNow() noexcept
{
    return static_cast<Ticks> (std::chrono::steady_clock::now().time_since_epoch().count());
}

inline Ticks ticksOf (double seconds) noexcept
{
    return static_cast<Ticks> (std::chrono::duration_cast<std::chrono::steady_clock::duration> (std::chrono::duration<double> (seconds)).count());
}

inline double msOf (Ticks ticks) noexcept
{
    return static_cast<double> (ticks) * 1000.0 * std::chrono::steady_clock::period::num / std::chrono::steady_clock::period::den;
}

// Adds the time it lives to a sum in ms (benchmarks: Instrument::Stats; two clock reads).
struct Timed
{
    explicit Timed (double& sum) noexcept : ms (sum), began (ticksNow()) {}
    ~Timed() { ms += msOf (ticksNow() - began); }
    Timed (const Timed&) = delete;
    Timed& operator= (const Timed&) = delete;
    double& ms;
    const Ticks began;
};

// A note-on fill job run on the audio thread (helping): until when it may go on (0: a helper,
// to the end).
inline thread_local Ticks fillUntil = 0;
inline const Ticks unknownFrameTicks = ticksOf (150e-6);  // a stream frame before any was timed

inline void relax() noexcept
{
#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
    _mm_pause();
#else
    std::this_thread::yield();
#endif
}

// The attacks' place along the curves (Classic): the centroid of their power spectrum in log
// frequency (the full band's without one).
inline float transientCurveX (const SlotAsset& a) noexcept
{
    const auto n = static_cast<int> (a.transientSpectrum.size());
    if (n == 0)
        return fullBandX;
    return bandCurveX (a.transientSpectrum.data(), 0, n, static_cast<double> (a.sampleRate) / SlotAsset::transientSpectrumSize,
                       std::sqrt (static_cast<double> (curveLowHz) * curveHighHz));
}

// Modern past the controlled layers: layer k's playhead from the curves along the layers.
inline LayerPlayhead curveLayer (const PlayheadCurves& c, int k, int numLayers) noexcept
{
    const float x = numLayers > 1 ? static_cast<float> (k) / static_cast<float> (numLayers - 1) : 0.0f;
    const double range = std::isfinite (c.offsetRangeSec) ? std::clamp (c.offsetRangeSec, 0.0, 10.0) : 2.0;
    LayerPlayhead l;
    l.offsetSec = static_cast<double> (c.offset.at (x)) * range;
    l.frozen = c.freeze.at (x) > 0.0f;
    l.speedScale = std::exp2 (2.0 * static_cast<double> (c.speed.at (x)));
    l.sprayScale = std::exp2 (2.0 * static_cast<double> (c.spray.at (x)));
    l.gain = static_cast<float> (std::pow (10.0, 12.0 * static_cast<double> (c.volume.at (x)) / 20.0));
    l.mixB = c.mixB.at (x);
    return l;
}
} // namespace instrumentdetail
using namespace instrumentdetail;


// The tiles a frame rendered ahead started, held back for the display until the frame is taken
// (a helper renders it; the audio thread passes them on). A frame starts at most one tile per
// layer and band (TileEngine::spawnTiles: a band's next tile at least a frame after the last), so
// `capacity` = layers x the most bands holds them all; any more would be left out (counted).
class HeldParticles final : public ParticleSink
{
public:
    explicit HeldParticles (std::size_t capacity) : held (capacity) {}
    void add (const Particle& p) noexcept override
    {
        if (count < held.size())
            held[count++] = p;
        else
            ++dropped;
    }
    // Passes them on (null: drops them); returns how many could not be held since the last time.
    std::size_t passOn (ParticleSink* sink) noexcept
    {
        if (sink != nullptr)
            for (std::size_t i = 0; i < count; ++i)
                sink->add (held[i]);
        count = 0;
        const std::size_t lost = dropped;
        dropped = 0;
        return lost;
    }

private:
    std::vector<Particle> held;
    std::size_t count = 0, dropped = 0;
};

#ifdef _MSC_VER
  #pragma warning (push)
  #pragma warning (disable : 4324)  // padded for the aligned tilePending, on purpose
#endif
// One sample's engines for a note (A's; B's when it is mixed in, S3-4).
struct Instrument::Part
{
    const SlotAsset* asset = nullptr;
    const LayerShareTable* shares = nullptr;
    TimeVoice time;
    int timeBendSteps = 0;          // the bend its time-domain streams have (one that came while
    float timeBendSemitones = 0.0f; // helpers filled them is applied once they are done)
    TileEngine tiles;
    TransientStream transients;
    TransientGroups transientGroups;  // instead, when the layers' playheads are apart
    dsp::AttackTune attackTune;       // (2026-11-26) Tune noise: its attacks rung on the notes
    std::vector<float> tileOut[2];
    std::vector<float> tileSendOut[room::numSends][2], tileSendNext[room::numSends][2];  // (stage 5e) the tiles' sends, as tileOut / tileNext
    int tileRead = 0;     // samples of tileOut already used (hop: render the next frame)
    bool on = false;      // started for this note
    bool useTime = true, useTiles = false;
    bool timeStarted = false;
    double timeFade = 1.0;  // ramps up after a late start
    GrainPower timePower;   // the time-domain grains' expected power (GrainLevel.h)
    std::vector<float> excess, excessBins;          // its sub-bands' overlap per spectrum bin
    const TimeBandLayout* excessLayout = nullptr;   // ... for this layout
    float levelTime = 1.0f, levelTiles = 1.0f;  // level gains (K9) now, ramping by
    float stepTime = 0.0f, stepTiles = 0.0f;    // these per sample to the next targets
    GrainSettings grains;   // its own (B: positions and speed in its seconds)
    double mainOffset = 0.0;  // global sync: where the timeline put the main playhead
    std::array<GrainProgram, InstrumentSettings::maxLayers> programs {};  // the layers' playheads
    bool layered = false;   // some layer's playhead differs from the main one
    // Layered: the first layer with the same playhead as each (they read alike), and each
    // layer's grains' expected power.
    std::array<std::int8_t, InstrumentSettings::maxLayers> groupOf {};
    std::array<GrainPower, InstrumentSettings::maxLayers> layerPower {};
    bool grouped = false;   // its attacks run as groups (else one stream), from its start
    int track = 0, piece = 0;  // its track and the sample of it its engines read (2026-11-07)
    double ratio = 1.0;     // its seconds per timeline second (its clip's rate)
    double origin = 0.0;    // its second at timeline 0 (its clip's origin)
    float gain = 1.0f;      // its output gain (level matching)
    BandCurves curves;      // Classic: its bands' playheads (null curves: not Classic)
    float transientX = fullBandX;  // its attacks' place along the curves
    // The tiles' next frame, rendered ahead (askTileFrame), and the tiles it started; asked for
    // and not yet taken: changes for the tiles wait (applied when it is taken). Sliced: asked,
    // rendered on the audio thread a slice a block (planTileFrames) and not whole yet. The make-up
    // gain's history as it was when the frame was asked for (dropTileFrame puts it back).
    std::vector<float> tileNext[2];
    std::unique_ptr<HeldParticles> tileParticles;
    bool tileAsked = false, tileSliced = false;
    double tileRatioBefore = 0.0;
    bool tileLiveWaiting = false, tileBendWaiting = false;
    TileSettings tileLive;
    float tileSnap = 1.0f;
    int tileShown = 0;      // the tiles' frames taken (display: where their playheads read)
    alignas (64) std::atomic<int> tilePending { 0 };  // its own cache line: a helper writes it
};

struct Instrument::Voice
{
    enum class Stage
    {
        idle,
        waiting,   // set up, its note not due yet
        sounding,
        release,
        fade       // cut short by a newer note
    };

    Part part[2];  // A, B
    Stage stage = Stage::idle;
    int key = 0;
    int steps = 0;
    std::int64_t startAt = 0;
    std::int64_t age = 0;       // samples since startAt
    double env = 0.0;           // envelope level
    double fallStep = 0.0;      // per sample, in release / fade
    float velocity = 1.0f;      // the key's, as played (0..1)
    float level = 1.0f;         // its level by it (velocityDepth)
    float gainTime = 1.0f, gainTiles = 0.0f;
    std::uint64_t serial = 0;   // order of the notes
    InstrumentSettings settings;
    // Live changes: the note's seed (its random draws), the layers' offsets as the controls gave
    // them at its start (before any speed change moved them), the Position it started from.
    std::uint64_t seed = 0;
    std::uint64_t grainSeed = 0;  // its engines' (a restart's voice gets fresh grains, not the same again)
    std::array<double, InstrumentSettings::maxLayers> baseOffsets {};
    double knobStart = 0.0;
    std::array<std::int8_t, 3> prismChord {};
    std::uint16_t tunePcs = 0;    // (2026-11-26) Tune noise: the notes its noise and attacks ring on (tunePcsOf), how strongly
    float noiseTune = 0.0f;
    std::uint16_t snapChord = 0;  // (2026-11-25) the chord its partials are pulled to (snapChordOf)  // (2026-11-23) the prism Chord copies it was made with (prismCopies)
    std::int64_t envClock = 0;  // samples into the note's envelope (a restarted voice goes on with it)
    double motionClock = 0.0;   // seconds into the note's cloud movements when it began (a restart goes on)
    // Breathing's bar as the note began (the layers', the whole sound's): a tempo change waits for
    // the next note (it would jump the breathing, the phase being the time over the bar).
    std::array<float, InstrumentSettings::maxLayers> motionBars {};
    float wholeBar = 0.0f;
    // The movements' clocks as the note began, auto settled by its motion then (a change, of
    // either, waits for the next note: it would jump the cloud), and the song's time at its start
    // in seconds and bars (free ones go on from there; breathing from the bar).
    std::array<MotionClock, InstrumentSettings::maxLayers> motionClocks {};
    MotionClock wholeClock = MotionClock::automatic;
    double songAt = 0.0, songBar = 0.0;
    double xfade = 1.0, xfadeStep = 0.0;  // restarts: crossfading in or out (equal power)
    // The tracks (2026-11-07): the sample each part plays (its piece of its track); over two clips'
    // overlap, crossfading in (+1) or out (-1) by where its playhead is between fadeFrom and fadeTo
    // (timeline seconds); between clips silent (gate, eased to gateTarget).
    std::array<int, 2> piece {};
    int fadeDir = 0;
    double fadeFrom = 0.0, fadeTo = 0.0;
    double gate = 1.0, gateTarget = 1.0;
    bool stale = false;         // its attacks' streams no longer fit the controls: start again
    bool envFollows = false;    // crossfading out after a restart: its envelope runs on meanwhile
    int fillLayers[2] {};       // fill jobs per part (A's first)
    bool frozen = false;        // freeze on release: its playheads stand still
    // Classic: the offset curve the voice started with (a change takes a new voice; compared
    // with this, not with the settings live changes keep up to date, so a restart refused for
    // now is asked for again).
    Curve startOffset;
    double startOffsetRange = 2.0;
    // Its filter (a state-variable filter, Cytomic's trapezoidal form): coefficients and state.
    InstrumentSettings::Filter filter = InstrumentSettings::Filter::off;
    float fa1 = 0.0f, fa2 = 0.0f, fa3 = 0.0f, fk = 2.0f;
    float ic1[2] {}, ic2[2] {};
    float sic1[room::numSends][2] {}, sic2[room::numSends][2] {};  // (stage 5e) the filter's state for each send
    // Its fills timed (Stats): handed out at (steady-clock ticks; 0: not on the helpers), the
    // ticks spent on them, the last one's end; and a stream frame's ticks lately (whoever helps
    // with them sees whether one more fits).
    std::int64_t fillAsked = 0;
    std::atomic<std::int64_t> fillWork { 0 }, fillDone { 0 }, frameTicks { 0 };
    RealtimeWorkers* helpers = nullptr;  // (a fill job's: the frames ahead in between, its rest queued again)
    alignas (64) std::atomic<int> pendingFills { 0 };  // its own cache line: helpers write it
};
#ifdef _MSC_VER
  #pragma warning (pop)
#endif
} // namespace gss
