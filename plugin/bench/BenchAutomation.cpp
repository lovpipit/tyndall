// Random automation on a held note, measured through the processor itself (2026-11-11; the user:
// with everything turned up and many parameters automated at random the host's meter jumps and
// the sound stutters, while the system's CPU monitor hardly moves).
//
// What a host does is done here: one long note is held, blocks are asked for at real-time pace
// on a raised thread, and before a block the automated parameters get their new values (as a
// plug-in wrapper applies a block's automation before it calls processBlock). Measured per
// scenario: the time a block took against its length (mean, 99th percentile, the longest, how
// many took longer than the block lasts: those are dropouts for certain), how far behind real
// time the blocks fell, the note's restarts (Instrument::Stats), instruments built anew, slow
// waits for the helpers' frames, and the output's level (a note that went silent shows).
//
// It lives in the plug-in's test program (the processor's sources are compiled there already;
// one run at a time: the runs share the tests' analysis cache, and the machine):
//   gss_plugin_tests --automation <sample> <results prefix> <phase> [block size, 256]
//                    [without=part,part] [slice=k/n] [from=prefix]
// phases (each writes <prefix>_<phase>.md and .csv, never over a file that is there):
//   list       the automatable parameters and their groups (no measurement)
//   base       nothing moving: the defaults, everything switched on, by shape; no note held
//   parts      nothing moving: each part of "everything on" alone, and everything but it
//   pairs      nothing moving: the prism with one other part; the three heavy parts in and out
//   each       every group of parameters alone (a layer's sixteen together), new random values 8
//              times a second, at shape 0.5 (both engines sounding)
//   again      the groups `each` found costly: at shapes 0.3 and 0.8, and moving a little every block
//   all        the groups together: the ones that start the note again, the others, both; by shape,
//              by how often they change (reads the files `each` and `again` wrote)
//   snapshots  random values given once and held: what random settings cost with nothing moving
//   split      the groups that do not start the note again, in four sets by what they act on:
//              each set moving alone, and the others without it
// without=prism,crush   the moving phases play on "everything on" less these parts (everything on
//                       is over real time by itself here: `parts`); the names are partNames below
// slice=2/3             `each` or `again` in thirds, a run under ten minutes (its files end _2)
// from=<prefix>         `again`, `all`, `snapshots`, `split` sort the groups by another run's files

#include "plugin/PluginProcessor.h"
#include "plugin/ThreadPriority.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

int runAutomationBench (int argc, char** argv);

namespace
{
using Clock = std::chrono::steady_clock;
constexpr double rate = 48000.0;
constexpr int layerCount = 8;
constexpr int chord[] { 57, 61, 64, 69 };

double secondsOf (Clock::duration d) { return std::chrono::duration<double> (d).count(); }

struct Param
{
    juce::RangedAudioParameter* p = nullptr;
    juce::String id, group;
    int number = 0;  // the layer's, pane's, LFO's ... in its id (0: none)
};

// "layer3Pan" is of the group "layer*Pan" (number 3): the same control on every layer, pane, LFO.
juce::String groupOf (const juce::String& id, int& number)
{
    number = 0;
    for (const char* prefix : { "layer", "glass", "lfo", "env", "macro", "mod" })
    {
        const int from = static_cast<int> (std::strlen (prefix));
        if (! id.startsWith (prefix))
            continue;
        int to = from;
        while (to < id.length() && juce::CharacterFunctions::isDigit (id[to]))
            ++to;
        if (to > from)
        {
            number = id.substring (from, to).getIntValue();
            return juce::String (prefix) + "*" + id.substring (to);
        }
    }
    return id;
}

// "Everything switched on" (the base the scenarios move from), in parts that can be left out one
// by one, in the parameters' own units; the rest at their defaults. Every layer's effects,
// glitches and Doppler on at full, its cloud orbiting, the room's four kinds of objects on at
// full, twice the default density.
enum Part { density, place, motion, doppler, stretch, strip, excite, disperse, prism, ratchet, crush, zip, jump, well, fog, strings, glass, partCount };
constexpr const char* partNames[partCount] { "density 4", "place", "motion", "doppler", "stretch", "strip", "excite", "disperse", "prism",
                                             "ratchet", "crush", "zip", "jump", "well", "fog", "strings", "glass" };
constexpr std::uint32_t allParts = (1u << partCount) - 1u;
struct BaseValue
{
    Part part;
    const char* group;
    float value;
};
constexpr BaseValue fullBase[] {
    { density, "density", 4.0f },
    { place, "layer*Distance", 40.0f }, { place, "layer*Spread", 60.0f },  // (and the pans: baseOf)
    { motion, "layer*Motion", 1.0f }, { motion, "layer*MotionAmount", 100.0f },
    { doppler, "layer*Doppler", 1.0f },
    { stretch, "layer*StretchOn", 1.0f }, { stretch, "layer*Stretch", 100.0f },
    { strip, "layer*StripOn", 1.0f }, { strip, "layer*StripAmount", 100.0f },
    { excite, "layer*ExciteOn", 1.0f }, { excite, "layer*Excite", 100.0f },
    { disperse, "layer*DisperseOn", 1.0f }, { disperse, "layer*Disperse", 300.0f },
    { prism, "layer*PrismOn", 1.0f }, { prism, "layer*Prism", 5.0f }, { prism, "layer*PrismWidth", 100.0f }, { prism, "layer*PrismAmount", 100.0f },
    { ratchet, "layer*RatchetOn", 1.0f }, { ratchet, "layer*Ratchet", 100.0f },
    { crush, "layer*CrushOn", 1.0f }, { crush, "layer*Crush", 100.0f },
    { zip, "layer*ZipOn", 1.0f }, { zip, "layer*Zip", 100.0f },
    { jump, "layer*JumpOn", 1.0f }, { jump, "layer*Jump", 100.0f },
    { well, "wellOn", 1.0f }, { well, "wellAmount", 100.0f },
    { fog, "fogOn", 1.0f }, { fog, "fogAmount", 100.0f }, { fog, "fogTail", 100.0f },
    { strings, "stringsOn", 1.0f }, { strings, "stringsAmount", 100.0f }, { strings, "stringsDecay", 100.0f },
    { glass, "glass*On", 1.0f }, { glass, "glass*Amount", 100.0f },
};

// The base the automation moves from: everything switched on, less the parts named in the
// argument `without=` (the whole of it is more than one core plays: the phase `parts`).
std::uint32_t playParts = allParts;
juce::String playBase = "all on";

enum class Motion { still, steps, walk };

struct Scenario
{
    juce::String name;
    std::vector<int> members;  // of Bench::params
    Motion motion = Motion::still;
    double hz = 8.0;           // steps: new values this often (0: every block)
    bool together = true;      // steps: every member at the same instants (false: each at its own)
    bool held = false;         // still: the members given random values once, before the note
    std::uint32_t parts = playParts;  // of the base switched on (0: the defaults)
    juce::String base = playBase;
    float shape = 0.5f;
    int notes = 1;             // held (0: none)
    double seconds = 3.0;
};

// Where a block's time went (ms, and counts): the first two by this program's clock, the rest
// the engine's own counters (Instrument::Stats: what each one covers is said there).
enum Spent : std::size_t
{
    blockMs, setMs, renderMs, voicesMs, fadingMs, liveMs, changeMs, changeWaitMs, restartMs, readyMs, helpMs,
    fillMs, aheadMs, waitMs, grainMs, tilePlanMs, tileNowMs, roomMs,
    fillFrames, aheadFrames, changes, fillsHere, tileFramesHere, tileFramesNoRoom, takenBack, spentCount  // (from fillFrames on: counts)
};
constexpr const char* whereNames[spentCount] { "blockMs", "setMs", "renderMs", "voicesMs", "fadingMs", "liveMs", "changeMs", "changeWaitMs", "restartMs",
                                              "readyMs", "helpMs", "fillMs", "aheadMs", "waitMs", "grainMs", "tilePlanMs", "tileNowMs", "roomMs",
                                              "fillFrames", "aheadFrames", "changes", "fillsHere", "tileFramesHere", "tileFramesNoRoom", "takenBack" };
using Where = std::array<double, spentCount>;

// ... as shares that do not overlap (ms): each is the engine's counter less the ones counted
// within it (what is left over clamped at 0). The waits for the helpers' frames are no share:
// a wait is within whatever it was taken in (a change, a restart, the voices, the tiles).
enum Share : std::size_t
{
    shSet, shOutside, shRestart, shChange, shFill, shAhead, shReady, shGrain, shTiles, shVoicesRest, shHelp, shRoom, shEngineRest, shareCount
};
constexpr const char* shareNames[shareCount] { "setting", "outside the engine", "restarts' voices", "changes", "frames at once", "frames ahead here",
                                               "new fills", "grains", "tiles' frames here", "voices' rest", "help", "the room", "engine's rest" };
std::array<double, shareCount> sharesOf (const Where& w)
{
    const auto left = [] (double v) { return std::max (0.0, v); };
    std::array<double, shareCount> s {};
    s[shSet] = w[setMs];
    s[shOutside] = left (w[blockMs] - w[setMs] - w[renderMs]);
    s[shRestart] = w[restartMs];
    s[shChange] = w[changeMs];
    s[shFill] = w[fillMs];
    s[shAhead] = w[aheadMs];
    s[shReady] = w[readyMs];
    s[shGrain] = w[grainMs];
    s[shTiles] = w[tilePlanMs] + w[tileNowMs];  // (asking the helpers is in it too: next to nothing)
    s[shVoicesRest] = left (w[voicesMs] - w[fillMs] - w[aheadMs] - w[readyMs] - w[grainMs] - w[tileNowMs]);
    s[shHelp] = w[helpMs];
    s[shRoom] = w[roomMs];
    s[shEngineRest] = left (w[renderMs] - w[restartMs] - w[changeMs] - w[voicesMs] - w[helpMs] - w[tilePlanMs] - w[roomMs]);
    return s;
}

struct Row
{
    juce::String name, motion, base;
    float shape = 0.0f;
    int notes = 0, params = 0;
    double seconds = 0.0;
    double meanPct = 0.0, p99Pct = 0.0, maxPct = 0.0;
    int over = 0;              // blocks that took longer than they last
    double behindMs = 0.0;     // the furthest a block started after its time
    double setPct = 0.0;       // of a block's length, setting the parameters (within the mean)
    int restarts = 0;
    int builds = 0;
    int slowWaits = 0;
    double longestWaitMs = 0.0;  // (only when it grew: the engine keeps the longest since it was built)
    int lateNotes = 0;
    int fills = 0, aheadHere = 0, displaced = 0;  // (added after the first `each`: the last columns, absent in its files)
    double rmsDb = -200.0, silentPct = 0.0;
    bool settled = true;
    // Where the time went (added with the engine's counters: the last columns, absent in older
    // files): summed over every block, and over the blocks that took longer than they last.
    Where all {}, late {};
    int mostFrames = 0;       // the most frames at once in one block
    double mostFillMs = 0.0;  // ... and the longest one block spent on them
    int restartsLate = 0;     // restarts in the blocks over
    std::array<int, shareCount> causes {};  // the blocks over, by the share that was their largest
    int big = 0;                               // the blocks that took over twice their length
    std::array<int, shareCount> causesBig {};  // ... by their largest share
    bool beganBack = false;  // the frames ahead still with the audio thread when the scenario began (waited 100 s for them)
    int held = 0;            // grains held at their stream's edge while it catches up (the last column, absent in older files)

