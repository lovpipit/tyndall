#pragma once

#include "core/asset/KeyDetect.h"
#include "plugin/AnalysisCache.h"
#include "plugin/HelperWorkgroup.h"
#include "plugin/MacroLinks.h"
#include "plugin/Modulation.h"
#include "plugin/TestRecorder.h"
#include "core/asset/SlotAsset.h"
#include "core/dsp/BrickwallLimiter.h"
#include "core/engine/Instrument.h"
#include "core/engine/RealtimeWorkers.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

// Everything built for the loaded samples (A, and B if any: S3-4) at one sample rate and key:
// the analysed assets (shared with the next one built while unchanged), the band layouts and the
// instrument prepared for them. Built on the analysis thread, then handed to the audio thread,
// which alone plays it; handed back to the analysis thread to be freed. An empty one (no sample
// A, or one that failed to load) plays nothing.
struct GssSlot
{
    std::shared_ptr<const gss::SlotAsset> asset;   // A's (its first sample)
    std::shared_ptr<const gss::SlotAsset> assetB;  // B's (its first; null: none, or it failed)
    // Every sample on the tracks (2026-11-07), by clip slot (gss::clipSlot: track + 2 x piece).
    std::array<std::shared_ptr<const gss::SlotAsset>, gss::numClipSlots> pieces;
    gss::TimeBandLayoutTable layouts;
    gss::Instrument instrument;                    // (after what it points to: it goes first)
    gss::Key key;
    int rootMidi = 60;           // the key that plays the sample as it is (its tonic from middle C up)
    double sampleRate = 0.0;
    double lengthSeconds = 0.0;  // A's
    std::array<int, gss::numClipSlots> generation {};  // of each slot's sample request it was built for
    std::array<int, gss::numClipSlots> alignCode {};   // their sample key and alignment settings (-1: no sample)
    int split = -1;                    // A's layer count and split (GssAudioProcessor::currentSplitCode; -1: no sample)
    bool classic = false;              // the instrument prepared for Classic
    int randomSteps = 0;               // ... and for grains this many scale steps up or down (as asked)
    int randomStepsPrepared = 0;       // ... as it could be prepared (fewer past the memory limit)
    gss::PrismCopies prismCopies {};          // ... and for each layer's prism copies (stage 5d, as asked)
    gss::PrismCopies prismCopiesPrepared {};  // ... as they could be prepared
    float alignGain = 1.0f;            // load-time level alignment (PRODUCT_SPEC §18.6): A's sounding RMS to levelTargetDb
    bool empty = false;
};

// One writer, one reader (one at a time: a reader handing over to another thread must happen
// before it, as the editor's message thread to the GL thread through the scene's lock), neither
// ever waiting: the reader gets the latest value written whole
// (three copies; the writer fills one, swaps it with the middle one, the reader swaps that with
// its own when it is new). T must be copyable without allocating.
template <typename T>
class TripleBuffer
{
public:
    void write (const T& value) noexcept
    {
        buffers[static_cast<std::size_t> (back)] = value;
        back = middle.exchange (back | fresh, std::memory_order_acq_rel) & index;
    }
    const T& read() noexcept
    {
        if ((middle.load (std::memory_order_acquire) & fresh) != 0)
            front = middle.exchange (front, std::memory_order_acq_rel) & index;
        return buffers[static_cast<std::size_t> (front)];
    }

private:
    static constexpr int fresh = 4, index = 3;
    std::array<T, 3> buffers {};
    int back = 0, front = 1;
    std::atomic<int> middle { 2 };
};

// The particles the instrument starts, on their way from the audio thread (one writer) to the
// editor (one reader): a fixed ring, nothing allocated or locked; when the editor does not read,
// it fills and the newest are dropped. Each is stamped with the time of its block (seconds on
// juce::Time's high-resolution millisecond counter), so a reader can drop stale ones.
#ifdef _MSC_VER
  #pragma warning (push)
  #pragma warning (disable : 4324)  // padded for the counters' own cache lines, on purpose
#endif
class ParticleRing final : public gss::ParticleSink
{
public:
    // (so many held, a power of two; on the heap: processors may live on a stack)
    explicit ParticleRing (std::uint32_t size = 8192) : capacity (size), items (size) { jassert (size > 0 && (size & (size - 1)) == 0); }
    void setNow (double seconds) noexcept { now = seconds; }  // the writer, per block
    void add (const gss::Particle& p) noexcept override
    {
        const auto w = written.load (std::memory_order_relaxed);
        if (w - taken.load (std::memory_order_acquire) >= capacity)
            return;
        gss::Particle& slot = items[w & (capacity - 1)];
        slot = p;
        slot.stamp = now;
        written.store (w + 1, std::memory_order_release);
    }
    // The reader: up to `max` of the oldest waiting.
    int take (gss::Particle* out, int max) noexcept
    {
        const auto r = taken.load (std::memory_order_relaxed);
        const auto n = std::min<std::uint32_t> (written.load (std::memory_order_acquire) - r, static_cast<std::uint32_t> (std::max (0, max)));
        for (std::uint32_t i = 0; i < n; ++i)
            out[i] = items[(r + i) & (capacity - 1)];
        taken.store (r + n, std::memory_order_release);
        return static_cast<int> (n);
    }

private:
    const std::uint32_t capacity;
    std::vector<gss::Particle> items;
    alignas (64) std::atomic<std::uint32_t> written { 0 };  // (the writer's and the reader's on lines of their own)
    alignas (64) std::atomic<std::uint32_t> taken { 0 };
    double now = 0.0;
};

// What the instrument tells, to two rings: each has one reader, and the windows' is the GL
// thread's while it draws them, so the tracks' strips (drawn on the message thread, 2026-11-21)
// have a ring of their own. A ring nobody reads fills and then takes no more.
class ParticleFan final : public gss::ParticleSink
{
public:
    ParticleFan (ParticleRing& first, ParticleRing& second) noexcept : a (first), b (second) {}
    void add (const gss::Particle& p) noexcept override
    {
        a.add (p);
        b.add (p);
    }

private:
    ParticleRing &a, &b;
};
#ifdef _MSC_VER
  #pragma warning (pop)
#endif

// Stage 2: the engine in the plug-in (architecture §6). A sample is decoded, converted to the
// host's rate (at most its first 3 minutes) and analysed on a background thread; the slot it
// becomes reaches the audio thread through an atomic hand-over at the start of a block, the one
// it replaces fades out over 15 ms and goes back the same way to be freed off the audio thread.
// A change of key or sample rate analyses again (from the decoded audio kept in memory); the
// old slot plays until the new one is ready. Offline (rendering, bouncing) the audio thread
// waits for the slot it needs instead, so renders never start silent or depend on timing.
// MIDI plays the mono instrument: a key's distance from the root key in scale steps (PRODUCT_SPEC
// §7), velocity scaled by its depth. The output goes through the output gain and a limiter.
class GssAudioProcessor final : public juce::AudioProcessor, private juce::Timer, private juce::AudioProcessorListener
{
    using ChangeDetails = juce::AudioProcessorListener::ChangeDetails;  // (the processor's and the listener's: the same)

public:
    GssAudioProcessor();
    ~GssAudioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    // The host's audio workgroup (macOS: an AU's host, the application; on any thread, the audio
    // thread included): the helper threads join it, HelperWorkgroup.h.
    void audioWorkgroupContextChanged (const juce::AudioWorkgroup& workgroup) override;
    int helpersInWorkgroup() const noexcept { return helperGroup.joined(); }
    int helperThreadsForTests() const noexcept { return workers.numThreads(); }
    int helperMembersForTests() const noexcept { return helperGroup.members(); }
    int helpersUpToDateForTests() const noexcept { return helperGroup.upToDate(); }
    int helpersRealtimeForTests() const noexcept { return helperGroup.realtime(); }
    int helperMovesForTests() const noexcept { return helperGroup.moves(); }
    void wakeHelpersForTests() noexcept { workers.wakeAll(); }
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    // A host's bypass (the VST3 wrapper's own switch, there being no bypass parameter of ours):
    // silence, and every note gone at its start (ARCHITECTURE §11.8).
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getState() noexcept { return state; }

