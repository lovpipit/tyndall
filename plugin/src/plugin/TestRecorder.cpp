#include "plugin/TestRecorder.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <thread>

namespace
{
juce::String zh (const char* utf8) { return juce::String (juce::CharPointer_UTF8 (utf8)); }

double msOf (std::int64_t ticks) noexcept
{
    return 1000.0 * juce::Time::highResolutionTicksToSeconds (ticks);
}

// Text files a Windows editor reads as UTF-8 (the byte order mark first).
bool writeText (const juce::File& file, const juce::String& text)
{
    file.deleteFile();
    if (auto out = file.createOutputStream(); out != nullptr && out->openedOk())
    {
        out->write ("\xEF\xBB\xBF", 3);
        const juce::String lines = text.replace ("\r\n", "\n").replace ("\n", "\r\n");
        out->write (lines.toRawUTF8(), lines.getNumBytesAsUTF8());
        out->flush();
        return out->getStatus().wasOk();
    }
    return false;
}

juce::String quoted (const juce::String& text)
{
    return "\"" + text.replace ("\"", "\"\"") + "\"";
}

// Where a block's time went (ms), as blocks.csv has it.
enum Part { whole, setting, render, live, change, restart, voices, grain, fill, ahead, tileNow, fading, waits, tilePlan, room, partCount };

std::array<double, partCount> partsOf (const TestRecorder::Block& b) noexcept
{
    return { b.ms, b.setMs, b.renderMs, b.liveMs, b.changeMs, b.restartMs, b.voicesMs, b.grainMs, b.fillMs, b.aheadMs, b.tileNowMs, b.fadingMs,
             b.waitMs, b.tilePlanMs, b.roomMs };
}
}

struct TestRecorder::Totals
{
    std::int64_t blocks = 0, over = 0, overTwice = 0, offline = 0, bypassed = 0;
    int smallest = INT_MAX, largest = 0;
    double loadSum = 0.0, longestGapMs = 0.0;
    std::array<int, 2002> load {};  // half a percent a bin; the last: beyond 1000 %
    std::int64_t restarts = 0, built = 0, lateNotes = 0, notesOn = 0, notesOff = 0, fillsHere = 0, slowWaits = 0, takenBack = 0, framesAtOnce = 0,
                 framesAheadHere = 0, framesAgain = 0, grainsHeld = 0, grainsMoved = 0, paramChanges = 0;
    int mostFramesAtOnce = 0, mostVoices = 0;
    // (2026-11-18) the grains' work: samples recorded with an instrument; grain-samples and by the way they were
    // rendered; the most sounding at a time over a block (of 32 samples or more), the most in the pools
    std::int64_t samples = 0, grainSamples = 0, crushedSamples = 0, matrixSamples = 0, steppedSamples = 0, bentSamples = 0;
    double mostAtOnce = 0.0;
    int mostGrains = 0;
    // ... the work ceiling: blocks in which it left grains out, how many (at its hard limit), the lowest chance kept
    std::int64_t ceilingBlocks = 0, grainsLeftOut = 0, grainsAtLimit = 0;
    float lowestKeep = 1.0f;
    float peak = 0.0f;
    std::array<double, partCount> all {}, late {};
    std::array<Block, 10> worst {};  // the longest against their length, the longest first
    std::array<double, 10> worstLoad {};
    int worstCount = 0;
    std::vector<int> changesOf;  // per parameter
    juce::Time began;
};

TestRecorder::TestRecorder() : juce::Thread ("GSS test log") {}

TestRecorder::~TestRecorder()
{
    stop();
}

juce::File TestRecorder::folder() const
{
    const juce::ScopedLock lock (folderLock);
    return runFolder;
}

double TestRecorder::seconds() const noexcept
{
    return static_cast<double> (recorded.load (std::memory_order_relaxed)) / rate;
}

double TestRecorder::wallSeconds() const noexcept
{
    return on() ? 0.001 * (juce::Time::getMillisecondCounterHiRes() - beganMs) : 0.0;
}