    static constexpr int firstColumns = 24, whereColumns = 2 * static_cast<int> (spentCount) + 5 + 2 * static_cast<int> (shareCount);

    static juce::String csvHead()
    {
        juce::String s ("name;motion;shape;notes;base;params;seconds;mean;p99;max;over;behindMs;set;restarts;builds;slowWaits;longestWaitMs;lateNotes;rmsDb;silent;settled;fills;aheadHere;displaced");
        for (const char* set : { "all", "over" })
            for (const char* n : whereNames)
                s << ";" << set << "_" << n;
        s << ";mostFrames;mostFillMs;restartsOver";
        for (const char* n : shareNames)
            s << ";largest_" << juce::String (n).replaceCharacter (' ', '_').removeCharacters ("',");
        s << ";overTwice";
        for (const char* n : shareNames)
            s << ";largestOverTwice_" << juce::String (n).replaceCharacter (' ', '_').removeCharacters ("',");
        s << ";beganTakenBack;held";
        return s;
    }
    juce::String csv() const
    {
        return firstCsv() + ";" + whereCsv() + ";" + juce::String (held);
    }
    juce::String whereCsv() const
    {
        juce::StringArray f;
        for (const Where* w : { &all, &late })
            for (std::size_t i = 0; i < spentCount; ++i)
                f.add (i < fillFrames ? juce::String ((*w)[i], 3) : juce::String (static_cast<juce::int64> ((*w)[i])));
        f.add (juce::String (mostFrames));
        f.add (juce::String (mostFillMs, 3));
        f.add (juce::String (restartsLate));
        for (const int c : causes)
            f.add (juce::String (c));
        f.add (juce::String (big));
        for (const int c : causesBig)
            f.add (juce::String (c));
        f.add (beganBack ? "1" : "0");
        return f.joinIntoString (";");
    }
    juce::String firstCsv() const
    {
        juce::StringArray f { name, motion, juce::String (shape, 2), juce::String (notes), base, juce::String (params),
                              juce::String (seconds, 1), juce::String (meanPct, 2), juce::String (p99Pct, 1), juce::String (maxPct, 1),
                              juce::String (over), juce::String (behindMs, 2), juce::String (setPct, 2), juce::String (restarts),
                              juce::String (builds), juce::String (slowWaits), juce::String (longestWaitMs, 2), juce::String (lateNotes),
                              juce::String (rmsDb, 1), juce::String (silentPct, 1), settled ? "1" : "0", juce::String (fills), juce::String (aheadHere),
                              juce::String (displaced) };
        return f.joinIntoString (";");
    }
    static Row fromCsv (const juce::String& line)
    {
        juce::StringArray f;
        f.addTokens (line, ";", "");
        Row r;
        if (f.size() < 21)
            return r;
        r.name = f[0];
        r.motion = f[1];
        r.shape = f[2].getFloatValue();
        r.notes = f[3].getIntValue();
        r.base = f[4];
        r.params = f[5].getIntValue();
        r.seconds = f[6].getDoubleValue();
        r.meanPct = f[7].getDoubleValue();
        r.p99Pct = f[8].getDoubleValue();
        r.maxPct = f[9].getDoubleValue();
        r.over = f[10].getIntValue();
        r.behindMs = f[11].getDoubleValue();
        r.setPct = f[12].getDoubleValue();
        r.restarts = f[13].getIntValue();
        r.builds = f[14].getIntValue();
        r.slowWaits = f[15].getIntValue();
        r.longestWaitMs = f[16].getDoubleValue();
        r.lateNotes = f[17].getIntValue();
        r.rmsDb = f[18].getDoubleValue();
        r.silentPct = f[19].getDoubleValue();
        r.settled = f[20] == "1";
        if (f.size() >= 24)
        {
            r.fills = f[21].getIntValue();
            r.aheadHere = f[22].getIntValue();
            r.displaced = f[23].getIntValue();
        }
        if (f.size() >= firstColumns + whereColumns)
        {
            int at = firstColumns;
            for (Where* w : { &r.all, &r.late })
                for (std::size_t i = 0; i < spentCount; ++i)
                    (*w)[i] = f[at++].getDoubleValue();
            r.mostFrames = f[at++].getIntValue();
            r.mostFillMs = f[at++].getDoubleValue();
            r.restartsLate = f[at++].getIntValue();
            for (int& c : r.causes)
                c = f[at++].getIntValue();
            r.big = f[at++].getIntValue();
            for (int& c : r.causesBig)
                c = f[at++].getIntValue();
            r.beganBack = f[at++] == "1";
            if (f.size() > at)
                r.held = f[at].getIntValue();
        }
        return r;
    }
    // Where the time went, in % of a block's length: over every block (the shares add up to the
    // mean), or over the blocks that took longer than they last (to their mean).
    static juce::String whereHead (bool overOnly)
    {
        juce::String s, rule;
        s << "| scenario | " << (overOnly ? "blocks over | their mean %" : "blocks | mean %");
        rule << "|---|---:|---:";
        for (const char* n : shareNames)
        {
            s << " | " << n;
            rule << "|---:";
        }
        s << " | within those: fading voices | within those: waits"
          << (overOnly ? " | restarts in them | frames at once, each | most in one block | longest on them ms | tiles' frames here, each"
                       : " | changes / block | frames at once / s | frames ahead here / s | tiles' frames here / s | fills here")
          << " | tiles' frames here for no room | blocks with the frames taken back |\n";
        rule << "|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
        return s + rule;
    }
    juce::String whereLine (bool overOnly, double blockLengthMs) const
    {
        const Where& w = overOnly ? late : all;
        const int count = overOnly ? over : juce::roundToInt (seconds * 1000.0 / blockLengthMs);
        juce::String s;
        s << "| " << name << " | " << count;
        if (count <= 0)
            return s + " | - |\n";
        const double toPct = 100.0 / (static_cast<double> (count) * blockLengthMs);
        s << " | " << juce::String (w[blockMs] * toPct, 1);
        for (const double share : sharesOf (w))
            s << " | " << juce::String (share * toPct, 1);
        s << " | " << juce::String (w[fadingMs] * toPct, 1) << " | " << juce::String (w[waitMs] * toPct, 1) << " | ";
        const auto perSecond = [this] (double n) { return juce::roundToInt (seconds > 0.0 ? n / seconds : 0.0); };
        if (overOnly)
            s << restartsLate << " | " << juce::String (w[fillFrames] / count, 1) << " | " << mostFrames << " | " << juce::String (mostFillMs, 1) << " | "
              << juce::String (w[tileFramesHere] / count, 2);
        else
            s << juce::String (w[changes] / count, 2) << " | " << perSecond (w[fillFrames]) << " | " << perSecond (w[aheadFrames]) << " | "
              << perSecond (w[tileFramesHere]) << " | " << juce::roundToInt (w[fillsHere]);
        s << " | " << juce::roundToInt (w[tileFramesNoRoom]) << " | " << juce::roundToInt (w[takenBack]) << " |\n";
        return s;
    }
    static juce::String causesHead (bool overTwice)
    {
        juce::String s (overTwice ? "| scenario | blocks over twice" : "| scenario | blocks over"), rule ("|---|---:");
        for (const char* n : shareNames)
        {
            s << " | " << n;
            rule << "|---:";
        }
        return s + " |\n" + rule + "|\n";
    }
    juce::String causesLine (bool overTwice) const
    {
        juce::String s;
        s << "| " << name << (beganBack ? " (began with the frames taken back)" : "") << " | " << (overTwice ? big : over);
        for (const int c : overTwice ? causesBig : causes)
            s << " | " << c;
        return s + " |\n";
    }
    static const char* tableHead()
    {
        return "| scenario | parameters | moving | base | shape | notes | mean % | p99 % | max % | blocks over | behind ms | setting % | restarts / s | built anew | slow waits | longest wait ms | level dB | silent % | fills | frames here | grains moved | grains held |\n"
               "|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    }
    juce::String tableLine() const
    {
        juce::String s;
        s << "| " << name << (settled ? "" : " (not settled)") << " | " << params << " | " << motion << " | " << base << " | "
          << juce::String (shape, 1) << " | " << notes << " | " << juce::String (meanPct, 2) << " | " << juce::String (p99Pct, 1) << " | "
          << juce::String (maxPct, 1) << " | " << over << " | " << juce::String (behindMs, 1) << " | " << juce::String (setPct, 2) << " | "
          << juce::String (seconds > 0.0 ? restarts / seconds : 0.0, 1) << " | " << builds << " | " << slowWaits << " | "
          << (longestWaitMs > 0.0 ? juce::String (longestWaitMs, 1) : juce::String ("-")) << " | " << juce::String (rmsDb, 1) << " | "
          << juce::String (silentPct, 1) << " | " << fills << " | " << aheadHere << " | " << displaced << " | " << held << " |\n";
        return s;
    }
};

struct Bench
{
    explicit Bench (int block) : blockSize (block), buffer (2, block) {}