    // The macros' links (2026-11-14, MacroLinks.h; the interface's thread). Macro `macro` (0..7) holds
    // the parameter from one place in its range to another (0..1), macro at 0 % to macro at 100 %.
    bool macroCanHold (const juce::String& id) const;
    bool linkMacro (int macro, const juce::String& id, float from, float to);
    void unlinkMacro (const juce::String& id);
    void swapMacroLink (const juce::String& id);
    void suspendMacroLink (const juce::String& id);   // (its own value heard until it is linked again)
    int macroHolding (const juce::String& id) const;   // (-1: none)
    std::vector<gss::MacroLinks::Link> macroLinksOf (int macro) const;
    juce::String macroName (int macro) const;
    void setMacroName (int macro, const juce::String& name);
    int macroLinksVersion() const noexcept { return macroLinks.version(); }
    // A macro's home (2026-11-18): where the last preset left it, 0..1 of its range (a whole preset
    // loaded or saved, a macro preset, the starter set; nothing yet: its default, 0). Kept with the
    // project. Its knobs go there when they are double-clicked.
    float macroHome (int macro) const noexcept { return macroHomes[static_cast<std::size_t> (std::clamp (macro, 0, gssmod::numMacros - 1))].load(); }
    int macroHomesVersion() const noexcept { return macroHomesChanges.load(); }   // (bumped when they change)
    // Where a macro stands now, 0..1: where it is turned to and what the matrix adds (2026-11-18: the
    // macros are targets). What it holds and what it is routed to follow this.
    float macroNow (int macro) const noexcept { return macroLinks.macroValue (std::clamp (macro, 0, gssmod::numMacros - 1)); }

    // The routes (2026-11-18, docs/art/mod_assign.html): the matrix's sixteen slots as the interface
    // makes them, by source and target (gssmod::Source, gssmod::Target). The interface's thread.
    struct Route
    {
        int slot = 0, source = 0, target = 0;
        float depth = 0.0f;  // (-1 .. 1)
        bool on = true;
        float offset = 0.0f;  // (2026-11-28: -1 .. 1; the ends: gssmod::routeEnds)
        bool adds() const noexcept { return depth != 0.0f || offset != 0.0f; }
    };
    static bool canRoute (int source, int target) noexcept;  // (a macro does not move a macro)
    std::vector<Route> routes() const;                       // those in use, by slot
    int routeFor (int source, int target) const;             // its slot (-1: none)
    // That source on that target by `depth`: the route they have already, or the first free slot.
    // -1: not one that can be, or the sixteen are in use.
    int addRoute (int source, int target, float depth);
    void setRouteDepth (int slot, float depth);
    // (2026-11-28) Its two ends, as dragged: the offset and depth (gssmod::routeFromEnds).
    void setRouteRange (int slot, float offset, float depth);
    // What a route adds now, in its target's 0..1 range (its own value for Random each).
    float routeNowAdds (int slot) const noexcept
    {
        return slot >= 0 && slot < gssmod::numSlots ? routeNow[static_cast<std::size_t> (slot)].load (std::memory_order_relaxed) : 0.0f;
    }
    void removeRoute (int slot);                             // (its slot free, and on, for the next)
    // A route off adds nothing and stays as it is (kept with the project and in presets).
    bool routeOn (int slot) const noexcept { return slot < 0 || slot >= gssmod::numSlots || ((routesOff.load (std::memory_order_relaxed) >> slot) & 1) == 0; }
    void setRouteOn (int slot, bool on);
    // For the editor and tests: what the matrix adds to a target this block (in its 0..1 range).
    float targetOffset (int target) const noexcept
    {
        return target >= 0 && target < gssmod::numTargets ? modOffset[static_cast<std::size_t> (target)] : 0.0f;
    }
    // A parameter's value as the engine reads it now (its own, or where its macro holds it).
    float valueHeard (const juce::String& id);
    // (the same, kept by what reads it often: the views' own threads)
    gss::ParamRead heard (const juce::String& id) { return read (id); }

    // The two samples (S3-4): A plays; B, if loaded, mixes in grain by grain (mixB), its playheads
    // at the same percentage of it as A's. The tracks (2026-11-07, step 2): each of A and B up to
    // gss::maxPieces samples, slot = track + 2 x piece (A's first 0, B's first 1, as before); every
    // slot its own request, analysis, clip and saved sample. At most maxTotalSeconds of samples in
    // all (the memory).
    static constexpr int slotA = 0, slotB = 1, numSlots = gss::numClipSlots;
    static constexpr int trackOf (int slot) noexcept { return slot % 2; }
    static constexpr int pieceOf (int slot) noexcept { return slot / 2; }
    static constexpr double maxTotalSeconds = 360.0;
    // (2026-11-30) Tune noise holds Noise snap too, all of it from a quarter of its travel on: the
    // snap = min (1, this x Tune noise); an old project's Noise snap s comes back as s / this.
    static constexpr float tuneSnapReach = 4.0f;
    // Loads a sample into a slot in the background (any non-audio thread); a missing file is
    // reported and plays nothing, but stays the requested one (saved with the project for
    // relocating). B waits for A (without A nothing plays).
    // newClip: from the start of the timeline at its own length (false: where its clip already is,
    // a project being restored).
    // startSec: where a new clip starts on the timeline.
    void loadSample (const juce::File& file, int slot = slotA, bool newClip = true, double startSec = 0.0);
    // Tests: the same from audio already in memory.
    void loadSampleForTests (const juce::AudioBuffer<float>& audio, double sampleRate, const juce::String& name, int slot = slotA,
                             double startSec = 0.0);
    // A free slot on a track for another sample (-1: it has gss::maxPieces).
    int freeSlot (int track) const;
    // The tracks (2026-11-07, docs/art/tracks.html): where a slot's sample sits on the shared
    // timeline (gss::Clip; a newly loaded sample from the start at its own length; B of a project
    // or preset from before the tracks over A, by percentage). Message thread; the audio thread
    // takes it at its next block (a sounding note starts again, crossfaded). Saved with the project.
    gss::Clip getClip (int slot) const;
    void setClip (int slot, const gss::Clip& clip);
    // The slot without a sample.
    void clearSample (int slot);
    // Tests: stops the analysis thread at a point until released, so host events can land at a
    // chosen moment: at the top of its loop (between builds; the build under way finishes first)
    // or just before it hands a built slot over. The wait returns once it is stopped there
    // (false after 60 s).
    enum class AnalysisStop { idle, publish };
    void holdAnalysisForTests (AnalysisStop where, bool hold);
    bool waitForAnalysisStopForTests (AnalysisStop where);
    // Measurements (bench/BenchAutomation.cpp), on the thread that calls processBlock: the playing
    // instrument's counters (zeros with none; a newly built instrument starts from zero again),
    // and whether it is the one the settings ask for now (false: another is on its way).
    gss::Instrument::Stats engineStatsForTests() const noexcept
    {
        return active != nullptr && ! active->empty ? active->instrument.stats() : gss::Instrument::Stats {};
    }
    bool upToDateForTests() const noexcept { return upToDate(); }