bool TestRecorder::start (const juce::File& base, const juce::String& info, const juce::String& notes, const juce::XmlElement* state,
                          const juce::Array<juce::AudioProcessorParameter*>& parameters, double sampleRate)
{
    if (on() || isThreadRunning())
        return false;
    const juce::Time now = juce::Time::getCurrentTime();
    // (a few random digits after the time: another instance, in this host or another, starting in the same second)
    const juce::String stamp = now.formatted ("%Y-%m-%d_%H-%M-%S");
    juce::File run;
    for (int n = 0; n < 100 && (n == 0 || run.exists()); ++n)
        run = base.getChildFile (stamp + "_" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt (0x10000)).paddedLeft ('0', 4));
    if (run.exists() || ! run.createDirectory())
        return false;

    juce::String text = info;
    if (notes.trim().isNotEmpty())
        text << "\n" << zh ("备注（开始时）：") << "\n" << notes.trim() << "\n";
    bool ok = writeText (run.getChildFile ("info.txt"), text);
    if (state != nullptr)
        ok = state->writeTo (run.getChildFile ("state.xml")) && ok;
    ids.clear();
    names.clear();
    juce::String table = "index,id,name\n";
    for (int i = 0; i < parameters.size(); ++i)
    {
        juce::String id = juce::String (i);
        if (const auto* withId = dynamic_cast<const juce::AudioProcessorParameterWithID*> (parameters[i]))
            id = withId->paramID;
        ids.add (id);
        names.add (parameters[i]->getName (64));
        table << i << "," << quoted (id) << "," << quoted (names[i]) << "\n";
    }
    ok = writeText (run.getChildFile ("parameters.csv"), table) && ok;
    blockFile = run.getChildFile ("blocks.csv").createOutputStream();
    eventFile = run.getChildFile ("events.csv").createOutputStream();
    if (! ok || blockFile == nullptr || eventFile == nullptr || ! blockFile->openedOk() || ! eventFile->openedOk())
    {
        blockFile.reset();
        eventFile.reset();
        return false;
    }
    *blockFile << "time_s,sample,count,ms,load_pct,gap_ms,offline,bypassed,voices,notes_on,notes_off,param_changes,restarts,built,late_notes,fills,"
                  "fills_here,slow_waits,taken_back,changes,frames_at_once,frames_ahead_here,frames_again,tile_work_here,grains_held,grains_moved,"
                  "set_ms,render_ms,live_ms,change_ms,restart_ms,voices_ms,grain_ms,fill_ms,ahead_ms,tile_now_ms,fading_ms,wait_ms,tile_plan_ms,room_ms,"
                  "shape,position_pct,speed,spray_s,snap_pct,peak,grains,grain_samples,crushed_samples,matrix_samples,stepped_samples,bent_samples,grains_left_out,grains_at_limit,keep_pct\r\n";
    *eventFile << "time_s,sample,kind,id,value,text\r\n";

    rate = sampleRate > 0.0 ? sampleRate : 48000.0;
    startNotes = notes.trim();
    totals = std::make_unique<Totals>();
    totals->changesOf.assign (static_cast<std::size_t> (parameters.size()), 0);
    totals->began = now;
    watched.assign (parameters.begin(), parameters.end());
    lastValues.resize (watched.size());
    for (std::size_t i = 0; i < watched.size(); ++i)
        lastValues[i] = watched[i]->getValue();
    blocks.assign (static_cast<std::size_t> (blockFifo.getTotalSize()), Block {});
    events.assign (static_cast<std::size_t> (eventFifo.getTotalSize()), Event {});
    blockFifo.reset();
    eventFifo.reset();
    samples = 0;
    lastStart = 0;
    blockBytes = eventBytes = 0;
    written.store (0);
    beganMs = juce::Time::getMillisecondCounterHiRes();
    recorded.store (0);
    droppedBlocks.store (0);
    droppedEvents.store (0);
    {
        const juce::ScopedLock lock (folderLock);
        runFolder = run;
    }
    startThread (juce::Thread::Priority::low);
    recording.store (true, std::memory_order_release);
    return true;
}