    GssAudioProcessor p;
    const int blockSize;
    juce::AudioBuffer<float> buffer;
    juce::MidiBuffer midi;
    std::vector<Param> params;  // the automatable ones, in the processor's order
    std::mt19937 rng { 20261111u };
    Clock::time_point begin = Clock::now();
    std::int64_t at = 0;        // samples asked for since `begin`
    double behind = 0.0;        // the furthest a block started after its time (seconds), since it was zeroed

    int blocksIn (double seconds) const { return std::max (1, static_cast<int> (seconds * rate) / blockSize); }

    void collect()
    {
        for (auto* q : p.getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (q); r != nullptr && r->isAutomatable())
            {
                Param x;
                x.p = r;
                x.id = r->paramID;
                x.group = groupOf (x.id, x.number);
                params.push_back (x);
            }
    }

    // A value a host could send: on the parameter's own steps.
    static float legal (const Param& x, float v01)
    {
        const auto& range = x.p->getNormalisableRange();
        float v = range.convertTo0to1 (range.snapToLegalValue (range.convertFrom0to1 (std::clamp (v01, 0.0f, 1.0f))));
        if (const int steps = x.p->getNumSteps(); x.p->isDiscrete() && steps > 1)
            v = std::round (v * static_cast<float> (steps - 1)) / static_cast<float> (steps - 1);
        return v;
    }

    static void set (const Param& x, float v01)
    {
        const float v = legal (x, v01);
        if (v != x.p->getValue())
            x.p->setValueNotifyingHost (v);
    }

    float baseOf (const Param& x, std::uint32_t parts, float shape) const
    {
        if (x.id == "shape")
            return x.p->convertTo0to1 (shape);
        if (x.group == "layer*Pan" && (parts & (1u << place)) != 0)
            return x.p->convertTo0to1 (x.number % 2 == 1 ? -60.0f : 60.0f);
        for (const BaseValue& b : fullBase)
            if ((parts & (1u << b.part)) != 0 && x.group == b.group)
                return x.p->convertTo0to1 (b.value);
        return x.p->getDefaultValue();
    }

    void applyBase (std::uint32_t parts, float shape)
    {
        for (const Param& x : params)
            set (x, baseOf (x, parts, shape));
    }

    void anchor()
    {
        begin = Clock::now();
        at = 0;
    }

    void waitUntilDue()
    {
        const auto due = begin + std::chrono::duration_cast<Clock::duration> (std::chrono::duration<double> (static_cast<double> (at) / rate));
        // (Spinning: a sleep of 1 ms comes back up to 15 ms late on Windows' default timer.)
        while (Clock::now() < due)
            std::this_thread::yield();
        behind = std::max (behind, secondsOf (Clock::now() - due));
    }