    // Test logs (TestRecorder.h, ARCHITECTURE 13.16): what the plug-in does block by block, the
    // parameters that move and the notes, written to a folder of the run's own under
    // testLogBaseFolder() (the user's home folder, "Tyndall/Test logs") while one
    // runs, a summary at its end. Message thread. startTestLog: false when one runs already or
    // its files cannot be made; `notes`: the user's words about the run.
    bool startTestLog (const juce::String& notes = {});
    void stopTestLog (const juce::String& notes = {});
    bool testLogOn() const noexcept { return testLog.on(); }
    juce::File testLogFolder() const { return testLog.folder(); }
    // No control in the editor yet: a file in the base folder whose name begins with "record"
    // starts a run (its text: the notes) once blocks are being processed (not for a host only
    // looking the plug-in over) and its going ends it; looked for twice a second (the timer). A
    // run stops by itself after testLogLongestSeconds of audio (ten minutes more by the clock,
    // or testLogMostBytes written), and at another sample rate (the next blocks start a new one).
    void pollTestLog();
    static juce::File testLogBaseFolder();
    static void setTestLogFolderForTests (const juce::File& folder);
    static constexpr double testLogLongestSeconds = 1200.0;
    static constexpr std::int64_t testLogMostBytes = std::int64_t { 300 } * 1024 * 1024;
    static void setTestLogLongestSecondsForTests (double seconds);  // (0: as built)
    juce::File getSampleFile (int slot = slotA) const;
    bool hasSample (int slot) const;  // one is requested (loading, playing or failed)

    // What the analysis is doing, for the editor.
    struct Status
    {
        juce::String text;            // A's sample: loading, ready (what it is), or why it failed
        juce::String textB;           // B's ("": none)
        // What the user should know about each track's samples once they are built ("": nothing):
        // one that could not be loaded and why, one longer than the limit cut to it, a setting
        // held back for memory. The windows show it (2026-11-10).
        juce::String problem, problemB;
        bool busy = false;            // either is loading or analysing
        bool busyA = false, busyB = false;
        bool ready = false;           // A's sample is playing (or about to)
        int builds = 0;               // instruments handed over so far (failed loads included)
    };
    Status getStatus() const;

    // For the editor (message thread): the loaded sample at a glance, made once per analysis:
    // its waveform and each timbre layer's level over time. Null with no sample.
    struct Overview
    {
        static constexpr int columns = 800;
        double seconds = 0.0;
        double sampleRate = 48000.0;          // the analysis's (Classic's bands: how many below its Nyquist frequency)
        int layers = 0;
        std::vector<float> waveMin, waveMax;  // [column], both channels
        std::vector<float> layerLevel;        // [layer][column], 0..1 (-50..0 dB of the loudest)
        // Each layer's spectrum over time: [layer][row][column], 0..1 (-60..0 dB of the loudest
        // cell of any layer); rows from spectrumLowHz up to spectrumHighHz, evenly in log
        // frequency, row 0 the lowest.
        static constexpr int spectrumRows = 36;
        static constexpr float spectrumLowHz = 40.0f, spectrumHighHz = 16000.0f;
        std::vector<float> layerSpectrum;
        // The whole sample's spectrum over time (all layers together; S3-8: the beads, the note
        // names): [row][column], 0..1 (-60..0 dB of the loudest cell); row r is MIDI note
        // noteLow + r, a semitone each (41 Hz .. 15.8 kHz).
        static constexpr int noteLow = 28, noteRows = 104;
        std::vector<float> spectrum;
        // Each layer's place in pitch (MIDI, from its spectrum over the whole sample): below
        // layerLowNote lies 10 % of its power, below layerHighNote 90 %; layerCentreNote is its
        // log-frequency centroid. Dark to bright, as the layers are.
        std::vector<float> layerLowNote, layerHighNote, layerCentreNote;
        // The key its pitches are snapped into, in the sample's own pitch (as `spectrum`): its own
        // key when it is moved into the target key (alignment), else the target key.
        gss::Key keyShown;
        juce::String name;
        juce::String keyInfo;                 // the sample's key and how it is aligned
        std::vector<float> hits;              // (2026-11-23) where its hits begin (seconds; Position on hits)
    };
    std::shared_ptr<const Overview> getOverview (int slot = slotA) const;
    // For the editor (one reader): where the latest note's playheads read now (source seconds),
    // all from the same block.
    struct Playheads
    {
        static constexpr int maxLayers = 16, maxBands = 48;
        int layers = 0;  // 0: no note sounds
        double main = 0.0;
        double at[maxLayers] {}, spray[maxLayers] {};
        float gain[maxLayers] {};
        // S3-8: which layers' playheads stand still; the note's level (its envelope, 0..1); when
        // this was taken (juce::Time's high-resolution counter, seconds). Classic: its playhead
        // along frequency at `bands` places (x along the curves, 0 low .. 1 high, Curves.h);
        // else bands = 0.
        bool frozen[maxLayers] {};
        float level = 0.0f;
        // (2026-11-30, ENVELOPE's line) how far into its envelope the note is (s), and let go
        double envelopeSec = 0.0;
        bool released = false;
        double stamp = 0.0;
        int bands = 0;
        float bandX[maxBands] {};
        double bandAt[maxBands] {}, bandSpray[maxBands] {};
    };
    Playheads getPlayheads() const noexcept;
    // For the editor (one reader; the SPACE page, 2026-11-08): the sounding notes' clouds as
    // their engines move them, oldest first, all from the same block (stamped as Playheads).
    struct NoteMotions
    {
        int count = 0;
        std::array<gss::NoteMotion, gss::Instrument::maxVoices> note {};
        double stamp = 0.0;
    };
    NoteMotions getNoteMotions() const noexcept;
    // For the editor (the SPACE room's strings): the key the controls set now.
    gss::Key targetKey() const noexcept { return currentKey(); }
    // Any thread: a cloud's motion as the controls set it now (layer 0..7; -1 the whole sound's),
    // breathing at the last block's tempo: the room draws its path.
    gss::GrainMotion getShownMotion (int layer) const noexcept;
    // For the editor (one reader): the particles the notes started since the last call, up to max.
    int takeParticles (gss::Particle* out, int max) noexcept { return particles.take (out, max); }
    // For the tracks' strips (2026-11-21; one reader, the message thread, whoever reads the ones
    // above): the same particles and the same playheads, a copy of their own.
    int takeStripParticles (gss::Particle* out, int max) noexcept { return stripParticles.take (out, max); }
    Playheads getStripPlayheads() const noexcept;
    // The editor's last size as a scale of its design size (0: never set), saved with the project.
    float getEditorScale() const noexcept { return editorScale.load(); }
    // The instrument's level (RMS, linear, before the output gain and limiter), held and falling
    // about 0.3 s: the view's light follows what is heard (stage 4).
    float getSoundLevel() const noexcept { return soundLevel.load (std::memory_order_relaxed); }
    // Snap as it acts now, 0 .. 1: the knob with its modulation as of the last block played (the
    // knob alone while nothing plays). The view's colour and pitches follow it (stage 4).
    float getShownSnap() const noexcept;
    void setEditorScale (float scale) noexcept { editorScale.store (std::isfinite (scale) ? std::clamp (scale, 0.0f, 4.0f) : 0.0f); }
    // The editor's folds (stage 4: which sections are open, whether B's window is folded), a bit
    // each, saved with the project (not with presets); -1: never set (the editor's defaults).
    int getEditorFolds() const noexcept { return editorFolds.load(); }
    // (2026-11-26, HARMONY) The chord the chord input holds now (pitch classes, bits from C) and the
    // note played now (its pitch class; -1: none held), as the last block left them.
    std::uint16_t chordShown() const noexcept { return chordShownPcs.load (std::memory_order_relaxed); }
    int noteShown() const noexcept { return noteShownPc.load (std::memory_order_relaxed); }
    void setEditorFolds (int folds) noexcept { editorFolds.store (folds < 0 ? -1 : folds); }
    // The editor's mode as the project last had it (-1: never said; 0 Pro, 1 Simple). Saved with the
    // project, not with presets.
    int getEditorMode() const noexcept { return editorMode.load(); }
    void setEditorMode (int mode) noexcept { editorMode.store (mode < 0 ? -1 : mode > 0 ? 1 : 0); }
    // The starter macros (2026-11-14, UI_PLAN decision 6: knobs that do something before any preset
    // is chosen): each of the eight named and holding one control over its whole range, set where
    // that control is now (as it is heard), so nothing heard changes. By itself (`again` false) only
    // for a new instance, one no project or preset was ever loaded into (an older project's
    // automation of those controls is never taken from it), once, while no macro holds anything.
    // Asked for (`again`: the simple mode's Macros picker): the macros' names and links replaced by it.
    bool applyStarterMacros (bool again = false);
    // (2026-11-25, the user: "drag a macro and the layers go from the top down; two: one low to
    // high, one high to low") The built-in macros "Layers in and out": macro 1 the layers off from
    // the top down (High layers off), macro 2 from the bottom up (Low layers off), 3 .. 8 the
    // starter's Position, Shape, Density, Snap, Speed, Release; each where its control is heard.
    void applyLayerMacros() { applyMacroSet (true); }