void TestRecorder::stop (const juce::String& notes)
{
    if (! recording.exchange (false))
        return;
    for (int spins = 0; inBlock.load(); ++spins)  // (a block being noted: a moment; a long one, an offline render waiting: asleep meanwhile)
    {
        if (spins < 200)
            std::this_thread::yield();
        else
            juce::Thread::sleep (1);
    }
    signalThreadShouldExit();
    notify();
    waitForThreadToExit (-1);  // (it ends once the queues are written out)
    if (blockFile != nullptr)
        blockFile->flush();
    if (eventFile != nullptr)
        eventFile->flush();
    blockFile.reset();
    eventFile.reset();
    writeSummary (notes);
    watched.clear();
    blocks = {};
    events = {};
}

bool TestRecorder::begin (int count) noexcept
{
    if (! recording.load (std::memory_order_acquire))
        return false;
    inBlock.store (true);
    if (! recording.load())  // (stopped meanwhile: stop() waits for inBlock)
    {
        inBlock.store (false);
        return false;
    }
    current = {};
    current.sample = samples;
    current.count = count;
    for (std::size_t i = 0; i < watched.size(); ++i)
    {
        const float value = watched[i]->getValue();
        if (value != lastValues[i])
        {
            lastValues[i] = value;
            ++current.paramChanges;
            event (Kind::parameter, static_cast<int> (i), value);
        }
    }
    // (the block's time from here: the look at the parameters is the recorder's, not the plug-in's)
    const std::int64_t now = juce::Time::getHighResolutionTicks();
    current.gapMs = lastStart != 0 ? static_cast<float> (msOf (now - lastStart)) : 0.0f;
    lastStart = started = now;
    setAt = endAt = 0;
    return true;
}

void TestRecorder::event (Kind kind, int index, float value, int offset) noexcept
{
    int start1, size1, start2, size2;
    eventFifo.prepareToWrite (1, start1, size1, start2, size2);
    if (size1 + size2 < 1)
    {
        droppedEvents.fetch_add (1, std::memory_order_relaxed);
        return;
    }
    events[static_cast<std::size_t> (size1 > 0 ? start1 : start2)] = { samples + offset, kind, index, value };
    eventFifo.finishedWrite (1);
}

void TestRecorder::markSet() noexcept
{
    setAt = juce::Time::getHighResolutionTicks();
}

void TestRecorder::markEnd() noexcept
{
    endAt = juce::Time::getHighResolutionTicks();
}

void TestRecorder::end() noexcept
{
    const std::int64_t now = endAt != 0 ? endAt : juce::Time::getHighResolutionTicks();
    current.ms = static_cast<float> (msOf (now - started));
    current.setMs = setAt != 0 ? static_cast<float> (msOf (setAt - started)) : 0.0f;
    int start1, size1, start2, size2;
    blockFifo.prepareToWrite (1, start1, size1, start2, size2);
    if (size1 + size2 < 1)
        droppedBlocks.fetch_add (1, std::memory_order_relaxed);
    else
    {
        blocks[static_cast<std::size_t> (size1 > 0 ? start1 : start2)] = current;
        blockFifo.finishedWrite (1);
    }
    samples += current.count;
    recorded.store (samples, std::memory_order_relaxed);
    inBlock.store (false);
}

void TestRecorder::run()
{
    int rounds = 0;
    while (! threadShouldExit())
    {
        drain();
        if (++rounds % 25 == 0 && blockFile != nullptr && eventFile != nullptr)  // (about once a second: on disk if the host goes down)
        {
            blockFile->flush();
            eventFile->flush();
        }
        wait (40);
    }
    drain();
}