    // One block at the pace a host asks for them (the MIDI in `midi`, emptied after).
    void block()
    {
        waitUntilDue();
        p.processBlock (buffer, midi);
        midi.clear();
        at += blockSize;
    }

    // Blocks until the instrument playing is the one the settings ask for, and has been for a
    // while (a replaced one has faded, the helpers are ahead again). False: not within two minutes.
    bool settle (double quiet = 0.5)
    {
        const int need = blocksIn (quiet), limit = blocksIn (120.0);
        int good = 0;
        for (int b = 0; b < limit; ++b)
        {
            block();
            good = p.upToDateForTests() ? good + 1 : 0;
            if (good >= need)
                return true;
        }
        return false;
    }

    Row run (const Scenario& s)
    {
        applyBase (s.parts, s.shape);
        Row row;
        row.name = s.name;
        row.shape = s.shape;
        row.notes = s.notes;
        row.base = s.base;
        row.params = static_cast<int> (s.members.size());
        if (s.held)
        {
            std::uniform_real_distribution<float> anywhere (0.0f, 1.0f);
            for (const int m : s.members)
                set (params[static_cast<std::size_t> (m)], anywhere (rng));
        }
        row.motion = s.held                    ? juce::String ("random values, held")
                   : s.motion == Motion::still ? juce::String ("still")
                   : s.motion == Motion::walk  ? juce::String ("a little every block")
                   : (s.hz > 0.0 ? juce::String (s.hz, 0) + " Hz steps" : juce::String ("steps every block")) + (s.together ? "" : ", each at its own time");
        row.settled = settle();
        // The frames ahead taken back to the audio thread after a slow wait (5 to 80 s: the engine's
        // watchWaits) would carry on into this scenario from the one before: waited out first.
        for (int b = 0, limit = blocksIn (100.0); b < limit && p.engineStatsForTests().aheadHereNow; ++b)
            block();
        row.beganBack = p.engineStatsForTests().aheadHereNow;
        // The notes, and a while for their attacks and first fills (not what is measured).
        for (int n = 0; n < s.notes; ++n)
            midi.addEvent (juce::MidiMessage::noteOn (1, chord[n % 4] + 12 * (n / 4), 0.8f), 0);
        for (int b = 0, pre = blocksIn (0.6); b < pre; ++b)
            block();

        const int count = blocksIn (s.seconds);
        const double blockSeconds = blockSize / rate;
        std::vector<double> times;
        times.reserve (static_cast<std::size_t> (count));
        std::uniform_real_distribution<float> uniform (0.0f, 1.0f);
        const double period = std::max (s.hz > 0.0 ? rate / s.hz : 0.0, static_cast<double> (blockSize));  // samples
        std::vector<double> next (s.members.size(), 0.0);
        std::vector<float> value (s.members.size(), 0.0f);
        for (std::size_t i = 0; i < s.members.size(); ++i)
        {
            value[i] = params[static_cast<std::size_t> (s.members[i])].p->getValue();
            if (! s.together)
                next[i] = uniform (rng) * period;
        }
        double setting = 0.0, squares = 0.0;
        int silent = 0;
        gss::Instrument::Stats last = p.engineStatsForTests();
        const int buildsBefore = p.getStatus().builds;
        anchor();
        behind = 0.0;
        for (int b = 0; b < count; ++b)
        {
            waitUntilDue();
            const double now = static_cast<double> (at);
            const auto t0 = Clock::now();
            if (s.motion == Motion::steps)
            {
                for (std::size_t i = 0; i < s.members.size(); ++i)
                    if (now >= next[i])
                    {
                        set (params[static_cast<std::size_t> (s.members[i])], uniform (rng));
                        while (next[i] <= now)
                            next[i] += period;
                    }
            }
            else if (s.motion == Motion::walk)
            {
                for (std::size_t i = 0; i < s.members.size(); ++i)
                {
                    float v = value[i] + (uniform (rng) * 2.0f - 1.0f) * 0.02f;
                    v = v < 0.0f ? -v : v > 1.0f ? 2.0f - v : v;
                    value[i] = v;
                    set (params[static_cast<std::size_t> (s.members[i])], v);
                }
            }
            const auto t1 = Clock::now();
            p.processBlock (buffer, midi);
            const auto t2 = Clock::now();
            at += blockSize;
            times.push_back (secondsOf (t2 - t0));
            setting += secondsOf (t1 - t0);
            const double level = 0.5 * (buffer.getRMSLevel (0, 0, blockSize) + buffer.getRMSLevel (1, 0, blockSize));
            squares += level * level;
            silent += buffer.getMagnitude (0, blockSize) < 1.0e-4f ? 1 : 0;
            // (a newly built instrument counts from zero again)
            const gss::Instrument::Stats stats = p.engineStatsForTests();
            const bool fresh = stats.restarts < last.restarts || stats.slowWaits < last.slowWaits || stats.notes < last.notes || stats.fills < last.fills
                               || stats.renderMs < last.renderMs;
            row.restarts += fresh ? stats.restarts : stats.restarts - last.restarts;
            row.slowWaits += fresh ? stats.slowWaits : stats.slowWaits - last.slowWaits;
            row.lateNotes += fresh ? stats.lateNotes : stats.lateNotes - last.lateNotes;
            row.fills += fresh ? stats.fills : stats.fills - last.fills;
            row.aheadHere += fresh ? stats.aheadHere : stats.aheadHere - last.aheadHere;
            row.displaced += fresh ? stats.displacedGrains : std::max (0, stats.displacedGrains - last.displacedGrains);
            row.held += fresh ? stats.heldGrains : std::max (0, stats.heldGrains - last.heldGrains);
            if (fresh ? stats.longestWaitMs > 0.0 : stats.longestWaitMs > last.longestWaitMs)
                row.longestWaitMs = std::max (row.longestWaitMs, stats.longestWaitMs);
            // Where this block's time went (the engine's counters, this block's part of them).
            const auto since = [fresh] (double now, double before) { return fresh ? now : now - before; };
            Where w {};
            w[blockMs] = 1000.0 * secondsOf (t2 - t0);
            w[setMs] = 1000.0 * secondsOf (t1 - t0);
            w[renderMs] = since (stats.renderMs, last.renderMs);
            w[voicesMs] = since (stats.voicesMs, last.voicesMs);
            w[fadingMs] = since (stats.fadingMs, last.fadingMs);
            w[liveMs] = since (stats.liveMs, last.liveMs);
            w[changeMs] = since (stats.changeMs, last.changeMs);
            w[changeWaitMs] = since (stats.changeWaitMs, last.changeWaitMs);
            w[restartMs] = since (stats.restartMs, last.restartMs);
            w[readyMs] = since (stats.readyMs, last.readyMs);
            w[helpMs] = since (stats.helpMs, last.helpMs);
            w[fillMs] = since (stats.fillMs, last.fillMs);
            w[aheadMs] = since (stats.aheadMs, last.aheadMs);
            w[waitMs] = since (stats.waitMs, last.waitMs);
            w[grainMs] = since (stats.grainMs, last.grainMs);
            w[fillFrames] = since (static_cast<double> (stats.fillFrames), static_cast<double> (last.fillFrames));
            w[aheadFrames] = since (static_cast<double> (stats.aheadFrames), static_cast<double> (last.aheadFrames));
            w[changes] = since (stats.changes, last.changes);
            w[fillsHere] = since (stats.fillsHere, last.fillsHere);
            w[tilePlanMs] = since (stats.tilePlanMs, last.tilePlanMs);
            w[tileNowMs] = since (stats.tileNowMs, last.tileNowMs);
            w[roomMs] = since (stats.roomMs, last.roomMs);
            w[tileFramesHere] = since (stats.tileWorkHere, last.tileWorkHere);  // (frames' worth: a frame comes in slices)
            w[tileFramesNoRoom] = since (stats.tileFramesNoRoom, last.tileFramesNoRoom);
            w[takenBack] = stats.aheadHereNow ? 1.0 : 0.0;
            const bool wentOver = secondsOf (t2 - t0) > blockSeconds;
            for (std::size_t i = 0; i < spentCount; ++i)
            {
                row.all[i] += w[i];
                row.late[i] += wentOver ? w[i] : 0.0;
            }
            row.mostFrames = std::max (row.mostFrames, static_cast<int> (w[fillFrames]));
            row.mostFillMs = std::max (row.mostFillMs, w[fillMs]);
            if (wentOver)
            {
                row.restartsLate += fresh ? stats.restarts : stats.restarts - last.restarts;
                const auto shares = sharesOf (w);
                const auto largest = static_cast<std::size_t> (std::max_element (shares.begin(), shares.end()) - shares.begin());
                ++row.causes[largest];
                if (secondsOf (t2 - t0) > 2.0 * blockSeconds)
                {
                    ++row.big;
                    ++row.causesBig[largest];
                }
            }
            last = stats;
        }
        row.builds = p.getStatus().builds - buildsBefore;
        row.behindMs = behind * 1000.0;
        // Back to the base before the notes end (a release time left long would ring into the next).
        applyBase (s.parts, s.shape);
        for (int n = 0; n < s.notes; ++n)
            midi.addEvent (juce::MidiMessage::noteOff (1, chord[n % 4] + 12 * (n / 4)), 0);
        for (int b = 0, post = blocksIn (0.8); b < post; ++b)
            block();

        row.seconds = count * blockSeconds;
        double sum = 0.0;
        for (const double t : times)
        {
            sum += t;
            row.over += t > blockSeconds ? 1 : 0;
        }
        std::sort (times.begin(), times.end());
        row.meanPct = 100.0 * sum / (static_cast<double> (count) * blockSeconds);
        row.p99Pct = 100.0 * times[static_cast<std::size_t> (0.99 * static_cast<double> (count - 1))] / blockSeconds;
        row.maxPct = 100.0 * times.back() / blockSeconds;
        row.setPct = 100.0 * setting / (static_cast<double> (count) * blockSeconds);
        row.rmsDb = 20.0 * std::log10 (std::max (1.0e-10, std::sqrt (squares / static_cast<double> (count))));
        row.silentPct = 100.0 * silent / static_cast<double> (count);
        std::printf ("  %-28s %-38s shape %.1f  mean %6.2f %%  p99 %6.1f %%  max %6.1f %%  over %3d  restarts %3d  built %d  %.1f dB\n",
                     row.name.toRawUTF8(), row.motion.toRawUTF8(), static_cast<double> (row.shape), row.meanPct, row.p99Pct, row.maxPct, row.over,
                     row.restarts, row.builds, row.rmsDb);
        if (row.over > 0)
        {
            const double each = 1.0 / row.over;
            const auto shares = sharesOf (row.late);
            std::printf ("      the %d over, ms each: %.2f =", row.over, row.late[blockMs] * each);
            for (std::size_t i = 0; i < shareCount; ++i)
                if (shares[i] * each >= 0.05)
                    std::printf (" %s %.2f,", shareNames[i], shares[i] * each);
            std::printf (" %.1f frames at once each (most in a block %d)\n", row.late[fillFrames] * each, row.mostFrames);
            std::printf ("      over twice: %d (frames at once the largest in %d, tiles' frames here in %d, grains in %d); frames taken back in %d of the blocks over%s\n",
                         row.big, row.causesBig[shFill], row.causesBig[shTiles], row.causesBig[shGrain], juce::roundToInt (row.late[takenBack]),
                         row.beganBack ? "; BEGAN with them taken back" : "");
        }
        return row;
    }