    // The layers' playheads (offset, speed, spray of the first layerControls layers) at random
    // (offsets +-1 s, speeds and sprays x 2^(+-1)), or back to the main playhead (freeze off and
    // the layers' random amounts at 0 too); as the user's own changes (host notified, one
    // gesture each). Message thread.
    void randomizeLayers (std::uint32_t seed);
    void resetLayers();

    // The spectrum view's audition (stage 4): pressing on a window plays `note` (0..127) until
    // released; another press while one sounds moves to the new note. Any thread: only the note
    // wanted now is kept (an atomic), the audio thread acting on it each block, so nothing is
    // dropped and a press while the sample loads sounds once it is ready. It plays straight on
    // the instrument, not through the MIDI the modulation reads (velocity, note sources); a note
    // the keyboard holds is left to the keyboard.
    void auditionStart (int note) noexcept { auditionWanted.store (std::clamp (note, 0, 127)); }
    void auditionStop() noexcept { auditionWanted.store (-1); }

    // Saving (PRODUCT_SPEC §13, S3-3): the sample goes into the project, lossless (FLAC), unless
    // this is off (then only its path; a missing file can be relocated). Saved with the project.
    void setEmbedSample (bool embed) noexcept { embedSample.store (embed); }
    bool getEmbedSample() const noexcept { return embedSample.load(); }
    // Presets (message thread): the parameters, with the sample too if asked (it must be loaded).
    // Loading one without a sample keeps the sample playing. False, with the reason, on failure.
    bool savePreset (const juce::File& file, bool withSample, juce::String& error);
    bool loadPreset (const juce::File& file, juce::String& error);
    // (2026-11-25, the user: "a new blank preset: everything new but what is in the A / B windows")
    // A new sound: every parameter as a new instance has it but the tracks' (each sample's key and
    // alignment, the A / B mix, the gains, Match) and the song's key; the curves flat, the starter
    // macros, every route on, no preset name or notes. The samples and their clips stay.
    void newSound();
    // (2026-11-19) The presets' folders, side by side in presetRoot(): Whole (the whole presets:
    // defaultPresetFolder), Space, FX, Macros (partFolder); each kind its own extension. Files from
    // before (whole presets loose in the root, ".gsspreset"; the parts ".tynpart") are moved and
    // renamed into place once, the first time the root is asked for (a name already there: left
    // where it is); the old extensions are still read.
    static juce::File presetRoot();
    // Tests: off, the files from before are left as they are (never the user's moved by a test run).
    static inline bool tidyOldPresetFiles = true;
    static juce::File defaultPresetFolder();
    // The preset this sound came from (2026-11-18, docs/art/presets_ui.html): the whole preset last
    // loaded or saved, by its name (none yet: empty), and whether a control has been turned by hand
    // since (or a part loaded, a macro linked, a route switched). Both kept with the project.
    juce::String presetNameNow() const;
    bool presetEdited() const noexcept { return presetChanged.load (std::memory_order_relaxed); }
    void presetRenamed (const juce::String& from, const juce::String& to);  // (its file renamed)
    // Whether a whole preset's file carries its samples (read from its head: nothing loaded).
    static bool presetCarriesSamples (const juce::File& file);
    // A preset's file out of the way: into the system's bin. (Tests, their own folder: deleted.)
    static bool discardPreset (const juce::File& file);
    static void setPresetFolderForTests (const juce::File& folder);  // (none: the real one again)

    // (2026-11-23) Where a whole preset comes from: the factory's (in the plug-in's own bundle,
    // Contents/Resources/Presets: read only, they go where the plug-in goes), an artist's (a folder
    // each in Whole/Artists, the folder's name the artist's), the user's (Whole itself).
    static juce::File factoryPresetFolder();
    static juce::File artistsPresetFolder();
    static juce::Array<juce::File> presetFilesIn (const juce::File& folder);  // (both extensions, one a name, by name)
    // A whole preset's kind and style (one of presetTypes / presetStyles, or empty) and its notes:
    // how to use it. Kept in its file, and with this sound (the project) as the last one loaded had
    // them; what the panel shows, edits, and saves with a preset.
    struct PresetInfo
    {
        juce::String type, style, notes;
    };
    static const juce::StringArray& presetTypes();
    static const juce::StringArray& presetStyles();
    PresetInfo presetInfoNow() const;          // (message thread)
    void setPresetInfo (const PresetInfo& info);  // (message thread)
    static PresetInfo readPresetInfo (const juce::File& file);  // (its head and settings read: not its samples)

    // The presets of a part (2026-11-14, ProcessorParts.cpp): SPACE (every cloud's place and motion),
    // FX (every layer's effects, the room's objects) or the macros (names, links, where they stand),
    // alone in a file, without the sample. Loaded: that part changes, nothing else.
    enum class Part
    {
        space,
        fx,
        macros
    };
    static const char* partExtension (Part part) noexcept;  // ".tynspace", ".tynfx", ".tynmacro"
    static constexpr const char* oldPartExtension = ".tynpart";  // (to 2026-11-19, all three; still read)
    static juce::String partPattern (Part part);          // (a file chooser's: its own and the old)
    static bool inPart (Part part, const juce::String& parameterId);
    static juce::File partFolder (Part part);            // (beside the whole presets': Space, FX, Macros)
    static juce::Array<juce::File> partFiles (Part part);  // (those saved there, by name)
    bool savePart (Part part, const juce::File& file, juce::String& error);
    bool loadPart (Part part, const juce::File& file, juce::String& error);
    // The macros as a new instance has them: no names, nothing held (their values as they are).
    void clearMacros();
    // The preset of a part last loaded, saved or picked (a built-in one: by the interface), by its
    // name (none: empty; a whole preset loaded: none of the three). Not kept with the project.
    juce::String partPicked (Part part) const
    {
        const juce::ScopedLock lock (presetNameLock);
        return partNames[static_cast<std::size_t> (part)];
    }
    void setPartPicked (Part part, const juce::String& name)
    {
        const juce::ScopedLock lock (presetNameLock);
        partNames[static_cast<std::size_t> (part)] = name;
    }
    // Where the plug-in kept its presets under its working name, "Granular Spectral Synth" (to
    // 0.2.0): the two can be installed side by side, and a project moves over by a preset saved
    // there, so the preset menu offers that folder's too.
    static juce::File legacyPresetFolder();
    // The presets to offer: the folder's own by name, then the old folder's that it has none of
    // the same name of (`fromLegacy`: how many of the list's last are those).
    static juce::Array<juce::File> presetsToOffer (const juce::File& folder, const juce::File& legacy, int& fromLegacy);
    static constexpr const char* presetExtension = ".tynpreset";
    static constexpr const char* oldPresetExtension = ".gsspreset";  // (to 2026-11-19; still read)
    static juce::String presetPattern();                             // (a file chooser's: both)
    // The analysis cache (default: AnalysisCache::defaultFolder(); tests give one of their own, or
    // none). Before loading.
    void setAnalysisCache (std::unique_ptr<AnalysisCache> cache);
    void clearAnalysisCache();
    // Tests: the folder processors made from now on cache in (an empty File: the default).
    static void setDefaultAnalysisCacheFolderForTests (const juce::File& folder);