void TestRecorder::drain()
{
    for (;;)
    {
        int start1, size1, start2, size2;
        eventFifo.prepareToRead (eventFifo.getNumReady(), start1, size1, start2, size2);
        if (size1 + size2 == 0)
            break;
        for (int i = 0; i < size1; ++i)
            writeEvent (events[static_cast<std::size_t> (start1 + i)]);
        for (int i = 0; i < size2; ++i)
            writeEvent (events[static_cast<std::size_t> (start2 + i)]);
        eventFifo.finishedRead (size1 + size2);
    }
    for (;;)
    {
        int start1, size1, start2, size2;
        blockFifo.prepareToRead (blockFifo.getNumReady(), start1, size1, start2, size2);
        if (size1 + size2 == 0)
            break;
        for (int i = 0; i < size1; ++i)
            writeBlock (blocks[static_cast<std::size_t> (start1 + i)]);
        for (int i = 0; i < size2; ++i)
            writeBlock (blocks[static_cast<std::size_t> (start2 + i)]);
        blockFifo.finishedRead (size1 + size2);
    }
}

void TestRecorder::writeEvent (const Event& e)
{
    if (eventFile == nullptr)
        return;
    const char* kinds[] = { "param", "note_on", "note_off", "built" };
    const int kind = std::clamp (static_cast<int> (e.kind), 0, 3);
    juce::String line;
    line << juce::String (static_cast<double> (e.sample) / rate, 4) << "," << juce::String (e.sample) << "," << kinds[kind] << ",";
    if (e.kind == Kind::parameter && e.index >= 0 && e.index < ids.size())
    {
        // (the text the parameter gives for the value: a conversion alone, the value passed in)
        const auto i = static_cast<std::size_t> (e.index);
        line << quoted (ids[e.index]) << "," << juce::String (e.value, 5) << ","
             << quoted (i < watched.size() ? watched[i]->getText (e.value, 32) : juce::String());
        if (totals != nullptr && i < totals->changesOf.size())
            ++totals->changesOf[i];
    }
    else
        line << e.index << "," << juce::String (e.value, 3) << ",";
    line << "\r\n";
    if (eventBytes > maxFileBytes)
    {
        droppedEvents.fetch_add (1, std::memory_order_relaxed);
        return;
    }
    eventFile->write (line.toRawUTF8(), line.getNumBytesAsUTF8());
    eventBytes += static_cast<std::int64_t> (line.getNumBytesAsUTF8());
    written.store (blockBytes + eventBytes, std::memory_order_relaxed);
}