    // The groups, in the processor's order, each with its members.
    struct Group
    {
        juce::String name;
        std::vector<int> members;
    };
    std::vector<Group> groups() const
    {
        std::vector<Group> all;
        for (std::size_t i = 0; i < params.size(); ++i)
        {
            auto found = std::find_if (all.begin(), all.end(), [&] (const Group& g) { return g.name == params[i].group; });
            if (found == all.end())
            {
                all.push_back ({ params[i].group, {} });
                found = all.end() - 1;
            }
            found->members.push_back (static_cast<int> (i));
        }
        return all;
    }
};

std::vector<Row> readRows (const juce::File& csv)
{
    std::vector<Row> rows;
    juce::StringArray lines;
    csv.readLines (lines);
    for (int i = 1; i < lines.size(); ++i)
        if (lines[i].isNotEmpty())
            rows.push_back (Row::fromCsv (lines[i]));
    return rows;
}

double median (std::vector<double> v)
{
    if (v.empty())
        return 0.0;
    std::sort (v.begin(), v.end());
    return v[v.size() / 2];
}

constexpr const char* stillName = "(nothing moving)";
} // namespace

// The arguments after the program's name ([0] is "--automation"), defined at the end of the file.
static juce::StringArray benchArguments (int argc, char** argv);

int runAutomationBench (int argc, char** argv)
{
    const juce::StringArray args = benchArguments (argc, argv);
    if (args.size() < 4)
    {
        std::printf ("usage: gss_plugin_tests --automation <sample> <results prefix> <list | base | parts | pairs | each | again | all | snapshots | split> [block size] [without=part,part] [slice=k/n] [from=prefix]\n");
        return 2;
    }
    const juce::File sample (args[1]);
    const juce::String prefix = args[2], phase = args[3];
    int blockSize = 256, slice = 1, sliceCount = 1;  // slice=2/3: the second third of `each`'s groups (its files end _2)
    juce::StringArray left;
    juce::String source = prefix;  // from=<prefix>: `again`, `all`, `snapshots` sort the groups by another run's files
    for (int i = 4; i < args.size(); ++i)
    {
        if (args[i].startsWith ("from="))
        {
            source = args[i].fromFirstOccurrenceOf ("=", false, false);
            continue;
        }
        if (args[i].startsWith ("slice="))
        {
            slice = args[i].fromFirstOccurrenceOf ("=", false, false).getIntValue();
            sliceCount = args[i].fromFirstOccurrenceOf ("/", false, false).getIntValue();
            if (sliceCount < 1 || slice < 1 || slice > sliceCount)
            {
                std::printf ("slice=k/n\n");
                return 2;
            }
            continue;
        }
        if (! args[i].startsWith ("without="))
        {
            if (! args[i].containsOnly ("0123456789") || args[i].isEmpty())
            {
                std::printf ("not an option: %s\n", args[i].toRawUTF8());
                return 2;
            }
            blockSize = std::clamp (args[i].getIntValue(), 16, 4096);
            continue;
        }
        left.addTokens (args[i].fromFirstOccurrenceOf ("=", false, false), ",", "");
        for (const auto& name : left)
        {
            const auto found = std::find_if (std::begin (partNames), std::end (partNames), [&] (const char* n) { return name == juce::String (n).upToFirstOccurrenceOf (" ", false, false); });
            if (found == std::end (partNames))
            {
                std::printf ("no part called %s\n", name.toRawUTF8());
                return 2;
            }
            playParts &= ~(1u << static_cast<unsigned> (found - std::begin (partNames)));
        }
        playBase = "all on, less";
    }
    const juce::String fileName = prefix + "_" + phase + (sliceCount > 1 ? "_" + juce::String (slice) : juce::String());
    const juce::File report (fileName + ".md"), csv (fileName + ".csv");
    if (report.existsAsFile() || csv.existsAsFile())
    {
        std::printf ("%s or its .csv is already there: not written over (another prefix)\n", report.getFullPathName().toRawUTF8());
        return 2;
    }
    if (! sample.existsAsFile())
    {
        std::printf ("no sample at %s\n", sample.getFullPathName().toRawUTF8());
        return 2;
    }

    Bench bench (blockSize);
    GssAudioProcessor& p = bench.p;
    bench.collect();
    const auto groups = bench.groups();
    if (phase == "list")
    {
        juce::String text;
        for (const auto& g : groups)
        {
            const Param& x = bench.params[static_cast<std::size_t> (g.members.front())];
            const auto& range = x.p->getNormalisableRange();
            text << g.name << ";" << static_cast<int> (g.members.size()) << ";" << range.start << ";" << range.end << ";"
                 << x.p->convertFrom0to1 (x.p->getDefaultValue()) << ";" << (x.p->isDiscrete() ? x.p->getNumSteps() : 0) << "\n";
        }
        std::printf ("%s%d automatable parameters in %d groups\n", text.toRawUTF8(), static_cast<int> (bench.params.size()), static_cast<int> (groups.size()));
        return 0;
    }

    gssRaiseCurrentThreadPriority();
    p.setRateAndBufferSizeDetails (rate, blockSize);
    p.prepareToPlay (rate, blockSize);
    if (auto* layers = p.getState().getParameter ("layers"))
        layers->setValueNotifyingHost (layers->convertTo0to1 (static_cast<float> (layerCount)));
    p.loadSample (sample);
    bench.anchor();
    // (An analysis not in the cache takes seconds: `settle` alone can come back before it is in.)
    for (int b = 0, limit = bench.blocksIn (120.0); b < limit && ! p.getStatus().ready && p.getStatus().problem.isEmpty(); ++b)
        bench.block();
    if (! bench.settle() || ! p.getStatus().ready)
    {
        std::printf ("the sample did not load: %s\n", p.getStatus().text.toRawUTF8());
        return 1;
    }
    bench.applyBase (playParts, 0.5f);
    const bool baseSettled = bench.settle();
    const auto status = p.getStatus();
    std::printf ("%s%s%s\n", status.text.toRawUTF8(), status.problem.isEmpty() ? "" : " | ", status.problem.toRawUTF8());

    const auto indexOf = [&] (const juce::String& group) {
        return static_cast<int> (std::find_if (groups.begin(), groups.end(), [&] (const auto& g) { return g.name == group; }) - groups.begin());
    };
    const auto still = [] (float shape, bool full, int notes, double seconds) {
        Scenario s;
        s.name = stillName;
        s.shape = shape;
        if (! full)
        {
            s.parts = 0;
            s.base = "defaults";
        }
        s.notes = notes;
        s.seconds = seconds;
        return s;
    };
    std::vector<Row> rows;
    juce::String csvText = juce::String (Row::csvHead()) + "\n";
    const auto measure = [&] (const Scenario& s) {
        rows.push_back (bench.run (s));
        csvText << rows.back().csv() << "\n";
    };
    juce::String notes;

    if (phase == "base")
    {
        for (const float shape : { 0.3f, 0.5f, 0.8f })
            measure (still (shape, false, 1, 10.0));
        for (const float shape : { 0.3f, 0.5f, 0.8f })
            measure (still (shape, true, 1, 10.0));
        measure (still (0.5f, true, 4, 10.0));
        // No note held, every parameter moving: what the processor itself spends on them.
        Scenario idle;
        idle.name = "every parameter, no note";
        for (std::size_t i = 0; i < bench.params.size(); ++i)
            idle.members.push_back (static_cast<int> (i));
        idle.motion = Motion::walk;
        idle.notes = 0;
        idle.seconds = 6.0;
        measure (idle);
        notes << "- The first rows: nothing moving, from the defaults and from everything switched on, one note held; then four notes. The last: no note at all and "
                 "every automatable parameter moving a little every block (the parameters' own cost: `setting %` is the part spent handing them over).\n";
    }
    else if (phase == "parts")
    {
        const auto with = [&] (const juce::String& name, std::uint32_t parts, float shape) {
            Scenario s = still (shape, true, 1, 4.0);
            s.parts = parts;
            s.base = name;
            measure (s);
        };
        for (const float shape : { 0.3f, 0.5f })
        {
            with ("defaults", 0, shape);
            with ("all on", allParts, shape);
        }
        for (int part = 0; part < partCount; ++part)
        {
            with (juce::String ("only ") + partNames[part], 1u << part, 0.3f);
            with (juce::String ("only ") + partNames[part], 1u << part, 0.5f);
            with (juce::String ("all but ") + partNames[part], allParts & ~(1u << part), 0.5f);
        }
        notes << "- Nothing moving, one note, 4 s each: the base's parts one at a time. `only x`: the defaults with that part switched on (as in `all on`); "
                 "`all but x`: everything on, that part back at its defaults.\n";
    }
    else if (phase == "pairs")
    {
        const auto with = [&] (const juce::String& name, std::uint32_t parts) {
            Scenario s = still (0.5f, true, 1, 4.0);
            s.parts = parts;
            s.base = name;
            measure (s);
        };
        const std::uint32_t d = 1u << density, c = 1u << crush, pr = 1u << prism;
        with ("defaults", 0);
        with ("only prism", pr);
        for (int part = 0; part < partCount; ++part)
            if (part != prism)
                with (juce::String ("prism + ") + partNames[part], pr | (1u << part));
        with ("prism + crush + density 4", pr | c | d);
        with ("all but prism, crush", allParts & ~(pr | c));
        with ("all but prism, density 4", allParts & ~(pr | d));
        with ("all but crush, density 4", allParts & ~(c | d));
        with ("all but prism, crush, density 4", allParts & ~(pr | c | d));
        with ("all on", allParts);
        notes << "- Nothing moving, one note, 4 s each, shape 0.5: the prism with one other part of the base, then the three parts `parts` found to weigh "
                 "(prism, crush, density 4) in and out together.\n";
    }
    else if (phase == "each")
    {
        const std::size_t from = groups.size() * static_cast<std::size_t> (slice - 1) / static_cast<std::size_t> (sliceCount);
        const std::size_t to = groups.size() * static_cast<std::size_t> (slice) / static_cast<std::size_t> (sliceCount);
        for (std::size_t i = from; i < to; ++i)
        {
            const auto& g = groups[i];
            if ((i - from) % 30 == 0)
                measure (still (0.5f, true, 1, 3.0));
            Scenario s;
            s.name = g.name;
            s.members = g.members;
            s.motion = Motion::steps;
            s.hz = 8.0;
            s.seconds = 3.0;
            measure (s);
        }
        measure (still (0.5f, true, 1, 3.0));
        notes << "- Each group alone (a control of every layer / pane / LFO counts as one group, its members given new values at the same instants): new "
                 "random values over the whole range 8 times a second, 3 s, shape 0.5. `" << stillName << "` rows in between: the same with nothing moving.\n";
    }
    else if (phase == "again" || phase == "all" || phase == "snapshots" || phase == "split")
    {
        std::vector<Row> before = readRows (juce::File (source + "_each.csv"));
        for (int k = 1; k <= 9; ++k)  // (or in slices)
        {
            const auto part = readRows (juce::File (source + "_each_" + juce::String (k) + ".csv"));
            before.insert (before.end(), part.begin(), part.end());
        }
        std::vector<bool> seen (groups.size(), false);
        for (const Row& r : before)
            if (const int g = indexOf (r.name); g < static_cast<int> (groups.size()))
                seen[static_cast<std::size_t> (g)] = true;
        if (before.empty() || std::find (seen.begin(), seen.end(), false) != seen.end())
        {
            // (a group not measured would pass for one that does nothing)
            std::printf ("%s_each.csv first (the phase `each`, every slice of it)\n", source.toRawUTF8());
            return 2;
        }
        std::vector<double> means, p99s;
        for (const Row& r : before)
            if (r.name == stillName)
            {
                means.push_back (r.meanPct);
                p99s.push_back (r.p99Pct);
            }
        const double stillMean = median (means), stillP99 = median (p99s);
        if (phase == "again")
        {
            std::vector<Row> costly;
            for (const Row& r : before)
                if (r.name != stillName && indexOf (r.name) < static_cast<int> (groups.size())
                    && (r.restarts > 0 || r.builds > 0 || r.meanPct > stillMean + 2.0 || r.p99Pct > stillP99 + 6.0))
                    costly.push_back (r);
            const int flagged = static_cast<int> (costly.size());
            const std::size_t from = costly.size() * static_cast<std::size_t> (slice - 1) / static_cast<std::size_t> (sliceCount);
            const std::size_t to = costly.size() * static_cast<std::size_t> (slice) / static_cast<std::size_t> (sliceCount);
            for (std::size_t i = from; i < to; ++i)
            {
                const Row& r = costly[i];
                const int g = indexOf (r.name);
                for (const float shape : { 0.3f, 0.8f })
                {
                    Scenario s;
                    s.name = r.name;
                    s.members = groups[static_cast<std::size_t> (g)].members;
                    s.motion = Motion::steps;
                    s.hz = 8.0;
                    s.shape = shape;
                    s.seconds = 4.0;
                    measure (s);
                }
                Scenario w;
                w.name = r.name;
                w.members = groups[static_cast<std::size_t> (g)].members;
                w.motion = Motion::walk;
                w.shape = 0.5f;
                w.seconds = 4.0;
                measure (w);
            }
            for (const float shape : { 0.3f, 0.5f, 0.8f })
                measure (still (shape, true, 1, 4.0));
            notes << "- " << (sliceCount > 1 ? "Slice " + juce::String (slice) + " of " + juce::String (sliceCount) + " of the " : juce::String ("The "))
                  << flagged << " groups `each` found costly (the note started again, an instrument built anew, the mean more than 2 points or the 99th "
                     "percentile more than 6 points over nothing moving: " << juce::String (stillMean, 2) << " % / " << juce::String (stillP99, 1)
                  << " %): at shapes 0.3 and 0.8 (8 Hz steps), and at 0.5 moving a little (up to 2 % of the range) every block. Last: nothing moving, by shape.\n";
        }
        else
        {
            for (int k = 0; k <= 9; ++k)  // (whole, or in slices)
            {
                const auto more = readRows (juce::File (source + "_again" + (k == 0 ? juce::String() : "_" + juce::String (k)) + ".csv"));
                before.insert (before.end(), more.begin(), more.end());
            }
            std::vector<bool> restarts (groups.size(), false), builds (groups.size(), false);
            for (const Row& r : before)
                if (const int g = indexOf (r.name); r.name != stillName && g < static_cast<int> (groups.size()))
                {
                    restarts[static_cast<std::size_t> (g)] = restarts[static_cast<std::size_t> (g)] || r.restarts > 0;
                    builds[static_cast<std::size_t> (g)] = builds[static_cast<std::size_t> (g)] || r.builds > 0;
                }
            std::vector<int> restarting, others, building, apart;
            juce::StringArray restartingNames, buildingNames;
            for (std::size_t g = 0; g < groups.size(); ++g)
            {
                const bool isApart = groups[g].name == "quality" || groups[g].name == "lowLatency";
                auto& into = isApart ? apart : builds[g] ? building : restarts[g] ? restarting : others;
                into.insert (into.end(), groups[g].members.begin(), groups[g].members.end());
                if (! isApart && builds[g])
                    buildingNames.add (groups[g].name);
                else if (! isApart && restarts[g])
                    restartingNames.add (groups[g].name);
            }
            std::vector<int> both = others;
            both.insert (both.end(), restarting.begin(), restarting.end());
            std::vector<int> whole = both;
            whole.insert (whole.end(), building.begin(), building.end());
            whole.insert (whole.end(), apart.begin(), apart.end());
            if (phase == "snapshots")
            {
                // Where random automation leaves the controls, with nothing moving any more: what the
                // settings themselves cost, apart from the changing.
                for (int n = 1; n <= 36; ++n)
                {
                    Scenario s;
                    s.name = "snapshot " + juce::String (n);
                    s.members = both;
                    s.held = true;
                    s.seconds = 3.0;
                    measure (s);
                }
                notes << "- 36 times: every parameter of `both` (" << static_cast<int> (both.size()) << ", the shape among them: the `shape` column is where it "
                         "started) given a random value over its whole range, then nothing moves; one note, 3 s. What settings cost by themselves.\n";
            }
            else if (phase == "split")
            {
                // Which of `the others` make the long blocks when they move together (`all`): sorted
                // by what they act on (by their names), each set alone, and the others without it.
                const auto setOf = [] (const juce::String& group) {
                    for (const char* n : { "speed", "speedSync", "speedBars", "spray", "grainLength", "lengthJitter", "randomAmount", "snap" })
                        if (group == n)
                            return 0;  // how far the grains read
                    for (const char* n : { "lfo*", "env*", "macro*", "mod*" })
                        if (group.startsWith (n))
                            return 1;  // what moves other controls
                    const juce::String rest = group.startsWith ("layer*") ? group.substring (6) : group.startsWith ("whole") ? group.substring (5) : juce::String();
                    for (const char* n : { "Stretch", "Strip", "Excite", "Disperse", "Prism", "Doppler", "Ratchet", "Crush", "Zip", "Jump" })
                        if (rest.startsWith (n))
                            return 2;  // effects and glitches (the density with them: how many grains)
                    return group == "glitchAttacks" || group.startsWith ("density") || group.startsWith ("fx") ? 2 : 3;
                };
                const char* const setNames[] { "the grains' reach", "the modulators", "effects, glitches, density", "the rest" };
                std::vector<int> sets[4], less[4];
                for (const int m : others)
                    for (int k = 0; k < 4; ++k)
                        (setOf (bench.params[static_cast<std::size_t> (m)].group) == k ? sets[k] : less[k]).push_back (m);
                const auto add = [&] (const juce::String& name, const std::vector<int>& members) {
                    Scenario s;
                    s.name = name;
                    s.members = members;
                    s.motion = Motion::steps;
                    s.hz = 8.0;
                    s.together = false;
                    s.seconds = 12.0;
                    measure (s);
                };
                measure (still (0.5f, true, 1, 12.0));
                add ("the others", others);
                for (int k = 0; k < 4; ++k)
                    add (setNames[k], sets[k]);
                for (int k = 0; k < 3; ++k)
                    add (juce::String ("the others, less ") + setNames[k], less[k]);
                notes << "- `the others` of the phase `all` (" << static_cast<int> (others.size()) << " parameters: a change of one alone did not start the note again), in four sets, "
                         "8 Hz steps, every parameter at its own instants, shape 0.5, 12 s each. `the grains' reach` (" << static_cast<int> (sets[0].size())
                      << "): speed, speedSync, speedBars, spray, grainLength, lengthJitter, randomAmount, snap. `the modulators` (" << static_cast<int> (sets[1].size())
                      << "): the LFOs, envelopes, macros and the modulation table. `effects, glitches, density` (" << static_cast<int> (sets[2].size())
                      << "): the layers' and the whole's effects and glitches, their masters, the density. `the rest` (" << static_cast<int> (sets[3].size())
                      << "): everything else (mix, gains, filter, envelope, curves, places, motion, the objects).\n";
            }
            else
            {
            const auto add = [&] (const char* name, const std::vector<int>& members, Motion motion, double hz, float shape, int held = 1) {
                Scenario s;
                s.name = name;
                s.members = members;
                s.motion = motion;
                s.hz = hz;
                s.together = false;
                s.shape = shape;
                s.notes = held;
                s.seconds = 12.0;
                measure (s);
            };
            for (const float shape : { 0.3f, 0.5f, 0.8f })
            {
                measure (still (shape, true, 1, 12.0));
                for (const Motion motion : { Motion::steps, Motion::walk })
                {
                    add ("the others", others, motion, 8.0, shape);
                    add ("the restarting ones", restarting, motion, 8.0, shape);
                    add ("both", both, motion, 8.0, shape);
                }
            }
            add ("both", both, Motion::steps, 2.0, 0.5f);
            add ("both", both, Motion::steps, 30.0, 0.5f);
            add ("both", both, Motion::steps, 8.0, 0.5f, 4);
            measure (still (0.5f, true, 4, 12.0));
            add ("every automatable parameter", whole, Motion::steps, 8.0, 0.5f);
            notes << "- Together, 12 s each, every parameter at its own instants. `the restarting ones` (" << static_cast<int> (restarting.size())
                  << " parameters; a change started the note again in `each` or `again`): " << restartingNames.joinIntoString (", ") << ".\n"
                  << "- `the others`: " << static_cast<int> (others.size()) << " parameters. `both`: the two sets. `every automatable parameter`: those, with the "
                  << static_cast<int> (building.size()) << " that have a new instrument built (" << buildingNames.joinIntoString (", ")
                  << ") and Quality and Low latency.\n";
            }
        }
    }
    else
    {
        std::printf ("no phase called %s\n", phase.toRawUTF8());
        return 2;
    }

    juce::String text;
    text << "# Random automation on a held note, through the processor (generated: bench/BenchAutomation.cpp, phase `" << phase << "`)\n\n"
         << "- " << juce::SystemStats::getCpuModel() << " (" << juce::SystemStats::getNumPhysicalCpus() << " cores, " << juce::SystemStats::getNumCpus()
         << " threads), " << juce::SystemStats::getOperatingSystemName() << ", " << juce::Time::getCurrentTime().toString (true, true) << "\n"
         << "- " << sample.getFileName() << ", " << static_cast<int> (rate) << " Hz, blocks of " << blockSize << " ("
         << juce::String (1000.0 * blockSize / rate, 2) << " ms), " << layerCount << " layers (Modern), key and the rest as a new instance has them. "
         << status.text << (status.problem.isEmpty() ? "" : " | " + status.problem) << (baseSettled ? "" : " (the base did not settle)") << "\n"
         << "- The real processor, no host: blocks asked for at real-time pace on a time-critical thread, the automated parameters set before the block "
            "(inside the time measured). The processor's own helper threads (as many as it starts in a host).\n"
         << (left.isEmpty() ? juce::String() : "- **`all on, less` (the rows whose base says so): everything below, with these parts back at their defaults: " + left.joinIntoString (", ") + ".**\n")
         << "- `all on`: every layer's five effects, four glitches (chance 100 %) and Doppler on at full amounts, prism 3rd + 5th + 8ve, every cloud orbiting "
            "(amount 100 %), the well, the fog, the strings and the three panes of glass on at 100 %, density 4. `defaults`: a new instance.\n"
         << "- Columns: a block's time against its length (mean; 99th percentile; the longest); `blocks over`: took longer than they last (dropouts for "
            "certain); `behind ms`: the furthest a block started after its time; `setting %`: of the block's length, handing the parameters over (within "
            "the mean); `restarts / s`: the held note started again on a new voice; `built anew`: instruments built and swapped in (the note is not carried "
            "over); `slow waits`, `longest wait ms`: the audio thread waiting for a helper's frame (the longest only when it grew); `level`, `silent %`: the "
            "output over the stretch measured, and the blocks under -80 dBFS; `fills`: note-on work handed to the helpers (a restart is one); `frames here`: "
            "times the frames ahead went to the audio thread after slow waits; `grains moved`: grains started later than planned.\n"
         << notes << "\n" << Row::tableHead();
    for (const Row& r : rows)
        text << r.tableLine();
    const double blockLengthMs = 1000.0 * blockSize / rate;
    text << "\n## Where the audio thread's time went\n\n"
            "The engine's own counters (Instrument::Stats; clock reads only, the sound is the same), read after every block. In % of a block's length; "
            "the shares do not overlap and add up to the mean (what a share has left after the ones counted within it is clamped at 0).\n\n"
            "- `setting`: this program handing the block's parameter values to the processor. `outside the engine`: processBlock less the engine's "
            "render (reading the parameters, the modulators, the output stage; an instrument being replaced).\n"
            "- `restarts' voices`: setting up the new voice of a note started again (its fills too, when no helper could take them: `fills here`). "
            "`changes`: taking a continuous change over into the sounding voice (the wait for the helpers' frames that its first touch of the streams takes "
            "is within it).\n"
            "- `frames at once`: time-domain frames the grains needed in this very block and that were not there (a reading range that grew faster than "
            "the frames ahead): rendered on the audio thread before the grains. `frames ahead here`: the next block's frames, when no helper took them. "
            "`new fills`: a new voice's first frames waited for, and helped with.\n"
            "- `grains`: the grains themselves. `tiles' frames here`: the frequency-domain part's frames rendered on the audio thread (asked ahead with "
            "no helper to take them, or needed now and not asked for). `voices' rest`: the voices less all of that (reading the tiles' frames, envelopes, "
            "filters, sends). `help`: helping with fills in the time to spare at a call's end. `the room`: the well, the fog, the strings, the glass. "
            "`engine's rest`: the rest of following the controls, starting notes, the width.\n"
            "- `within those`, not shares of their own: `fading voices`, the voices a restart left fading out; `waits`, the audio thread waiting for a "
            "helper's frame (time-domain or tiles), wherever the wait was taken.\n"
            "- `blocks with the frames taken back`: after a wait that was too long the engine renders the frames ahead (time-domain and tiles) on the audio "
            "thread for 5 to 80 s; the blocks in that state. A scenario starts once the state the one before left has ended (if it has not within 100 s, "
            "its name says so). `tiles' frames here for no room`: those the helpers were asked for and had no room to take.\n\n"
            "### Every block\n\n"
         << Row::whereHead (false);
    for (const Row& r : rows)
        text << r.whereLine (false, blockLengthMs);
    text << "\n### The blocks that took longer than they last\n\n" << Row::whereHead (true);
    for (const Row& r : rows)
        text << r.whereLine (true, blockLengthMs);
    text << "\n### The blocks over, by their largest share\n\n" << Row::causesHead (false);
    for (const Row& r : rows)
        text << r.causesLine (false);
    text << "\n### The blocks that took over twice their length, by their largest share\n\n" << Row::causesHead (true);
    for (const Row& r : rows)
        text << r.causesLine (true);
    const bool written = report.replaceWithText (text) && csv.replaceWithText (csvText);
    std::printf ("%s %s\n", written ? "written:" : "COULD NOT WRITE", report.getFullPathName().toRawUTF8());
    return written ? 0 : 1;
}

// On Windows the arguments main() gets are in the system's code page, and a path with characters
// outside it does not survive: the wide command line is read instead. (The system's header last:
// its macros touch nothing above.)
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <shellapi.h>
#endif

static juce::StringArray benchArguments (int argc, char** argv)
{
    juce::StringArray a;
   #if JUCE_WINDOWS
    juce::ignoreUnused (argc, argv);
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW (GetCommandLineW(), &count))
    {
        for (int i = 1; i < count; ++i)
            a.add (juce::String (wide[i]));
        LocalFree (wide);
    }
   #else
    for (int i = 1; i < argc; ++i)
        a.add (juce::String::fromUTF8 (argv[i]));
   #endif
    return a;
}