    // Layers (S3-5): "split again" draws the timbre layers anew (another NMF start; analyses
    // again, saved with the project). The curves' breakpoints (curve 0..5: offset, speed, freeze,
    // spray, volume, A/B; x 0..1, y -1..1, at most gss::Curve::maxPoints; none: its tilt and
    // bend knobs), saved with the project and presets. Message thread.
    void splitAgain();
    int getSplitSeed() const noexcept { return splitSeed.load(); }
    std::vector<juce::Point<float>> getCurvePoints (int curve) const;
    void setCurvePoints (int curve, std::vector<juce::Point<float>> points);
    static const juce::StringArray& curveNames();

    // The sample converted to another rate (windowed sinc, aligned: no added delay).
    static juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& audio, double fromRate, double toRate);

    static constexpr int latencySamples = 256;  // PRODUCT_SPEC §14.1
    static constexpr int lowLatencySamples = 64;  // the low-latency switch (S3-6): notes may start their time part late
    // The output limiter (PRODUCT_SPEC §18.6): look-ahead brickwall at -1 dBFS, 1.5 ms ahead (0.5 ms
    // with low latency), its delay part of the latency reported whether it is on or not.
    static constexpr float limiterCeilingDb = -1.0f;
    static int limiterLength (bool lowLatency, double sampleRate) noexcept;
    // The latency reported: the engine's and the limiter's.
    int reportedLatency() const noexcept;
    // Load-time level alignment: the gain that brings a sample whose sounding parts are at this RMS
    // (dBFS) to levelTargetDb, at most 12 dB up and 36 dB down (1 for silence).
    static constexpr double levelTargetDb = -18.0;
    static float levelAlignGain (double soundingRmsDb) noexcept;
    static constexpr int layerControls = 8;     // layers with their own playhead controls (PRODUCT_SPEC Q8: up to 8)
    static constexpr int spaceLayers = 16;      // layers with their own mute, solo, place, motion and effects (2026-11-10: all of them)
    static constexpr double maxSampleSeconds = 180.0;
    static constexpr double fadeSeconds = 0.015;  // a replaced slot's voices fade out over this