void TestRecorder::writeBlock (const Block& b)
{
    const double length = 1000.0 * b.count / rate;  // ms
    const double load = length > 0.0 ? 100.0 * b.ms / length : 0.0;
    if (blockFile != nullptr && blockBytes > maxFileBytes)
        droppedBlocks.fetch_add (1, std::memory_order_relaxed);
    else if (blockFile != nullptr)
    {
        // (juce::String's numbers: the same in every locale, where printf's follow the host's)
        juce::String line;
        line.preallocateBytes (640);
        const auto real = [&line] (double v, int decimals) { line << juce::String (v, decimals) << ","; };
        const auto whole = [&line] (juce::int64 v) { line << v << ","; };
        real (static_cast<double> (b.sample) / rate, 4);
        whole (b.sample);
        whole (b.count);
        real (b.ms, 4);
        real (load, 2);
        real (b.gapMs, 3);
        for (const juce::int64 v : { static_cast<juce::int64> (b.offline), static_cast<juce::int64> (b.bypassed), static_cast<juce::int64> (b.voices),
                                     static_cast<juce::int64> (b.notesOn), static_cast<juce::int64> (b.notesOff), static_cast<juce::int64> (b.paramChanges),
                                     static_cast<juce::int64> (b.restarts), static_cast<juce::int64> (b.built), static_cast<juce::int64> (b.lateNotes),
                                     static_cast<juce::int64> (b.fills), static_cast<juce::int64> (b.fillsHere), static_cast<juce::int64> (b.slowWaits),
                                     static_cast<juce::int64> (b.takenBack), static_cast<juce::int64> (b.changes), static_cast<juce::int64> (b.framesAtOnce),
                                     static_cast<juce::int64> (b.framesAheadHere), static_cast<juce::int64> (b.framesAgain) })
            whole (v);
        real (b.tileWorkHere, 3);
        whole (b.grainsHeld);
        whole (b.grainsMoved);
        for (const float v : { b.setMs, b.renderMs, b.liveMs, b.changeMs, b.restartMs, b.voicesMs, b.grainMs, b.fillMs, b.aheadMs, b.tileNowMs, b.fadingMs,
                               b.waitMs, b.tilePlanMs, b.roomMs, b.shape })
            real (v, 4);
        real (b.position, 3);
        real (b.speed, 4);
        real (b.spray, 4);
        real (b.snap, 2);
        real (b.peak, 5);
        for (const std::int32_t v : { b.grains, b.grainSamples, b.crushedSamples, b.matrixSamples, b.steppedSamples, b.bentSamples, b.grainsLeftOut,
                                      b.grainsAtLimit })
            whole (v);
        line << juce::String (100.0 * static_cast<double> (b.grainKeep), 1) << "\r\n";
        blockFile->write (line.toRawUTF8(), line.getNumBytesAsUTF8());
        blockBytes += static_cast<std::int64_t> (line.getNumBytesAsUTF8());
        written.store (blockBytes + eventBytes, std::memory_order_relaxed);
    }
    if (totals == nullptr)
        return;
    Totals& t = *totals;
    ++t.blocks;
    t.smallest = std::min (t.smallest, static_cast<int> (b.count));
    t.largest = std::max (t.largest, static_cast<int> (b.count));
    t.offline += b.offline ? 1 : 0;
    t.bypassed += b.bypassed ? 1 : 0;
    t.loadSum += load;
    ++t.load[static_cast<std::size_t> (std::clamp (static_cast<int> (load * 2.0), 0, static_cast<int> (t.load.size()) - 1))];
    t.over += load > 100.0 ? 1 : 0;
    t.overTwice += load > 200.0 ? 1 : 0;
    t.longestGapMs = std::max (t.longestGapMs, static_cast<double> (b.gapMs));
    t.restarts += b.restarts;
    t.built += b.built ? 1 : 0;
    t.lateNotes += b.lateNotes;
    t.notesOn += b.notesOn;
    t.notesOff += b.notesOff;
    t.fillsHere += b.fillsHere;
    t.slowWaits += b.slowWaits;
    t.takenBack += b.takenBack ? 1 : 0;
    t.framesAtOnce += b.framesAtOnce;
    t.framesAheadHere += b.framesAheadHere;
    t.framesAgain += b.framesAgain;
    t.grainsHeld += b.grainsHeld;
    t.grainsMoved += b.grainsMoved;
    t.samples += b.count;
    t.grainSamples += b.grainSamples;
    t.crushedSamples += b.crushedSamples;
    t.matrixSamples += b.matrixSamples;
    t.steppedSamples += b.steppedSamples;
    t.bentSamples += b.bentSamples;
    if (b.count >= 32)
        t.mostAtOnce = std::max (t.mostAtOnce, static_cast<double> (b.grainSamples) / b.count);
    t.mostGrains = std::max (t.mostGrains, static_cast<int> (b.grains));
    t.ceilingBlocks += b.grainsLeftOut > 0 ? 1 : 0;
    t.grainsLeftOut += b.grainsLeftOut;
    t.grainsAtLimit += b.grainsAtLimit;
    t.lowestKeep = std::min (t.lowestKeep, b.grainKeep);
    t.paramChanges += b.paramChanges;
    t.mostFramesAtOnce = std::max (t.mostFramesAtOnce, static_cast<int> (b.framesAtOnce));
    t.mostVoices = std::max (t.mostVoices, static_cast<int> (b.voices));
    t.peak = std::isfinite (b.peak) ? std::max (t.peak, b.peak) : t.peak;
    const auto parts = partsOf (b);
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        t.all[i] += parts[i];
        t.late[i] += load > 100.0 ? parts[i] : 0.0;
    }
    // Among the ten longest against their length?
    int at = t.worstCount;
    while (at > 0 && load > t.worstLoad[static_cast<std::size_t> (at - 1)])
        --at;
    if (at < static_cast<int> (t.worst.size()))
    {
        const int last = std::min (t.worstCount, static_cast<int> (t.worst.size()) - 1);
        for (int i = last; i > at; --i)
        {
            t.worst[static_cast<std::size_t> (i)] = t.worst[static_cast<std::size_t> (i - 1)];
            t.worstLoad[static_cast<std::size_t> (i)] = t.worstLoad[static_cast<std::size_t> (i - 1)];
        }
        t.worst[static_cast<std::size_t> (at)] = b;
        t.worstLoad[static_cast<std::size_t> (at)] = load;
        t.worstCount = std::min (t.worstCount + 1, static_cast<int> (t.worst.size()));
    }
}

