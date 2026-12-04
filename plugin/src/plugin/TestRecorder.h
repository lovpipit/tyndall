#pragma once

// Test logs (2026-11-13, ARCHITECTURE 13.16): what the plug-in did while the user tried something
// in a host, written down so that it can be looked at afterwards (a load that jumps, a note that
// starts again, which controls moved). Off, nothing is measured and nothing costs anything; on,
// the audio thread notes one fixed-size record per processBlock call and one per event (a
// parameter with a new value, a note on or off, a new instrument) into two lock-free queues, and
// a thread of the recorder's own writes them to files: the audio thread never touches a file,
// allocates or waits. A queue that is full drops records (counted, and said in the summary), and
// so does a file past maxFileBytes.
//
// A run is a folder of its own under the base folder (named by its time):
//   info.txt        the host, the rates, the machine, the samples, the notes given at the start
//   state.xml       the plug-in's parameters as they were at the start (no sample)
//   parameters.csv  each parameter's index, id and name (the events name them by id)
//   blocks.csv      one line per processBlock call: its time against its length, what the
//                   engine did in it and where its time went, the controls as the engine got them
//   events.csv      one line per parameter change (seen at the block's start), note and new instrument
//   summary.txt     written at the end: the blocks over their time, the longest, where the time
//                   went, restarts, the parameters that moved most (in Chinese: the user's own notes)
//
// Threads: start() and stop() on the message thread (never while the other runs); begin(),
// event(), block(), markSet() and end() on the audio thread; the files on the recorder's thread.

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <cstdint>
#include <vector>

class TestRecorder final : private juce::Thread
{
public:
    // One processBlock call. begin() and end() set the first line; the processor fills in the rest
    // (what the engine did: this block's part of its counters) in between.
    struct Block
    {
        std::int64_t sample = 0;  // samples recorded before this block
        std::int32_t count = 0, paramChanges = 0;
        float ms = 0.0f, gapMs = 0.0f, setMs = 0.0f;  // the call's time; since the call before began; up to the engine's render

        bool offline = false, bypassed = false, built = false, takenBack = false;
        std::int32_t voices = 0, notesOn = 0, notesOff = 0, restarts = 0, lateNotes = 0, fills = 0, fillsHere = 0, slowWaits = 0, changes = 0;
        std::int32_t framesAtOnce = 0, framesAheadHere = 0, framesAgain = 0, grainsHeld = 0, grainsMoved = 0;
        float tileWorkHere = 0.0f;
        // (2026-11-18) the grains in the pools at the block's end; the grain-samples it rendered, and by the way they were
        std::int32_t grains = 0, grainSamples = 0, crushedSamples = 0, matrixSamples = 0, steppedSamples = 0, bentSamples = 0;
        // ... the grains the work ceiling left out in it (at its hard limit among them), the chance a grain was kept
        std::int32_t grainsLeftOut = 0, grainsAtLimit = 0;
        float grainKeep = 1.0f;
        float renderMs = 0.0f, voicesMs = 0.0f, fadingMs = 0.0f, liveMs = 0.0f, changeMs = 0.0f, restartMs = 0.0f, fillMs = 0.0f, aheadMs = 0.0f,
              waitMs = 0.0f, grainMs = 0.0f, tilePlanMs = 0.0f, tileNowMs = 0.0f, roomMs = 0.0f;
        float shape = 0.0f, position = 0.0f, speed = 0.0f, spray = 0.0f, snap = 0.0f, peak = 0.0f;  // as the engine got them; the output's peak
    };
    enum class Kind : std::int32_t { parameter, noteOn, noteOff, built };

    TestRecorder();
    ~TestRecorder() override;

    // Starts a run in a new folder under `base` (false: one is running, or the folder or its
    // files could not be made). `info`: the lines of info.txt; `state`: the parameters (may be
    // null); `parameters`: watched for new values (they must outlive the run).
    bool start (const juce::File& base, const juce::String& info, const juce::String& notes, const juce::XmlElement* state,
                const juce::Array<juce::AudioProcessorParameter*>& parameters, double sampleRate);
    // Ends the run and writes the summary (`notes`: added to it; "": none). Nothing if none runs.
    void stop (const juce::String& notes = {});
    bool on() const noexcept { return recording.load (std::memory_order_acquire); }
    // The run's folder (the last one's once stopped; none yet: an empty File); its length so far
    // in audio, the time since it began, the bytes written, the rate it was started at.
    juce::File folder() const;
    double seconds() const noexcept;
    double wallSeconds() const noexcept;
    std::int64_t bytes() const noexcept { return written.load (std::memory_order_relaxed); }
    double sampleRate() const noexcept { return rate; }
    static constexpr std::int64_t maxFileBytes = std::int64_t { 400 } * 1024 * 1024;  // each of the two files: lines past it are dropped

    // The audio thread. begin(): false when nothing is recorded (then none of the others is
    // called); else the block's start is marked and the parameters with new values noted.
    bool begin (int count) noexcept;
    void event (Kind kind, int index, float value, int offset = 0) noexcept;
    Block& block() noexcept { return current; }
    void markSet() noexcept;  // (the engine's render is about to start)
    void markEnd() noexcept;  // (the block's work is done: what follows is the recorder's own)
    void end() noexcept;

private:
    struct Event
    {
        std::int64_t sample = 0;
        Kind kind = Kind::parameter;
        std::int32_t index = 0;
        float value = 0.0f;
    };
    void run() override;
    void drain();
    void writeBlock (const Block& b);
    void writeEvent (const Event& e);
    void writeSummary (const juce::String& notes);

    std::atomic<bool> recording { false }, inBlock { false };
    std::atomic<std::int64_t> recorded { 0 };  // samples (seconds())
    std::atomic<int> droppedBlocks { 0 }, droppedEvents { 0 };
    std::atomic<std::int64_t> written { 0 };
    std::int64_t blockBytes = 0, eventBytes = 0;  // (the recorder's thread's)
    double rate = 48000.0, beganMs = 0.0;
    juce::CriticalSection folderLock;
    juce::File runFolder;

    // The audio thread's.
    Block current;
    std::int64_t samples = 0, started = 0, lastStart = 0, setAt = 0, endAt = 0;
    std::vector<juce::AudioProcessorParameter*> watched;
    std::vector<float> lastValues;

    // The queues (the audio thread writes, the recorder's thread reads; their memory only while a run goes).
    juce::AbstractFifo blockFifo { 8192 }, eventFifo { 1 << 17 };
    std::vector<Block> blocks;
    std::vector<Event> events;

    // The recorder's thread's (and stop()'s, once it has ended).
    std::unique_ptr<juce::FileOutputStream> blockFile, eventFile;
    juce::StringArray ids, names;
    juce::String startNotes;
    struct Totals;
    std::unique_ptr<Totals> totals;
};