private:
    class AnalysisThread;  // ProcessorAnalysis.cpp
    struct AnalysisThreadDeleter  // (the thread is only complete in ProcessorAnalysis.cpp)
    {
        void operator() (AnalysisThread* thread) const noexcept;
    };
    void startAnalysis();  // the analysis thread made and started (constructor)
    void stopAnalysis();   // ... any build cancelled, the thread stopped and joined (destructor)
    void wakeAnalysis();   // ... asked to look at the requests again now
    struct Request
    {
        juce::File file;
        juce::Time modified;
        std::shared_ptr<const juce::AudioBuffer<float>> audio;  // or this (tests)
        double audioRate = 0.0;
        juce::String name;
        int generation = 0;
        std::shared_ptr<const juce::MemoryBlock> flac;  // or this: the sample saved with the project
        float flacScale = 1.0f;                         // its samples' scale (float files past full scale)
        bool hasSource() const noexcept { return audio != nullptr || flac != nullptr || file != juce::File(); }
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    gss::Key currentKey() const noexcept;
    // A slot's sample key (0: detected, else 1 + root x 2 + minor) and alignment (gss::AlignMode)
    // settings as one number: a change builds it again. Wanted: -1 while the slot has no sample.
    int currentAlignCode (int slot) const noexcept;
    int wantedAlignCode (int slot) const noexcept;
    // The layer count and split seed as one number (a change analyses again), and whether the
    // instrument is wanted for Classic.
    int currentSplitCode() const noexcept;
    bool wantsClassic() const noexcept;
    // The breakpoints from the state's tree into the audio thread's copy (message thread).
    void publishCurvePoints();
    gss::InstrumentSettings settingsFor (const GssSlot& slot) const noexcept;
    gss::Room roomSettings() const noexcept;  // the room's objects as the parameters have them
    // What a slot's track is doing (its problem, if any, was the sample's before: gone).
    void setStatus (int slot, const juce::String& text, bool busy);
    // An instrument handed over: each track's line, and what is wrong with it ("": nothing).
    void setBuilt (const juce::String& textA, const juce::String& textB, bool ready, const juce::String& problemA, const juce::String& problemB);
    void newRequest (int slot, Request r);
    // A saved state's or preset's sample for a slot: the one saved with it, else its file, else none.
    void restoreSample (int slot, std::shared_ptr<const juce::MemoryBlock> flac, const juce::File& file, const juce::String& name, float scale,
                        const juce::String& from);
    void dropSlots();               // all of them, with the audio thread stopped
    void takeIncoming() noexcept;   // audio thread
    void takeAudition (gss::Instrument* instrument) noexcept;  // audio thread: the audition wanted against the one sounding
    std::atomic<int> auditionWanted { -1 };       // the note wanted (-1: none)
    std::atomic<bool> auditionCleared { false };  // reset(): the instrument's notes are gone
    int auditionPlaying = -1;                     // (audio thread) the audition note sounding
    const void* auditionOn = nullptr;             // (audio thread) the instrument it sounds on
    std::bitset<128> hostHeld;                    // (audio thread) the notes the host's MIDI holds
    bool bypassing = false;                       // (audio thread) the last block was bypassed
    bool upToDate() const noexcept; // audio thread: the slot playing is the one wanted now
    void waitForSlot();             // audio thread, offline only
    void handleMidi (const juce::MidiMessageMetadata& meta, int count) noexcept;

    juce::AudioProcessorValueTreeState state;
    // The macros' links (MacroLinks.h): every parameter below is read through them (read()).
    gss::MacroLinks macroLinks;
    juce::CriticalSection macroLinksLock;  // (the links' list: the interface's thread and whichever restores a state)
    gss::ParamRead read (const juce::String& id);
    void publishMacros();    // the links as the state's tree has them (a state restored)
    void macrosToState();    // the tree as the links are (a link made or let go)
    juce::String presetName;                  // (the interface's thread and whichever restores a state: presetNameLock)
    juce::CriticalSection presetNameLock;
    std::array<juce::String, 3> partNames;    // (the same)
    std::atomic<bool> presetChanged { false };
    void presetIs (const juce::String& name);  // this sound is that preset, as it is now
    void markEdited() noexcept { presetChanged.store (true, std::memory_order_relaxed); }
    // (a control turned by hand in this interface: the sound is no longer the preset's. What the host
    // sets itself, its own view of the parameters, automation played back, makes no gesture here
    // and does not count.)
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged (juce::AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int) override { markEdited(); }
    std::array<std::atomic<float>, gssmod::numMacros> macroHomes {};
    std::atomic<int> macroHomesChanges { 0 };
    void macrosAreHome();        // where the macros stand now is their home (a preset loaded or saved)
    bool applyMacroSet (bool layersInAndOut, bool again = true);  // (the starter's or the layers')
    void macroHomesFromState();  // their homes as the state's tree has them (a project restored; none: 0)
    gss::ParamRead outputGainParam = nullptr;
    gss::ParamRead attackParam = nullptr;
    gss::ParamRead decayParam = nullptr;
    gss::ParamRead sustainParam = nullptr;
    gss::ParamRead releaseParam = nullptr;
    gss::ParamRead velocityDepthParam = nullptr;
    gss::ParamRead shapeParam = nullptr;
    gss::ParamRead positionParam = nullptr;
    gss::ParamRead speedParam = nullptr;
    gss::ParamRead sprayParam = nullptr;
    gss::ParamRead densityParam = nullptr;
    gss::ParamRead grainLengthParam = nullptr;
    gss::ParamRead snapParam = nullptr;
    gss::ParamRead protectParam = nullptr;
    gss::ParamRead keyRootParam = nullptr;
    gss::ParamRead keyModeParam = nullptr;
    gss::ParamRead sampleKeyParam = nullptr;
    gss::ParamRead alignParam = nullptr;
    gss::ParamRead sampleKeyBParam = nullptr;
    gss::ParamRead alignBParam = nullptr;
    gss::ParamRead mixBParam = nullptr;
    gss::ParamRead matchLevelsParam = nullptr;
    gss::ParamRead gainAParam = nullptr;
    gss::ParamRead gainBParam = nullptr;
    gss::ParamRead layerModeParam = nullptr;
    // S3-6.
    gss::ParamRead randomAmountParam = nullptr;
    gss::ParamRead fixedSeedParam = nullptr;
    gss::ParamRead onsetRandomParam = nullptr;
    gss::ParamRead widthParam = nullptr;
    gss::ParamRead balanceParam = nullptr;
    gss::ParamRead freezeOnReleaseParam = nullptr;
    gss::ParamRead filterTypeParam = nullptr;
    gss::ParamRead filterCutoffParam = nullptr;
    gss::ParamRead filterResonanceParam = nullptr;
    gss::ParamRead filterKeyTrackParam = nullptr;
    gss::ParamRead filterVelocityParam = nullptr;
    gss::ParamRead snapSpeedParam = nullptr;
    gss::ParamRead qualityParam = nullptr;
    gss::ParamRead lowLatencyParam = nullptr;
    gss::ParamRead speedSyncParam = nullptr;
    gss::ParamRead speedBarsParam = nullptr;
    gss::ParamRead densitySyncParam = nullptr;
    gss::ParamRead densityNoteParam = nullptr;
    gss::ParamRead beatJumpParam = nullptr;
    gss::ParamRead beatJumpEveryParam = nullptr;
    gss::ParamRead positionHitsParam = nullptr;
    gss::ParamRead snapToChordParam = nullptr;
    gss::ParamRead pitchRandomParam = nullptr;
    int wantedRandomSteps() const noexcept;
    // The prism copies the grains' streams need (stage 5d): each layer's chord's (Modern, the layers
    // the split makes; Classic's prism is in the tiles alone: none).
    gss::PrismCopies wantedPrismCopies() const noexcept;
    // The host's tempo for this block (beat sync), and the beat clock for jumps.
    double blockBpm = 120.0, blockBeatsPerBar = 4.0;
    double beatsSinceNote = 0.0;
    bool noteStartedThisBlock = false;
    void timerCallback() override;  // the reported latency follows the switch (message thread)
    // Modulation (S3-7): the parameters, the sources' state (audio thread), each target's offset
    // this block (in its 0..1 range).
    struct LfoParams
    {
        gss::ParamRead shape, rate, sync, beat, retrigger, drunk;
    };
    struct EnvelopeParams
    {
        gss::ParamRead attack, decay, sustain, release;
    };
    struct SlotParams
    {
        gss::ParamRead source, target, depth, offset;
    };
    std::array<LfoParams, gssmod::numLfos> lfoParams {};
    std::array<EnvelopeParams, gssmod::numEnvelopes> envelopeParams {};
    std::array<gss::ParamRead, gssmod::numMacros> macroParams {};
    std::array<SlotParams, gssmod::numSlots> slotParams {};
    gss::ParamRead bendRangeParam = nullptr;
    gss::ParamRead bendStepsParam = nullptr;
    std::array<juce::RangedAudioParameter*, gssmod::numTargets> modTargets {};
    std::array<gss::ParamRead, gssmod::numTargets> modTargetRaw {};
    std::array<float, gssmod::numTargets> modOffset {};
    std::array<std::atomic<float>, gssmod::numSlots> routeNow {};  // (2026-11-28) what each route adds now (its 0..1 range's share)
    std::atomic<int> routesOff { 0 };  // (a bit a slot: off)
    void routesOffFromTree (const juce::ValueTree& tree);
    std::array<gssmod::Lfo, gssmod::numLfos> lfos;
    std::array<gssmod::Envelope, gssmod::numEnvelopes> modEnvelopes;
    std::array<float, gssmod::numSources> sourceValues {};
    float lastVelocity = 1.0f, modWheel = 0.0f, aftertouch = 0.0f, pitchBendValue = 0.0f;
    int lastNote = 60;
    // The keys held, newest last, as the instrument keeps them (releasing the newest goes back
    // to the one before: the sources follow it).
    std::array<std::pair<int, float>, 16> modHeld {};
    int modHeldCount = 0;
    // A target's value with this block's modulation.
    float modded (int target) const noexcept;
    // The sources from the block's MIDI and their clocks, then the targets' offsets (audio thread).
    void updateModulation (const juce::MidiBuffer& midi, int count, bool playing, double ppq) noexcept;
public:
    // For the editor and tests: a source's value in the last block (-1 .. 1, or 0 .. 1).
    float sourceValue (int source) const noexcept
    {
        return source >= 0 && source < gssmod::numSources ? sourceValues[static_cast<std::size_t> (source)] : 0.0f;
    }
private:
    gss::ParamRead layersParam = nullptr;
    std::array<gss::ParamRead, gss::PlayheadCurves::count> curveTiltParams {}, curveBendParams {};
    std::atomic<int> splitSeed { 0 };
    using CurvePoints = std::array<gss::Curve, gss::PlayheadCurves::count>;  // (their points only)
    mutable TripleBuffer<CurvePoints> curvePoints;
    // The samples on the tracks (2026-11-07): in the state tree (saved with the project and in
    // presets), published to the audio thread as the curve points are.
    juce::CriticalSection clipsWriter;
    mutable TripleBuffer<std::array<gss::Clip, gss::numClipSlots>> clips;
    void publishClips();
    juce::CriticalSection curvePointsWriter;  // (one writer at a time: the editor, a state or preset recall)
    gss::ParamRead limiterParam = nullptr;
    gss::ParamRead loudnessAlignParam = nullptr;
    gss::ParamRead playheadModeParam = nullptr;
    gss::ParamRead runFreeParam = nullptr;
    gss::ParamRead loopParam = nullptr;
    gss::ParamRead layerRandomOffsetParam = nullptr;
    gss::ParamRead layerRandomSpeedParam = nullptr;
    gss::ParamRead layerRandomSprayParam = nullptr;
    gss::ParamRead grainEnvelopeParam = nullptr;
    gss::ParamRead grainSkewParam = nullptr;
    gss::ParamRead grainSkewRandomParam = nullptr;
    gss::ParamRead lengthJitterParam = nullptr;
    gss::ParamRead volumeRandomParam = nullptr;
    gss::ParamRead panRandomParam = nullptr;
    gss::ParamRead reverseChanceParam = nullptr;
    gss::ParamRead octaveChanceParam = nullptr;
    struct LayerParams
    {
        gss::ParamRead offset = nullptr;
        gss::ParamRead speed = nullptr;
        gss::ParamRead freeze = nullptr;
        gss::ParamRead spray = nullptr;
        gss::ParamRead volume = nullptr;
        gss::ParamRead mute = nullptr;
        gss::ParamRead solo = nullptr;
        gss::ParamRead mixB = nullptr;
        gss::ParamRead pan = nullptr;       // placement (stage 5a)
        gss::ParamRead distance = nullptr;
        gss::ParamRead spread = nullptr;
        gss::ParamRead motion = nullptr;    // (stage 5b) how its grains move, their flow, how much
        gss::ParamRead flow = nullptr;
        gss::ParamRead motionAmount = nullptr;
        gss::ParamRead clock = nullptr;     // (2026-11-08) when its movement runs: auto, retrig, free
        gss::ParamRead stretch = nullptr;   // (stage 5c) its material: stretch (in key or free), strip and how much, excite
        gss::ParamRead stretchMode = nullptr;
        gss::ParamRead strip = nullptr;
        gss::ParamRead stripAmount = nullptr;
        gss::ParamRead excite = nullptr;
        gss::ParamRead disperse = nullptr;  // (stage 5d) its particle stage: dispersion (ms) and order, prism chord, width, amount; the motion's Doppler
        gss::ParamRead disperseOrder = nullptr;
        gss::ParamRead prism = nullptr;
        gss::ParamRead prismWidth = nullptr;
        gss::ParamRead prismAmount = nullptr;
        gss::ParamRead doppler = nullptr;
        // (2026-11-09, the FX page) each effect switched on or off, its amount kept
        gss::ParamRead stretchOn = nullptr;
        gss::ParamRead stripOn = nullptr;
        gss::ParamRead exciteOn = nullptr;
        gss::ParamRead disperseOn = nullptr;
        gss::ParamRead prismOn = nullptr;
        // (2026-11-09) its glitches (glitchKeys order): switched on or off, their chances
        std::array<gss::ParamRead, 4> glitchOn {}, glitch {};
        gss::ParamRead crushMode = nullptr;  // (free, in key or in chord)
        gss::ParamRead zipMode = nullptr;
        gss::ParamRead exciteMode = nullptr;  // (2026-11-23: in key or in chord)
    };
    std::array<LayerParams, spaceLayers> layerParams {};  // (the playheads' six: null past layerControls)
    gss::ParamRead attackOwnPlaceParam = nullptr;
    gss::ParamRead attackPanParam = nullptr;
    gss::ParamRead attackDistanceParam = nullptr;
    gss::ParamRead attackSpreadParam = nullptr;
    gss::ParamRead wholePanParam = nullptr;
    gss::ParamRead wholeDistanceParam = nullptr;
    gss::ParamRead wholeSpreadParam = nullptr;
    gss::ParamRead wholeMotionParam = nullptr;
    gss::ParamRead wholeFlowParam = nullptr;
    gss::ParamRead motionStaggerParam = nullptr;
    gss::ParamRead wholeMotionAmountParam = nullptr;
    gss::ParamRead wholeClockParam = nullptr;
    gss::ParamRead wholeStretchParam = nullptr;
    gss::ParamRead wholeStretchModeParam = nullptr;
    gss::ParamRead wholeStripParam = nullptr;
    gss::ParamRead wholeStripAmountParam = nullptr;
    gss::ParamRead wholeExciteParam = nullptr;
    gss::ParamRead wholeExciteModeParam = nullptr;
    gss::ParamRead wholeDisperseParam = nullptr;
    gss::ParamRead wholeDisperseOrderParam = nullptr;
    gss::ParamRead wholePrismParam = nullptr;
    gss::ParamRead wholePrismWidthParam = nullptr;
    gss::ParamRead wholePrismAmountParam = nullptr;
    gss::ParamRead wholeDopplerParam = nullptr;
    gss::ParamRead wholeStretchOnParam = nullptr;  // (2026-11-09) the whole sound's effects switched on or off
    gss::ParamRead wholeStripOnParam = nullptr;
    gss::ParamRead wholeExciteOnParam = nullptr;
    gss::ParamRead wholeDisperseOnParam = nullptr;
    gss::ParamRead wholePrismOnParam = nullptr;
    std::array<gss::ParamRead, 4> wholeGlitchOnParams {}, wholeGlitchParams {};  // (2026-11-09)
    // (2026-11-09, ALL LAYERS) the master over every layer's own: the room's width, depth and
    // spread, the motion's amount, each effect's amount (stretch, strip, excite, disperse, prism)
    gss::ParamRead spaceWidthParam = nullptr;
    gss::ParamRead spaceDepthParam = nullptr;
    gss::ParamRead spaceSpreadParam = nullptr;
    gss::ParamRead layersLowOffParam = nullptr, layersHighOffParam = nullptr;  // (2026-11-25)
    gss::ParamRead motionMasterParam = nullptr;
    std::array<gss::ParamRead, 5> fxMasterParams {};
    std::array<gss::ParamRead, 4> glitchMasterParams {};  // (2026-11-09) each glitch's chances scaled
    gss::ParamRead glitchAttacksParam = nullptr;         // ... and on the attacks too
    gss::ParamRead wholeCrushModeParam = nullptr;        // ... the whole sound's crush and zip: free or in key
    gss::ParamRead wholeZipModeParam = nullptr;
    gss::ParamRead wellOnParam = nullptr;  // (2026-11-09) the objects switched on or off, their amount kept
    gss::ParamRead fogOnParam = nullptr;
    gss::ParamRead stringsOnParam = nullptr;
    gss::ParamRead wellAmountParam = nullptr;  // (stage 5e) the gravity well: how strong, where, how far it reaches
    gss::ParamRead wellXParam = nullptr;
    gss::ParamRead wellZParam = nullptr;
    gss::ParamRead wellSizeParam = nullptr;
    gss::ParamRead wellModeParam = nullptr;  // (2026-11-09) sink, black hole, fall in key
    gss::ParamRead fogAmountParam = nullptr;  // (stage 5e) the fog: how fast it thickens with depth, its tail, how far it goes into the key
    gss::ParamRead fogTailParam = nullptr;
    gss::ParamRead fogInKeyParam = nullptr;
    gss::ParamRead fogTuningParam = nullptr;
    // (2026-11-23) The chord input: its channel (0 off, else 1 .. 16) and the notes held on it.
    gss::ParamRead chordChannelParam = nullptr;
    std::bitset<128> chordKeys;                   // (audio thread)
    int chordChannelWas = 0;
    std::uint16_t chordPcs() const noexcept;
    std::atomic<std::uint16_t> chordShownPcs { 0 };  // (2026-11-26) for the editor: chordShown, noteShown
    std::atomic<int> noteShownPc { -1 };
    gss::ParamRead stringsAmountParam = nullptr;  // (stage 5e) the strings: how much, at what depth, tuned to the key or the chord, how long they ring
    gss::ParamRead stringsDistanceParam = nullptr;
    gss::ParamRead stringsTuningParam = nullptr;
    gss::ParamRead stringsDecayParam = nullptr;
    struct PaneParams  // (stage 5e) a pane of coloured glass: how dense, where, how big, its colour
    {
        gss::ParamRead amount = nullptr;
        gss::ParamRead x = nullptr;
        gss::ParamRead distance = nullptr;
        gss::ParamRead size = nullptr;
        gss::ParamRead colour = nullptr;
        gss::ParamRead on = nullptr;  // (2026-11-09)
        gss::ParamRead type = nullptr;  // (2026-11-09) its kind, tone, shift, its shift random, into the key
        gss::ParamRead tone = nullptr;
        gss::ParamRead shift = nullptr;
        gss::ParamRead shiftMode = nullptr;
        gss::ParamRead tuning = nullptr;
    };
    std::array<PaneParams, gss::Room::maxPanes> paneParams {};
public:
    // The strings' tunings and the glass's colours (gss::StringTuning, gss::GlassColour in order).
    static const juce::StringArray& stringTuningNames();
    static const juce::StringArray& glassColourNames();
private:
public:
    // The motions' and flows' names (stage 5b: gss::Motion, gss::Flow in order).
    static const juce::StringArray& motionNames();
    static const juce::StringArray& flowNames();
    // The motions' clocks (gss::MotionClock in order).
    static const juce::StringArray& clockNames();
    // The strip's modes (gss::Strip in order); the stretch's (in key, free).
    static const juce::StringArray& stripNames();
    static const juce::StringArray& stretchModeNames();
    // The particle stage's (stage 5d): the dispersion's orders, the prism's chords (gss::DisperseOrder,
    // gss::PrismChord in order).
    static const juce::StringArray& disperseOrderNames();
    static const juce::StringArray& prismNames();
    // ALL LAYERS (2026-11-09): a layer's place under the master (Width scales its pan, Depth moves
    // it back or forward, Spread scales its spread; percent as the parameters), and back (the
    // room's handles dragged: the layer's own place for a place shown). Classic's whole sound and
    // the attacks have none.
    static gss::GrainPlace underMaster (const gss::GrainPlace& own, float widthPct, float depthPct, float spreadPct) noexcept;
    static gss::GrainPlace ownUnderMaster (const gss::GrainPlace& shown, float widthPct, float depthPct, float spreadPct) noexcept;
    // The effects' masters' and switches' names, in order (stretch, strip, excite, disperse, prism).
    static const char* const* effectKeys() noexcept;
    // The glitches' (2026-11-09, Glitch.h): ratchet, crush, zip, jump; and their chances by default (%).
    static constexpr int numGlitches = 4;
    static const char* const* glitchKeys() noexcept;
    static const float* glitchDefaults() noexcept;
private:

    HelperWorkgroup helperGroup;                    // (before the helpers: they hold places in it)
    gss::RealtimeWorkers workers;
    GssSlot* active = nullptr;                      // the audio thread's
    GssSlot* fading = nullptr;                      // the audio thread's: the replaced slot, fading out
    int fadeLeft = 0, fadeLength = 1;
    juce::AudioBuffer<float> fadeBuffer;
    std::atomic<GssSlot*> incoming { nullptr };     // built, waiting for the audio thread
    std::atomic<GssSlot*> outgoing { nullptr };     // replaced, waiting to be freed
    std::atomic<double> hostRate { 0.0 };
    std::atomic<int> dropEpoch { 0 };               // slots dropped (prepareToPlay): build again
    std::array<std::atomic<int>, numSlots> requestGeneration {};
    std::array<std::atomic<bool>, numSlots> requestHasSource {};
    std::atomic<int> buildingSlot { -1 };           // the slot the analysis thread builds (-1: none)
    std::atomic<bool> cancelBuild { false };
    std::atomic<bool> analysisHeld[2] {}, analysisParked[2] {};  // tests, by AnalysisStop
    juce::WaitableEvent published;                  // a slot or a failure was published
    bool prepared = false;

    mutable juce::CriticalSection requestLock;
    std::array<Request, numSlots> request;
    mutable juce::CriticalSection statusLock;
    Status status;
    mutable juce::CriticalSection overviewLock;      // the analysis thread and the editor's
    std::array<std::shared_ptr<const Overview>, numSlots> overview;
    void setOverview (int slot, std::shared_ptr<const Overview> next);
    // Written by the audio thread every block (its only writer), read by the editor (one
    // reader): a whole block's playheads at a time. Cleared (reset, release: nothing plays) by
    // a flag the next block's write takes down, so the buffer keeps one writer.
    mutable TripleBuffer<Playheads> shownPlayheads;
    mutable TripleBuffer<Playheads> stripPlayheads;  // (the tracks' strips': the message thread reads it)
    mutable TripleBuffer<NoteMotions> shownMotions;
    std::atomic<bool> playheadsCleared { true };
    mutable std::atomic<float> shownBarSec { 2.0f };  // the last block's bar (seconds; set as the settings are made)
    void showPlayheads (const gss::Instrument* instrument) noexcept;
    // A cloud's motion from the controls (layer 0..7; else the whole sound's), breathing over a
    // bar of barSec: the settings' and the room's alike.
    gss::GrainMotion motionAt (int layer, double barSec) const noexcept;
    static_assert (Playheads::maxLayers == gss::InstrumentSettings::maxLayers);
    std::atomic<float> editorScale { 0.0f };
    std::atomic<int> editorFolds { -1 };
    std::atomic<int> editorMode { -1 };
    std::atomic<bool> stateLoaded { false };  // (a project or a preset loaded into it: not a new sound any more)
    std::atomic<float> soundLevel { 0.0f };
    std::atomic<float> shownSnap { -1.0f };  // (-1: none yet, the knob's)
#if GSS_VALIDATION_BUILD
    // (the pluginval build only: what the checks made it do, written to GSS_VALIDATION_LOG on closing)
    std::atomic<juce::int64> validationBlocks { 0 }, validationAudible { 0 }, validationNonFinite { 0 };
    std::atomic<float> validationPeak { 0.0f };
#endif
    ParticleRing particles;
    ParticleRing stripParticles { 4096 };  // (the tracks' strips')
    ParticleFan particleFan { particles, stripParticles };
    // Each slot's current sample, lossless, for the project (made once per sample by the analysis
    // thread).
    struct Embedded
    {
        std::shared_ptr<const juce::MemoryBlock> flac;
        float scale = 1.0f;
        int generation = 0;  // the request it is for
    };
    mutable juce::CriticalSection embedLock;
    std::array<Embedded, numSlots> embedded;
    std::atomic<bool> embedSample { true };
    juce::CriticalSection cacheLock;  // the analysis thread's use of the cache against its replacement
    std::unique_ptr<AnalysisCache> analysisCache;
    juce::ValueTree parametersOnly();
    std::unique_ptr<AnalysisThread, AnalysisThreadDeleter> analysis;

    // The test log, and the audio thread's part of it: the engine's counters at the block
    // before and the instrument they were (noteLogBlock). The message thread's: the file that
    // started a run (pollTestLog).
    TestRecorder testLog;
    gss::Instrument::Stats logLast;
    const GssSlot* logSlot = nullptr;
    void noteLogBlock (const juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, bool bypassed) noexcept;
    void logBaseline() noexcept;  // (a run's first block: the engine's counters from here)
    juce::CriticalSection logLock;  // starting, stopping and the look for the file (the timer; prepareToPlay on whichever thread)
    bool logMarkerSeen = false, logByMarker = false;
    juce::String logMarkerNotes;
    int logTicks = 0;
    std::atomic<std::uint32_t> blocksSeen { 0 };  // processBlock calls (the audio runs: pollTestLog)
    std::uint32_t logBlocksSeen = 0;

    juce::SmoothedValue<float> outputGain;
    juce::SmoothedValue<float> levelAlign;  // the active slot's alignment gain (or 1 with Auto level off)
    bool levelAlignJump = true;             // a new slot: its own gain from its first sample (eased only when switched)
    gss::dsp::BrickwallLimiter limiter;
    // The limiter's lengths at the rate prepared (the latency reported and the delay applied agree).
    int limiterLengthNormal = limiterLength (false, 48000.0), limiterLengthLow = limiterLength (true, 48000.0);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GssAudioProcessor)
};