void TestRecorder::writeSummary (const juce::String& notes)
{
    if (totals == nullptr)
        return;
    const Totals& t = *totals;
    const juce::File run = folder();
    const double seconds = static_cast<double> (recorded.load()) / rate;
    const auto count = static_cast<double> (std::max<std::int64_t> (1, t.blocks));
    const auto percentile = [&t] (double share) {
        std::int64_t seen = 0;
        for (std::size_t i = 0; i < t.load.size(); ++i)
        {
            seen += t.load[i];
            if (static_cast<double> (seen) >= share * static_cast<double> (t.blocks))
                return 0.5 * static_cast<double> (i + 1);
        }
        return 1000.0;
    };
    const auto num = [] (double v, int decimals) { return juce::String (v, decimals); };
    juce::String s;
    s << zh ("Tyndall 测试记录摘要") << "\n";
    s << zh ("文件夹：") << run.getFullPathName() << "\n";
    s << zh ("开始：") << t.began.formatted ("%Y-%m-%d %H:%M:%S") << zh ("，录了 ") << num (seconds, 1) << zh (" 秒，") << juce::String (t.blocks)
      << zh (" 块（每块 ");
    if (t.blocks > 0)
        s << (t.smallest == t.largest ? juce::String (t.largest) : juce::String (t.smallest) + "–" + juce::String (t.largest));
    else
        s << "0";
    s << zh (" 个采样，采样率 ") << num (rate, 0) << zh ("）") << "\n";
    if (startNotes.isNotEmpty())
        s << "\n" << zh ("备注（开始时）：") << "\n" << startNotes << "\n";
    if (notes.trim().isNotEmpty() && notes.trim() != startNotes)
        s << "\n" << zh ("备注（结束时）：") << "\n" << notes.trim() << "\n";

    s << "\n" << zh ("一、有没有超时") << "\n";
    if (t.blocks == 0)
        s << zh ("  没有录到任何一块（宿主没有在跑音频，或者插件没准备好）。") << "\n";
    else
    {
        s << zh ("  用时超过自己时长的块：") << juce::String (t.over) << zh (" 个（") << num (100.0 * static_cast<double> (t.over) / count, 2)
          << zh (" %）；超过两倍的：") << juce::String (t.overTwice) << zh (" 个") << "\n";
        s << zh ("  负载（一块的用时 ÷ 一块的时长）：平均 ") << num (t.loadSum / count, 1) << zh (" %，中位 ") << num (percentile (0.5), 1)
          << zh (" %，99 % 的块不超过 ") << num (percentile (0.99), 1) << zh (" %，最长的一块 ") << num (t.worstLoad[0], 1) << zh (" %（第 ")
          << num (static_cast<double> (t.worst[0].sample) / rate, 2) << zh (" 秒）") << "\n";
        s << zh ("  宿主两次调用之间最长隔了 ") << num (t.longestGapMs, 1) << zh (" 毫秒（一块的时长是 ")
          << num (1000.0 * t.largest / rate, 1) << zh (" 毫秒；隔得比这长很多，说明宿主那一下没按时来取声音）") << "\n";
        if (t.offline > 0)
            s << zh ("  其中 ") << juce::String (t.offline) << zh (" 块是离线渲染（导出）：离线时插件会等，用时长不算卡。") << "\n";
        if (t.bypassed > 0)
            s << zh ("  其中 ") << juce::String (t.bypassed) << zh (" 块插件被旁通。") << "\n";
        s << zh ("  输出峰值：") << num (juce::Decibels::gainToDecibels (static_cast<double> (t.peak), -120.0), 1) << " dBFS\n";

        s << "\n" << zh ("二、引擎做了什么") << "\n";
        s << zh ("  音符：按下 ") << juce::String (t.notesOn) << zh (" 次，松开 ") << juce::String (t.notesOff) << zh (" 次；同时最多 ")
          << juce::String (t.mostVoices) << zh (" 个声部") << "\n";
        s << zh ("  音符被重起（换新声部交叉淡化）：") << juce::String (t.restarts) << zh (" 次，平均每秒 ")
          << num (seconds > 0.0 ? static_cast<double> (t.restarts) / seconds : 0.0, 2) << zh (" 次") << "\n";
        s << zh ("  乐器被整个重建：") << juce::String (t.built) << zh (" 次") << "\n";
        s << zh ("  晚出声的音符：") << juce::String (t.lateNotes) << zh ("；新声部的帧没有辅助线程接、当场算的：") << juce::String (t.fillsHere) << zh (" 次") << "\n";
        s << zh ("  颗粒等不及、当场补的帧：共 ") << juce::String (t.framesAtOnce) << zh (" 帧，一块里最多 ") << juce::String (t.mostFramesAtOnce) << zh (" 帧") << "\n";
        s << zh ("  为新的 Snap 强度重算的帧：") << juce::String (t.framesAgain) << zh (" 帧") << "\n";
        s << zh ("  提前帧落在音频线程上算的：") << juce::String (t.framesAheadHere) << zh (" 帧；处于\"收回\"状态的块：") << juce::String (t.takenBack)
          << zh (" 个（") << num (100.0 * static_cast<double> (t.takenBack) / count, 1) << zh (" %）；等辅助线程等得久的次数：") << juce::String (t.slowWaits) << "\n";
        s << zh ("  被按住的颗粒：") << juce::String (t.grainsHeld) << zh ("；被挪动的颗粒：") << juce::String (t.grainsMoved) << "\n";
        {
            const auto all = static_cast<double> (std::max<std::int64_t> (1, t.grainSamples));
            s << zh ("  同时在响的颗粒：平均 ") << num (static_cast<double> (t.grainSamples) / static_cast<double> (std::max<std::int64_t> (1, t.samples)), 1)
              << zh (" 粒，最多的一块 ") << num (t.mostAtOnce, 1) << zh (" 粒；颗粒池里最多 ") << juce::String (t.mostGrains) << zh (" 粒") << "\n";
            s << zh ("    其中：降采（逐个采样算）") << num (100.0 * static_cast<double> (t.crushedSamples) / all, 1) << zh (" %，摆位（过矩阵）")
              << num (100.0 * static_cast<double> (t.matrixSamples) / all, 1) << zh (" %，分步（移动、被拉、拉链）")
              << num (100.0 * static_cast<double> (t.steppedSamples) / all, 1) << zh (" %，读取弯折（多普勒、井、拉链）")
              << num (100.0 * static_cast<double> (t.bentSamples) / all, 1) << " %\n";
            s << zh ("  颗粒上限：") << (t.grainsLeftOut > 0 ? zh ("起作用的块 ") + juce::String (t.ceilingBlocks) + zh (" 个（")
                                                                + num (100.0 * static_cast<double> (t.ceilingBlocks) / count, 1) + zh (" %），少发 ")
                                                                + juce::String (t.grainsLeftOut) + zh (" 粒（其中硬上限 ") + juce::String (t.grainsAtLimit)
                                                                + zh (" 粒），保留比例最低 ") + num (100.0 * static_cast<double> (t.lowestKeep), 1) + " %"
                                                          : zh ("没有起作用"))
              << "\n";
        }
        s << zh ("  参数变化：共 ") << juce::String (t.paramChanges) << zh (" 次，平均每秒 ")
          << num (seconds > 0.0 ? static_cast<double> (t.paramChanges) / seconds : 0.0, 1) << zh (" 次") << "\n";

        const auto late = static_cast<double> (std::max<std::int64_t> (1, t.over));
        const auto row = [&] (const char* name, Part p) {
            s << zh (name) << num (t.all[static_cast<std::size_t> (p)] / count, 3) << zh ("（") << (t.over > 0 ? num (t.late[static_cast<std::size_t> (p)] / late, 3) : juce::String ("-"))
              << zh ("）") << "\n";
        };
        s << "\n" << zh ("三、时间花在哪（每块平均毫秒；括号里只算超时的块。下一层包含在上一层里）") << "\n";
        row ("  整块：", whole);
        row ("    进引擎之前（读参数、调制）：", setting);
        row ("    引擎：", render);
        row ("      跟随控件：", live);
        row ("        连续变化：", change);
        row ("        重起的新声部：", restart);
        row ("      声部：", voices);
        row ("        颗粒：", grain);
        row ("        当场补的帧：", fill);
        row ("        提前帧在这里算：", ahead);
        row ("        频谱块当场算：", tileNow);
        row ("        淡出中的旧声部：", fading);
        row ("        等辅助线程：", waits);
        row ("      频谱块提前帧：", tilePlan);
        row ("      房间：", room);

        s << "\n" << zh ("四、变得最多的参数（前 20 个；全部在 events.csv 里）") << "\n";
        std::vector<int> order (t.changesOf.size());
        for (std::size_t i = 0; i < order.size(); ++i)
            order[i] = static_cast<int> (i);
        std::stable_sort (order.begin(), order.end(), [&t] (int a, int b) { return t.changesOf[static_cast<std::size_t> (a)] > t.changesOf[static_cast<std::size_t> (b)]; });
        int listed = 0, moving = 0;
        for (const int i : order)
            moving += t.changesOf[static_cast<std::size_t> (i)] > 0 ? 1 : 0;
        for (const int i : order)
        {
            const int changes = t.changesOf[static_cast<std::size_t> (i)];
            if (changes <= 0 || listed >= 20)
                break;
            s << "  " << ids[i] << zh ("（") << names[i] << zh ("）：") << changes << zh (" 次") << "\n";
            ++listed;
        }
        s << (moving == 0 ? zh ("  没有参数变过。") : zh ("  一共有 ") + juce::String (moving) + zh (" 个参数变过。")) << "\n";

        s << "\n" << zh ("五、最长的 ") << juce::String (t.worstCount) << zh (" 块（按用时 ÷ 时长排）") << "\n";
        for (int k = 0; k < t.worstCount; ++k)
        {
            const Block& b = t.worst[static_cast<std::size_t> (k)];
            s << zh ("  第 ") << num (static_cast<double> (b.sample) / rate, 3) << zh (" 秒：") << num (b.ms, 2) << zh (" 毫秒（")
              << num (t.worstLoad[static_cast<std::size_t> (k)], 1) << zh (" %）；引擎 ") << num (b.renderMs, 2) << zh ("，颗粒 ") << num (b.grainMs, 2)
              << zh ("，当场补帧 ") << num (b.fillMs, 2) << zh ("（") << b.framesAtOnce << zh (" 帧），提前帧 ") << num (b.aheadMs, 2) << zh ("，频谱块 ")
              << num (b.tileNowMs + b.tilePlanMs, 2) << zh ("，控件 ") << num (b.liveMs, 2) << zh ("；重起 ") << b.restarts << zh ("，声部 ") << b.voices
              << zh ("，这一块里变了 ") << b.paramChanges << zh (" 个参数") << (b.built ? zh ("，乐器重建") : juce::String()) << "\n";
        }
    }
    const int lostBlocks = droppedBlocks.load(), lostEvents = droppedEvents.load();
    s << "\n" << zh ("六、记录本身") << "\n";
    if (lostBlocks == 0 && lostEvents == 0)
        s << zh ("  没有丢记录。") << "\n";
    else
        s << zh ("  写文件跟不上、或者文件到了大小上限，丢了 ") << lostBlocks << zh (" 块、") << lostEvents << zh (" 条事件的记录（上面的数字里没有它们）。") << "\n";
    s << zh ("  每一块的数据在 blocks.csv，每一次参数变化和音符在 events.csv，开始时的参数在 state.xml。") << "\n";
    writeText (run.getChildFile ("summary.txt"), s);
}
