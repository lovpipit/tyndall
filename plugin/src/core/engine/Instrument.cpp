#include "core/engine/InstrumentInternal.h"

// The rest of the instrument: InstrumentTimeline.cpp, InstrumentNoteSetup.cpp, InstrumentDisplay.cpp.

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
Instrument::Instrument() = default;

namespace
{
std::atomic<double> firstWorkCeiling { -1.0 };  // (tests and measurements; negative: the default)
}

void Instrument::setFirstGrainWorkCeilingForTests (double unitsAtOnce) noexcept
{
    firstWorkCeiling.store (unitsAtOnce, std::memory_order_relaxed);
}

double Instrument::firstGrainWorkCeiling() noexcept
{
    const double first = firstWorkCeiling.load (std::memory_order_relaxed);
    return first >= 0.0 ? first : defaultGrainWorkCeiling;
}

void Instrument::shareWorkCeiling() noexcept
{
    // Each part's share of the ceiling as its settings' share of what all of them ask for: every
    // part then keeps its grains with the same chance (ceiling / all that is wanted). A part set up
    // and not sounding yet counts (its first grains are its pre-roll's: all at once).
    const double allowed = workCeiling * std::min (1.0, 48000.0 / std::max (1, asset != nullptr ? asset->sampleRate : 48000));
    GrainEngine* engines[16];
    double asked[16];
    int count = 0;
    double wanted = 0.0;
    for (auto& v : voices)
        if (v != nullptr && v->stage != Voice::Stage::idle)
            for (Part& p : v->part)
                if (p.on && p.useTime && count < 16)
                {
                    engines[count] = &p.time.grains();
                    wanted += asked[count] = engines[count]->wantedWork();
                    ++count;
                }
    for (int i = 0; i < count; ++i)
        engines[i]->setWorkCeiling (wanted > allowed ? allowed * asked[i] / wanted : allowed, GrainEngine::hardLimit (allowed));
}

Instrument::~Instrument()
{
    // Helpers may still be filling a voice or rendering its tiles' next frame: they must finish
    // before the voices go.
    settleAllTiles();
    for (auto& v : voices)
        if (v != nullptr)
            while (v->pendingFills.load (std::memory_order_acquire) > 0)
                if (workers == nullptr || ! workers->runOne())
                    std::this_thread::yield();
}

void Instrument::prepare (const SlotAsset& a, const TimeBandLayoutTable& layouts, RealtimeWorkers* helperThreads, int latency,
                          int ringSamples)
{
    prepare (a, nullptr, layouts, helperThreads, latency, ringSamples, false);
}

void Instrument::prepare (const SlotAsset& a, const SlotAsset* b, const TimeBandLayoutTable& layouts, RealtimeWorkers* helperThreads,
                          int latency, int ringSamples, bool classic, int randomSteps, const PrismCopies& copies)
{
    Pieces p;
    p.asset[0][0] = &a;
    p.asset[1][0] = b;
    prepare (p, layouts, helperThreads, latency, ringSamples, classic, randomSteps, copies);
}

PrismCopies Instrument::prismCopiesFor (const InstrumentSettings& s) noexcept
{
    PrismCopies c {};
    for (std::size_t k = 0; k < c.size(); ++k)
        c[k] = static_cast<std::uint8_t> (particle::prismVoices (s.particles[k].used().prism));
    return c;
}

const SlotAsset* Instrument::pieceAsset (int track, int piece) const noexcept
{
    if (track < 0 || track > 1 || piece < 0 || piece >= maxPieces)
        return nullptr;
    return pieces.asset[static_cast<std::size_t> (track)][static_cast<std::size_t> (piece)];
}

int Instrument::firstPiece (int track) const noexcept
{
    for (int q = 0; q < maxPieces; ++q)
        if (pieceAsset (track, q) != nullptr)
            return q;
    return -1;
}

void Instrument::prepare (const Pieces& given, const TimeBandLayoutTable& layouts, RealtimeWorkers* helperThreads, int latency,
                          int ringSamples, bool classic, int randomSteps, const PrismCopies& copies)
{
    settleAllTiles();
    for (auto& v : voices)
        if (v != nullptr)
            while (v->pendingFills.load (std::memory_order_acquire) > 0)
                if (workers == nullptr || ! workers->runOne())
                    std::this_thread::yield();
    const SlotAsset* first = nullptr;
    for (const SlotAsset* s : given.asset[0])
        if (first == nullptr && s != nullptr && s->numSamples > 0)
            first = s;
    if (first == nullptr)
        throw std::invalid_argument ("Instrument::prepare: no sample A");
    const SlotAsset& a = *first;
    // Each track's samples playable alongside A's first (its rate, FFT size and hop; a track's
    // others its first's layer count: one part's engines read any of them).
    pieces = {};
    for (std::size_t t = 0; t < 2; ++t)
    {
        const SlotAsset* lead = nullptr;
        for (std::size_t q = 0; q < static_cast<std::size_t> (maxPieces); ++q)
        {
            const SlotAsset* s = given.asset[t][q];
            if (s == nullptr || s->sampleRate != a.sampleRate || s->fftSize != a.fftSize || s->hop != a.hop || s->numSamples <= 0
                || (lead != nullptr && s->numLayers != lead->numLayers))
                continue;
            if (lead == nullptr)
                lead = s;
            pieces.asset[t][q] = s;
        }
    }
    const SlotAsset* b = firstPiece (1) >= 0 ? pieceAsset (1, firstPiece (1)) : nullptr;
    asset = &a;
    assetB = b;
    classicPrepared = classic;
    ratioB = b != nullptr && a.numSamples > 0 ? static_cast<double> (b->numSamples) / a.numSamples : 1.0;
    workers = helperThreads;
    latencySamples = std::max (0, latency);
    if (ringSamples <= 0)
        ringSamples = TimeVoice::ringSamplesFor (a.sampleRate, a.fftSize, a.hop, maxSpraySec);
    for (auto& v : voices)
    {
        v = std::make_unique<Voice>();
        v->helpers = helperThreads;
        for (int i = 0; i < (b != nullptr ? 2 : 1); ++i)
        {
            Part& p = v->part[i];
            // Its engines sized for the track's sample with the most regions a frame (any of its
            // samples then binds without allocating), on its first.
            const auto& track = pieces.asset[static_cast<std::size_t> (i)];
            const int lead = firstPiece (i);
            const SlotAsset* roomiest = track[static_cast<std::size_t> (lead)];
            for (const SlotAsset* s : track)
                if (s != nullptr && s->maxRegionsPerFrame > roomiest->maxRegionsPerFrame)
                    roomiest = s;
            const SlotAsset& s = *track[static_cast<std::size_t> (lead)];
            p.asset = &s;
            p.track = i;
            p.piece = lead;
            p.shares = &shares[static_cast<std::size_t> (i)][static_cast<std::size_t> (lead)];
            p.ratio = i == 0 ? 1.0 : ratioB;
            p.time.prepare (*roomiest, ringSamples, &layouts, classic, randomSteps, copies);
            p.time.setHelpers (helperThreads);  // (the frames ahead, between blocks)
            p.transientX = transientCurveX (s);
            p.tiles.prepare (*roomiest, roomiest->numLayers);
            p.transients.prepare (*roomiest);
            p.transientGroups.prepare (*roomiest);
            p.attackTune.prepare (static_cast<double> (s.sampleRate));
            if (roomiest != &s && ! (p.time.bind (s) && p.tiles.bind (s) && p.transientGroups.bind (s)))
                throw std::runtime_error ("Instrument::prepare: a sample's engines could not bind");
            p.transients.bind (s);
            for (auto& out : p.tileOut)
                out.assign (static_cast<std::size_t> (s.hop), 0.0f);
            for (auto& out : p.tileNext)
                out.assign (static_cast<std::size_t> (s.hop), 0.0f);
            for (int k = 0; k < room::numSends; ++k)
                for (int c = 0; c < 2; ++c)
                {
                    p.tileSendOut[k][c].assign (static_cast<std::size_t> (s.hop), 0.0f);
                    p.tileSendNext[k][c].assign (static_cast<std::size_t> (s.hop), 0.0f);
                }
            p.tileParticles = std::make_unique<HeldParticles> (static_cast<std::size_t> (std::max (1, s.numLayers)) * TileEngine::maxBands);
            p.excess.assign (s.restSpectrum.size(), 1.0f);
            p.excessBins.assign (static_cast<std::size_t> (s.numBins), 0.0f);
            p.excessLayout = nullptr;
        }
    }
    prepareGrainPower (voices[0]->part[0].time.grains());
    // Each sample's tables, its level against A's first (Match B to A: every sample at A's
    // loudness), its layers' mean energy over the whole of it (the attacks following the layers).
    // (loudness measured when built or read; an asset put together by hand is measured here)
    const auto loud = [] (const SlotAsset& s) { return s.loudness >= 0.0 ? s.loudness : measureLoudness (s); };
    const double la = loud (a);
    for (std::size_t t = 0; t < 2; ++t)
        for (std::size_t q = 0; q < static_cast<std::size_t> (maxPieces); ++q)
        {
            pieceMatch[t][q] = 1.0f;
            layerEnergy[t][q].fill (1.0f);
            const SlotAsset* s = pieces.asset[t][q];
            if (s == nullptr)
                continue;
            shares[t][q].build (*s);
            if (s != &a)
            {
                const double ls = loud (*s);
                pieceMatch[t][q] = la > 0.0 && ls > 0.0 ? static_cast<float> (std::clamp (std::sqrt (la / ls), 1.0 / 16.0, 16.0)) : 1.0f;  // +-24 dB at most
            }
            std::vector<double> each (static_cast<std::size_t> (std::max (1, s->numLayers)), 0.0);
            double frame = 0.0, together = 0.0;
            const double seconds = static_cast<double> (s->numSamples) / s->sampleRate;
            if (shares[t][q].energies (seconds / 2.0, seconds, false, frame, together, each.data()))
                for (int k = 0; k < std::min (s->numLayers, InstrumentSettings::maxLayers); ++k)
                    layerEnergy[t][q][static_cast<std::size_t> (k)] = static_cast<float> (std::isfinite (each[static_cast<std::size_t> (k)])
                                                                                               ? std::max (0.0, each[static_cast<std::size_t> (k)]) : 0.0);
        }
    matchB = b != nullptr ? pieceMatch[1][static_cast<std::size_t> (firstPiece (1))] : 1.0f;
    for (auto& part : timeBuffer)
        for (auto& c : part)
            c.assign (chunk, 0.0f);
    for (auto& part : transientBuffer)
        for (auto& c : part)
            c.assign (chunk, 0.0f);
    for (auto& part : timeSend)
        for (auto& send : part)
            for (auto& c : send)
                c.assign (chunk, 0.0f);
    for (auto& send : roomSend)
        for (auto& c : send)
            c.assign (chunk, 0.0f);
    fog.prepare (first->sampleRate);
    lastChord = 0;
    strings.prepare (first->sampleRate);
    for (auto& pane : glass)
        pane.prepare (first->sampleRate);
    for (int i = 0; i < Room::maxPanes; ++i)  // (2026-11-09)
    {
        talkGlass[static_cast<std::size_t> (i)].prepare (first->sampleRate);
        frostGlass[static_cast<std::size_t> (i)].prepare (first->sampleRate);
        shatterGlass[static_cast<std::size_t> (i)].prepare (first->sampleRate);
        shiftGlass[static_cast<std::size_t> (i)].prepare (first->sampleRate);
    }
    current = tail = nullptr;
    numEvents = 0;
    now = 0;
    timeline = 0.0;
    motionSong = motionBar = 0.0;
    noteCount = 0;
    restartPending = false;
    nextRestart = nextLive = 0;
    counters = {};
    setParticleSink (particleSink);  // (the voices are new)
}

void Instrument::fillJob (void* context, int layer) noexcept
{
    // A frame at a time. On a helper: all of them, with any frames ahead (urgent: due at the
    // next block) run in between. On the audio thread (fillUntil set: helping while it waits or
    // has time to spare): while its time lasts, the rest queued again for whoever is free.
    auto* v = static_cast<Voice*> (context);
    const bool ofA = layer < v->fillLayers[0];
    TimeVoice& time = ofA ? v->part[0].time : v->part[1].time;
    const int stream = ofA ? layer : layer - v->fillLayers[0];
    Ticks until = fillUntil, work = 0, ended = ticksNow();
    for (;;)
    {
        const Ticks began = ticksNow();
        const int left = time.fillSome (stream, fillAhead, 1);
        ended = ticksNow();
        work += ended - began;
        v->frameTicks.store (ended - began, std::memory_order_relaxed);  // (the next is much like it)
        if (left == 0)
            break;
        if (until == 0)
        {
            if (v->helpers != nullptr)
                while (v->helpers->runOne (RealtimeWorkers::Priority::urgent))
                {
                }
        }
        else if (ended + (ended - began) > until)
        {
            v->fillWork.fetch_add (work, std::memory_order_relaxed);  // (before another may finish it)
            work = 0;
            if (v->helpers != nullptr && v->helpers->push (&Instrument::fillJob, v, 1, RealtimeWorkers::Priority::normal, layer))
                return;  // (still pending: whoever takes it goes on)
            until = 0;  // no room: finished here
        }
    }
    v->fillWork.fetch_add (work, std::memory_order_relaxed);
    for (Ticks done = v->fillDone.load (std::memory_order_relaxed);
         done < ended && ! v->fillDone.compare_exchange_weak (done, ended, std::memory_order_relaxed);)
    {
    }
    v->pendingFills.fetch_sub (1, std::memory_order_release);  // (publishes the timing too)
}

bool Instrument::helpFills (Ticks until) noexcept
{
    // A fill job at a time from the queue (each a frame at a time, handing back the rest when
    // the time is up), if a frame fits in the time left: the longest one lately.
    if (workers == nullptr || workers->numThreads() == 0)
        return false;
    bool helped = false;
    while (workers->queued (RealtimeWorkers::Priority::normal) > 0)
    {
        Ticks frame = 0;
        for (const auto& v : voices)
            if (v->pendingFills.load (std::memory_order_relaxed) > 0)
                frame = std::max (frame, v->frameTicks.load (std::memory_order_relaxed));
        if (ticksNow() + (frame > 0 ? frame : unknownFrameTicks) > until)
            break;
        fillUntil = until;
        const bool ran = workers->runOne (RealtimeWorkers::Priority::normal);
        fillUntil = 0;
        if (! ran)
            break;
        helped = true;
    }
    return helped;
}

Instrument::Voice* Instrument::takeVoice (const Voice* keep, bool any) noexcept
{
    // A silent voice; else the oldest fading, then the oldest releasing one (cut short); else
    // the oldest note still waiting to start (a newer one supersedes it anyway). Never one a
    // helper is filling, nor `keep`; not `any`: a silent or fading one only.
    for (const auto stage : { Voice::Stage::idle, Voice::Stage::fade, Voice::Stage::release, Voice::Stage::waiting })
    {
        if (! any && (stage == Voice::Stage::release || stage == Voice::Stage::waiting))
            break;
        Voice* oldest = nullptr;
        for (auto& candidate : voices)
            if (candidate.get() != keep && candidate->stage == stage && candidate->pendingFills.load (std::memory_order_acquire) == 0
                && (any || candidate->fadeDir >= 0)  // (a restart: never the voice an overlap fades out)
                && (oldest == nullptr || candidate->serial < oldest->serial))
                oldest = candidate.get();
        if (oldest == nullptr)
            continue;
        if (stage == Voice::Stage::waiting)
        {
            int kept = 0;  // its note-on (or restart) goes
            for (int i = 0; i < numEvents; ++i)
            {
                const Event& e = events[static_cast<std::size_t> (i)];
                if (e.voice != oldest)
                    events[static_cast<std::size_t> (kept++)] = e;
                else if (e.replaces != nullptr)
                    restartPending = false;
            }
            numEvents = kept;
        }
        if (stage != Voice::Stage::idle)
            retire (*oldest);
        return oldest;
    }
    return nullptr;
}

void Instrument::retire (Voice& v) noexcept
{
    bool missed = false;
    for (Part& p : v.part)
        if (p.on && p.useTime)
        {
            if (p.timeStarted)
            {
                counters.displacedGrains += p.time.grains().displacedGrains();
                counters.heldGrains += p.time.grains().heldGrains();
            }
            else if (v.stage != Voice::Stage::waiting)
                missed = true;
        }
    if (missed)
        ++counters.missedNotes;
    v.stage = Voice::Stage::idle;
    if (&v == tail)
        tail = nullptr;
    if (&v == current)
        current = nullptr;
}

void Instrument::queue (const Event& e) noexcept
{
    int i = numEvents++;
    for (; i > 0 && events[static_cast<std::size_t> (i - 1)].time > e.time; --i)
        events[static_cast<std::size_t> (i)] = events[static_cast<std::size_t> (i - 1)];
    events[static_cast<std::size_t> (i)] = e;
}

ClipPlace placeClip (const Clip& c, double seconds, const ClipPlace* followed, double secondsA, double ratioB) noexcept
{
    ClipPlace out;
    if (! (seconds > 0.0))
        return out;
    const auto ok = [] (double v) { return std::isfinite (v); };
    if (c.followA && followed != nullptr)
    {
        // Over A's clip by percentage of both whole samples (before the tracks: B's seconds A's
        // times B's samples per A's).
        out.start = followed->start;
        out.end = followed->end;
        const double lengthA = followed->end - followed->start;
        out.rate = lengthA == secondsA ? ratioB : ratioB * (secondsA / std::max (1.0e-6, lengthA));
        out.origin = -out.start * out.rate;
        out.on = followed->on;
        return out;
    }
    const double from = ok (c.from) ? std::clamp (c.from, 0.0, seconds) : 0.0;
    const double to = ok (c.to) && c.to > from ? std::min (c.to, seconds) : seconds;
    const double used = std::max (1.0e-6, to - from);
    const double length = ok (c.length) && c.length > 0.0 ? std::clamp (c.length, used / 4.0, used * 4.0) : used;
    out.start = ok (c.start) ? std::max (0.0, c.start) : 0.0;
    out.end = out.start + length;
    out.rate = used / length;
    out.origin = from - out.start * out.rate;
    out.on = true;
    return out;
}

void Instrument::noteOn (int key, int steps, float velocity, int offset) noexcept
{
    // The keys held, newest last (a key pressed again moves to the end).
    {
        int kept = 0;
        for (int i = 0; i < numHeld; ++i)
            if (heldKeys[static_cast<std::size_t> (i)].key != key)
                heldKeys[static_cast<std::size_t> (kept++)] = heldKeys[static_cast<std::size_t> (i)];
        numHeld = kept;
        if (numHeld == static_cast<int> (heldKeys.size()))
        {
            std::copy (heldKeys.begin() + 1, heldKeys.end(), heldKeys.begin());  // the oldest goes
            --numHeld;
        }
        heldKeys[static_cast<std::size_t> (numHeld++)] = { key, steps, velocity };
    }
    Voice* v = numEvents < static_cast<int> (events.size()) ? takeVoice() : nullptr;
    if (v == nullptr)
    {
        ++counters.droppedNotes;
        return;
    }
    InstrumentSettings s = pending;
    if (s.playheadMode == PlayheadMode::hold)
        s.grains.speed = 0.0;  // the playheads stay where they start
    const std::uint64_t seed = 0x5eed0000u + (s.fixedSeed ? 0u : noteCount);
    v->serial = noteCount++;
    v->seed = seed;
    v->grainSeed = seed;
    v->knobStart = s.grains.startSec;
    v->motionClock = 0.0;
    const auto settled = [] (const GrainMotion& m) {
        return m.movesCloud() ? (m.runsFree() ? MotionClock::free : MotionClock::retrig) : m.clock;
    };
    for (std::size_t k = 0; k < v->motionBars.size(); ++k)
    {
        v->motionBars[k] = s.motions[k].barSec;
        v->motionClocks[k] = settled (s.motions[k]);
    }
    v->wholeBar = s.wholeMotion.barSec;
    v->wholeClock = settled (s.wholeMotion);
    // (where the song is as the note sounds: the host lines its output up with the song, the
    // latency left out)
    v->songAt = (motionSong + static_cast<double> (std::max (0, offset))) / asset->sampleRate;
    v->songBar = motionBar + static_cast<double> (std::max (0, offset)) / barSamples();
    // Global sync: where the timeline will be when the note starts (it runs meanwhile if it
    // runs at all now).
    double elapsed = 0.0;
    if (s.playheadMode == PlayheadMode::globalSync)
    {
        const bool runs = s.runFree || noteHeld();
        elapsed = (timeline + (runs ? static_cast<double> (std::max (0, offset) + latencySamples) : 0.0)) / asset->sampleRate;
    }
    Part& a = v->part[0];
    const double sampleSeconds = timelineSeconds (s);  // (the timeline's: the tracks')
    a.layered = layerPrograms (s, asset->numLayers, elapsed, sampleSeconds, a.programs, seed);
    if (elapsed > 0.0)  // the controls' offsets, without the timeline's part
    {
        std::array<GrainProgram, InstrumentSettings::maxLayers> base {};
        layerPrograms (s, asset->numLayers, 0.0, sampleSeconds, base, seed);
        for (std::size_t k = 0; k < base.size(); ++k)
            v->baseOffsets[k] = base[k].offsetSec;
    }
    else
        for (std::size_t k = 0; k < a.programs.size(); ++k)
            v->baseOffsets[k] = a.programs[k].offsetSec;
    a.mainOffset = 0.0;
    if (elapsed > 0.0 && std::isfinite (s.grains.startSec) && std::isfinite (s.grains.speed) && sampleSeconds > 0.0)
    {
        double at = std::fmod (s.grains.startSec + std::max (0.0, s.grains.speed) * elapsed, sampleSeconds);
        if (at < 0.0)
            at += sampleSeconds;
        a.mainOffset = at - s.grains.startSec;
    }
    v->piece = { std::max (0, firstPiece (0)), std::max (0, firstPiece (1)) };
    choosePieces (*v, s, s.grains.startSec + a.mainOffset);
    gapGate (*v, s, s.grains.startSec + a.mainOffset);
    v->gate = v->gateTarget;
    s = atTimeline (s, s.grains.startSec + a.mainOffset);
    setupVoice (*v, key, steps, velocity, s);
    ++counters.notes;
    queue ({ now + std::max (0, offset) + latencySamples, key, true, v });  // its start, in time order
}

namespace
{
// (the bar and the clock not compared: a sounding voice keeps its own)
GrainMotion barless (const GrainMotion& m) noexcept
{
    GrainMotion u = m.used();
    u.barSec = GrainMotion {}.barSec;
    u.clock = GrainMotion {}.clock;
    return u;
}

bool motionsDiffer (const InstrumentSettings& a, const InstrumentSettings& b) noexcept
{
    for (std::size_t k = 0; k < a.motions.size(); ++k)
        if (! (barless (a.motions[k]) == barless (b.motions[k])))
            return true;
    return ! (barless (a.wholeMotion) == barless (b.wholeMotion));
}
} // namespace

void Instrument::noteOff (int key, int offset) noexcept
{
    // The newest key let go while older ones are held: back to the newest of those (it starts
    // again, PRODUCT_SPEC §7: the user's choice of 2026-11-04).
    const bool newest = numHeld > 0 && heldKeys[static_cast<std::size_t> (numHeld - 1)].key == key;
    int kept = 0;
    for (int i = 0; i < numHeld; ++i)
        if (heldKeys[static_cast<std::size_t> (i)].key != key)
            heldKeys[static_cast<std::size_t> (kept++)] = heldKeys[static_cast<std::size_t> (i)];
    numHeld = kept;
    if (newest && numHeld > 0)
    {
        const Held back = heldKeys[static_cast<std::size_t> (numHeld - 1)];
        releaseKey (key, offset);
        noteOn (back.key, back.steps, back.velocity, offset);
        return;
    }
    releaseKey (key, offset);
}

void Instrument::releaseKey (int key, int offset) noexcept
{
    // Only for a note that is, or will be, the current one.
    bool relevant = current != nullptr && current->key == key;
    for (auto& v : voices)
        relevant = relevant || (v->stage == Voice::Stage::waiting && v->key == key);
    if (! relevant)
        return;
    if (numEvents == static_cast<int> (events.size()))
    {
        // No room to wait for its time: release now rather than leave the note hanging.
        startNote ({ now, key, false, nullptr });
        return;
    }
    queue ({ now + std::max (0, offset) + latencySamples, key, false, nullptr });
}

void Instrument::allNotesOff (int offset) noexcept
{
    numHeld = 0;
    jumpPending = false;
    if (numEvents == static_cast<int> (events.size()))
    {
        startNote ({ now, allKeys, false, nullptr });
        return;
    }
    queue ({ now + std::max (0, offset) + latencySamples, allKeys, false, nullptr });
}

void Instrument::reset() noexcept
{
    fog.reset();  // (stage 5e: a jump in the timeline clears the room)
    lastChord = 0;
    strings.reset();
    for (auto& pane : glass)
        pane.reset();
    for (int i = 0; i < Room::maxPanes; ++i)  // (2026-11-09: the panes' other kinds as fresh)
    {
        talkGlass[static_cast<std::size_t> (i)].reset();
        frostGlass[static_cast<std::size_t> (i)].reset();
        shatterGlass[static_cast<std::size_t> (i)].reset();
        shiftGlass[static_cast<std::size_t> (i)].reset();
    }
    numEvents = 0;
    numHeld = 0;
    jumpPending = false;
    for (auto& v : voices)
        if (v != nullptr)
        {
            if (v->stage != Voice::Stage::idle)
                retire (*v);
            v->serial = 0;           // the voices are taken in a fresh instrument's order
            for (Part& p : v->part)
                if (p.asset != nullptr)
                {
                    dropTileFrame (p);
                    p.tiles.forgetHistory();
                }
        }
    current = tail = nullptr;
    restartPending = false;
    nextRestart = nextLive = 0;
    // A render after a reset repeats a fresh one's: the timeline, the free movements' clock and
    // the notes' seeds start over.
    timeline = 0.0;
    motionSong = motionBar = 0.0;
    noteCount = 0;
}

void Instrument::setTimelineSeconds (double seconds) noexcept
{
    if (std::isfinite (seconds) && asset != nullptr)
        timeline = std::max (0.0, seconds) * asset->sampleRate;
}

void Instrument::setSongTime (double seconds, double bars) noexcept
{
    if (std::isfinite (seconds) && std::isfinite (bars) && asset != nullptr)
    {
        motionSong = seconds * asset->sampleRate;
        motionBar = bars;
    }
}

double Instrument::barSamples() const noexcept
{
    const double bar = static_cast<double> (pending.wholeMotion.barSec);
    return (std::isfinite (bar) ? std::max (0.25, bar) : 2.4) * (asset != nullptr ? asset->sampleRate : 48000.0);
}

void Instrument::startNote (const Event& e) noexcept
{
    const double sr = asset->sampleRate;
    if (e.replaces != nullptr)
    {
        // A restart: the new voice takes over the note (its envelope where it is), the old one
        // fades out over the crossfade; unless the note has gone meanwhile.
        restartPending = false;
        Voice* w = e.voice;
        Voice* old = e.replaces;
        if (old != current || old->stage == Voice::Stage::idle || old->stage == Voice::Stage::waiting || old->stage == Voice::Stage::fade)
        {
            retire (*w);
            return;
        }
        w->stage = old->stage;
        w->startAt = e.time;
        w->env = old->env;
        w->fallStep = old->fallStep;
        w->envClock = old->envClock;
        fadeOverlaps (sr);  // (an overlap still fading out from before: quickly now)
        if (e.byPosition)
        {
            // Over the clips' overlap: each by where the playhead is (renderVoice), from here.
            const double u = std::clamp ((timelineNow (*old) - e.fadeFrom) / std::max (1.0e-9, e.fadeTo - e.fadeFrom), 0.0, 1.0);
            w->fadeDir = 1;
            old->fadeDir = -1;
            w->fadeFrom = old->fadeFrom = e.fadeFrom;
            w->fadeTo = old->fadeTo = e.fadeTo;
            w->xfade = u;
            old->xfade = std::min (old->xfade, 1.0 - u);
            w->xfadeStep = old->xfadeStep = 0.0;
        }
        else
        {
            w->xfade = 0.0;
            w->xfadeStep = 1.0 / std::max (1.0, restartFadeSec * sr);
            // (from where it is: one still fading in over an overlap does not jump up first)
            old->xfadeStep = -std::max (old->xfade, 1.0e-3) / std::max (1.0, restartFadeOut (*w) * sr);  // it goes when its crossfade ends
            old->fadeDir = 0;
        }
        old->envFollows = old->stage == Voice::Stage::sounding;  // its envelope runs on meanwhile (a release, too)
        old->stage = Voice::Stage::fade;
        current = w;
        ++counters.restarts;
        return;
    }
    if (e.on)
    {
        Voice* v = e.voice;
        fadeOverlaps (sr);  // (a new note: an overlap fading out goes quickly)
        if (tail != nullptr && tail != v && tail->stage != Voice::Stage::idle)
        {
            // Within 15 ms, or sooner if its own release ends sooner.
            const double fadeStep = tail->env / std::max (1.0, fadeOutSec * sr);
            tail->fallStep = tail->stage == Voice::Stage::release ? std::max (tail->fallStep, fadeStep) : fadeStep;
            tail->stage = Voice::Stage::fade;
        }
        tail = nullptr;
        if (current != nullptr && current != v && current->stage != Voice::Stage::idle)
        {
            if (current->stage == Voice::Stage::sounding)
                releaseVoice (*current);
            tail = current;
        }
        v->stage = Voice::Stage::sounding;
        v->startAt = e.time;
        current = v;
    }
    else if (current != nullptr && (current->key == e.key || e.key == allKeys) && current->stage == Voice::Stage::sounding)
    {
        releaseVoice (*current);
        // (the clip it crossfades from over an overlap: released too)
        for (auto& o : voices)
            if (o.get() != current && o->fadeDir < 0 && o->stage == Voice::Stage::fade && o->envFollows)
            {
                o->envFollows = false;
                releaseVoice (*o);
                o->stage = Voice::Stage::fade;
            }
    }
}

void Instrument::fadeOverlaps (double sr) noexcept
{
    for (auto& o : voices)
        if (o->fadeDir < 0 && o->stage != Voice::Stage::idle && o->stage != Voice::Stage::waiting)
        {
            o->fadeDir = 0;
            o->xfadeStep = -1.0 / std::max (1.0, restartFadeSec * sr);
        }
}

void Instrument::releaseVoice (Voice& v) noexcept
{
    v.stage = Voice::Stage::release;
    v.fallStep = v.env / std::max (1.0, v.settings.releaseSec * asset->sampleRate);
    if (v.settings.freezeOnRelease && ! v.frozen)
        freezeVoice (v);
}

void Instrument::freezeVoice (Voice& v) noexcept
{
    // As applyLive with the playheads at speed 0 (each stands where it reads), for this voice's
    // own settings (the controls may have moved on for a newer note).
    v.frozen = true;
    if (v.pendingFills.load (std::memory_order_acquire) > 0)
        return;  // (applyLive freezes the current one later; a tail this early is rare)
    InstrumentSettings s = v.settings;
    s.grains.speed = 0.0;
    const int layers = std::min (asset->numLayers, InstrumentSettings::maxLayers);
    std::array<GrainProgram, InstrumentSettings::maxLayers> next {};
    layerPrograms (s, layers, 0.0, timelineSeconds (s), next, v.seed);
    if (v.part[1].on && ! v.part[0].curves.on())
        for (int k = 0; k < layers; ++k)
            next[static_cast<std::size_t> (k)].keep = 1.0f - mixOf (s, k);
    applyChanges (v, s, next, layers);
}

void Instrument::setSettings (const InstrumentSettings& settings) noexcept
{
    pending = settings;
    pending.chordHeld = chordHeld;
    pending.hitShiftB = 0.0;
    if (settings.positionOnHits && asset != nullptr && std::isfinite (settings.grains.startSec))
    {
        // (each track on its own hits: A's start, B as far after it as its own hit is)
        const double t = settings.grains.startSec;
        const double a = hitAtOrBefore (settings, t, 0);
        pending.grains.startSec = a;
        if (assetB != nullptr)
            pending.hitShiftB = hitAtOrBefore (settings, t, 1) - a;
    }
}

void Instrument::setChord (std::uint16_t pitchClasses) noexcept
{
    chordHeld = static_cast<std::uint16_t> (pitchClasses & 0x0fffu);
    pending.chordHeld = chordHeld;
    numChordNotes = 0;
}

void Instrument::setChordNotes (const int* notes, int count) noexcept
{
    std::uint16_t pcs = 0;
    int n = 0;
    for (int i = 0; i < count && notes != nullptr && n < maxChordNotes; ++i)
        if (notes[i] >= 0 && notes[i] <= 127)
        {
            chordNotes[static_cast<std::size_t> (n++)] = notes[i];
            pcs = static_cast<std::uint16_t> (pcs | (1u << (notes[i] % 12)));
        }
    std::sort (chordNotes.begin(), chordNotes.begin() + n);  // (ascending, whatever order they came in)
    chordHeld = pcs;
    pending.chordHeld = chordHeld;
    numChordNotes = n;
}

std::array<std::int8_t, 3> Instrument::prismCopies (int key, int steps, std::uint16_t held) const noexcept
{
    std::array<std::int8_t, 3> copies {};
    if (asset == nullptr)
        return copies;
    const auto fold = [] (int semis) {
        while (semis > 36)
            semis -= 12;
        while (semis < -36)
            semis += 12;
        return static_cast<std::int8_t> (semis);
    };
    // As voiced: the chord input's notes from the note as it sounds (its own pitch class left out).
    if ((held & 0x0fffu) != 0u && numChordNotes > 0)
    {
        const int sounding = snapMidi (static_cast<double> (key), asset->key);
        int picked[maxChordNotes] {};
        int n = 0;
        for (int i = 0; i < numChordNotes; ++i)
            if (((chordNotes[static_cast<std::size_t> (i)] - sounding) % 12 + 12) % 12 != 0)
                picked[n++] = chordNotes[static_cast<std::size_t> (i)] - sounding;
        if (n > 0)
        {
            const int from = std::max (0, n - 3);  // (the highest three)
            const int used = n - from;
            for (int c = 0; c < 3; ++c)  // (fewer than three: theirs an octave up)
                copies[static_cast<std::size_t> (c)] = fold (picked[from + c % used] + 12 * (c / used));
            return copies;
        }
    }
    // The chord's pitch classes above the note; fewer than three: its octave, then theirs an octave up.
    int semis[maxChordNotes] {};
    int n = chordAbove (steps, chordOf (steps, held), semis);
    if (n < 2)  // (nothing held but the note's own: the key's triad, not three octaves on each other)
        n = chordAbove (steps, chordOf (steps, 0), semis);
    int c = 0;
    for (int i = 1; i < n && c < 3; ++i)
        copies[static_cast<std::size_t> (c++)] = static_cast<std::int8_t> (semis[i]);
    if (c < 3)
        copies[static_cast<std::size_t> (c++)] = 12;
    for (int i = 1; i < n && c < 3; ++i)
        copies[static_cast<std::size_t> (c++)] = static_cast<std::int8_t> (semis[i] + 12);
    while (c < 3)
        copies[static_cast<std::size_t> (c++)] = 12;
    return copies;
}

std::uint16_t Instrument::chordOf (int steps, std::uint16_t held) const noexcept
{
    if (asset == nullptr)
        return 0;
    const auto pcOf = [this] (int s) { return ((asset->key.rootPc + degreeOffset (s, asset->key)) % 12 + 12) % 12; };
    held &= 0x0fffu;
    if (held != 0u)
        return static_cast<std::uint16_t> (held | (1u << pcOf (steps)));
    return static_cast<std::uint16_t> ((1u << pcOf (steps)) | (1u << pcOf (steps + 2)) | (1u << pcOf (steps + 4)));
}

int Instrument::chordAbove (int steps, std::uint16_t chord, int* semis) const noexcept
{
    if (asset == nullptr)
        return 0;
    const int root = ((asset->key.rootPc + degreeOffset (steps, asset->key)) % 12 + 12) % 12;
    int n = 0;
    for (int up = 0; up < 12 && n < maxChordNotes; ++up)
        if (((chord >> ((root + up) % 12)) & 1u) != 0u || up == 0)
            semis[n++] = up;
    return n;
}

void Instrument::withChord (const Voice& v, const InstrumentSettings& s, std::array<LayerParticle, InstrumentSettings::maxLayers>* particles,
                            std::array<LayerMaterial, InstrumentSettings::maxLayers>* materials) const noexcept
{
    const std::uint16_t chord = chordOf (v.steps, s.chordHeld);
    if (particles != nullptr)
    {
        const auto copies = prismCopies (v.key, v.steps, s.chordHeld);
        for (auto& q : *particles)
            if (q.prism == PrismChord::chord)
                q.chordSemis = copies;
    }
    if (materials != nullptr)
        for (auto& m : *materials)
        {
            // (in chord: the chord's; 2026-11-25: with the partials snapped to the chord, its notes are where they are)
            const std::uint16_t snapped = snapChordOf (v.steps, s);
            m.chordPcs = ! m.excites() ? static_cast<std::uint16_t> (0) : m.exciteInChord ? chord : snapped;
        }
}

void Instrument::chordTones (const Voice& v, Part& p, const InstrumentSettings& s) const noexcept
{
    // The glitches in chord: runs up and down through the chord's notes, and its notes above the note.
    int semis[maxChordNotes] {};
    const int n = chordAbove (v.steps, chordOf (v.steps, s.chordHeld), semis);
    std::array<float, placement::fallMostSteps + 1> rise {}, fall {};
    std::array<float, maxChordNotes> notes {};
    for (int j = 0; j <= placement::fallMostSteps && n > 0; ++j)
    {
        rise[static_cast<std::size_t> (j)] = static_cast<float> (semis[j % n] + 12 * (j / n));
        const int down = (n - j % n) % n;  // (j notes down: the chord's from the top, an octave lower each time round)
        fall[static_cast<std::size_t> (j)] = static_cast<float> (semis[down] - 12 * ((j + n - 1) / n));
    }
    for (int i = 0; i < n; ++i)
        notes[static_cast<std::size_t> (i)] = static_cast<float> (semis[i]);
    p.time.setChordTones (rise.data(), fall.data(), notes.data(), n);
}

std::uint16_t Instrument::tunePcsOf (std::uint16_t snapChord) const noexcept
{
    if (snapChord != 0u)
        return snapChord;
    return asset != nullptr ? noisetune::scalePcs (asset->key) : static_cast<std::uint16_t> (0);
}

std::uint16_t Instrument::snapChordOf (int steps, const InstrumentSettings& s) const noexcept
{
    return s.snapToChord && (s.chordHeld & 0x0fffu) != 0u ? chordOf (steps, s.chordHeld) : static_cast<std::uint16_t> (0);
}

bool Instrument::hasHits (const InstrumentSettings& s, int track) const noexcept
{
    for (int piece = 0; piece < maxPieces; ++piece)
        if (const SlotAsset* a = pieceAsset (track, piece); a != nullptr && ! a->hits.empty() && clipOf (clipSlot (track, piece), s).on)
            return true;
    return false;
}

double Instrument::hitAtOrBefore (const InstrumentSettings& s, double t, int only) const noexcept
{
    if (! std::isfinite (t))
        return t;
    constexpr double slack = 0.005;  // (a start a little before a hit is that hit's)
    double best = -1.0, first = -1.0;
    for (int track = 0; track < 2; ++track)
        for (int piece = 0; piece < maxPieces && (only < 0 || only == track); ++piece)
        {
            const SlotAsset* a = pieceAsset (track, piece);
            if (a == nullptr || a->hits.empty())
                continue;
            const ClipPlace place = clipOf (clipSlot (track, piece), s);
            if (! place.on || ! (place.rate > 0.0))
                continue;
            // (a hit at the sample's second h is at timeline (h - origin) / rate, inside the clip)
            const auto timelineOf = [&place] (float h) { return (static_cast<double> (h) - place.origin) / place.rate; };
            const auto firstIn = std::lower_bound (a->hits.begin(), a->hits.end(), static_cast<float> (place.origin + place.rate * place.start));
            if (firstIn == a->hits.end() || timelineOf (*firstIn) > place.end)
                continue;
            if (first < 0.0 || timelineOf (*firstIn) < first)
                first = timelineOf (*firstIn);
            const double until = std::min (t + slack, place.end);
            if (until < place.start)
                continue;  // (t before this clip: none of its hits is at or before it)
            const auto after = std::upper_bound (a->hits.begin(), a->hits.end(), static_cast<float> (place.origin + place.rate * until));
            if (after > firstIn)
                best = std::max (best, timelineOf (*(after - 1)));
        }
    return best >= 0.0 ? best : first >= 0.0 ? first : t;
}

double Instrument::hitAfter (const InstrumentSettings& s, double t, int only, bool* found) const noexcept
{
    constexpr double slack = 0.005;
    double best = timelineSeconds (s);
    if (found != nullptr)
        *found = false;
    if (! std::isfinite (t))
        return best;
    for (int track = 0; track < 2; ++track)
        for (int piece = 0; piece < maxPieces && (only < 0 || only == track); ++piece)
        {
            const SlotAsset* a = pieceAsset (track, piece);
            if (a == nullptr || a->hits.empty())
                continue;
            const ClipPlace place = clipOf (clipSlot (track, piece), s);
            if (! place.on || ! (place.rate > 0.0) || t + slack >= place.end)
                continue;
            const double from = std::max (t + slack, place.start);
            const auto next = std::upper_bound (a->hits.begin(), a->hits.end(), static_cast<float> (place.origin + place.rate * from));
            if (next == a->hits.end())
                continue;
            const double at = (static_cast<double> (*next) - place.origin) / place.rate;
            if (at <= place.end && at < best)
            {
                best = at;
                if (found != nullptr)
                    *found = true;
            }
        }
    return best;
}

void Instrument::jumpToStart() noexcept
{
    // Only for a note that sounds (else the first note after would start with a restart).
    jumpPending = current != nullptr && (current->stage == Voice::Stage::sounding || current->stage == Voice::Stage::release);
}

void Instrument::setPitchBend (int scaleSteps, float semitones) noexcept
{
    semitones = std::isfinite (semitones) ? std::clamp (semitones, -48.0f, 48.0f) : 0.0f;
    scaleSteps = std::clamp (scaleSteps, -48, 48);
    if (scaleSteps == bendSteps && semitones == bendSemitones)
        return;
    bendSteps = scaleSteps;
    bendSemitones = semitones;
    for (auto& v : voices)
        if (v != nullptr && v->stage != Voice::Stage::idle)
            for (Part& p : v->part)
                if (p.on)
                {
                    if (p.useTiles)
                        setTilesBend (p);
                    // (not while helpers fill its streams: renderVoice applies it once they are done)
                    if (p.useTime && v->pendingFills.load (std::memory_order_acquire) == 0)
                    {
                        p.time.setBend (bendSteps, bendSemitones);
                        p.timeBendSteps = bendSteps;
                        p.timeBendSemitones = bendSemitones;
                    }
                }
}

double Instrument::followRatio (int steps, float follow) const noexcept
{
    const float amount = std::isfinite (follow) ? std::clamp (follow, 0.0f, 1.0f) : 0.0f;
    if (amount <= 0.0f || steps == 0)
        return 1.0;
    const int shift = diatonicShiftSemitones (asset->key.rootPc, steps, asset->key);
    return std::exp2 (amount * shift / 12.0);
}

void Instrument::setupFilter (Voice& v, const InstrumentSettings& s) noexcept
{
    v.filter = s.filter;
    if (s.filter == InstrumentSettings::Filter::off)
        return;
    const double sr = asset->sampleRate;
    const auto finite = [] (double x, double otherwise) { return std::isfinite (x) ? x : otherwise; };
    double hz = std::clamp (finite (s.filterHz, 20000.0), 20.0, 20000.0);
    hz *= std::exp2 (std::clamp (finite (s.filterKeyTrack, 0.0), -2.0, 2.0) * (v.key - 60) / 12.0);
    hz *= std::exp2 (-4.0 * std::clamp (finite (s.filterVelocity, 0.0), 0.0, 1.0) * (1.0 - std::clamp (static_cast<double> (v.velocity), 0.0, 1.0)));
    hz = std::clamp (hz, 20.0, 0.45 * sr);
    const double g = std::tan (3.141592653589793 * hz / sr);
    const double q = 0.7071 * std::pow (25.0 / 0.7071, std::clamp (finite (s.filterResonance, 0.0), 0.0, 1.0));  // Butterworth .. 25
    const double k = 1.0 / q;
    const double a1 = 1.0 / (1.0 + g * (g + k));
    v.fa1 = static_cast<float> (a1);
    v.fa2 = static_cast<float> (g * a1);
    v.fa3 = static_cast<float> (g * g * a1);
    v.fk = static_cast<float> (k);
}

bool Instrument::timeReady (Voice& v) noexcept
{
    const Timed timed (counters.readyMs);
    if (waitForFills)
    {
        while (v.pendingFills.load (std::memory_order_acquire) > 0)
            if (workers == nullptr || ! workers->runOne())
                std::this_thread::yield();
        return true;
    }
    if (fillDelay > 0 && now - v.startAt < fillDelay)
        return false;
    // Wait while this call's budget lasts, helping with the fills meanwhile (a frame at a time:
    // a whole fill job would overrun a small block).
    while (v.pendingFills.load (std::memory_order_acquire) > 0)
    {
        if (ticksNow() >= waitDeadline)
            return false;
        if (! helpFills (waitDeadline))
            relax();
    }
    return true;
}

// Level gains (K9) of a part with every layer on the main playhead.
void Instrument::partLevels (const Voice& v, const Part& p, float& time, float& tiles) const noexcept
{
    time = tiles = 1.0f;
    if (! levels)
        return;
    if (p.layered)
    {
        layeredLevels (v, p, time, tiles);
        return;
    }
    const GrainSettings& g = p.grains;
    const double share = p.shares->share (g.startSec + g.speed * static_cast<double> (v.age) / p.asset->sampleRate,
                                          (std::isfinite (g.spraySec) ? std::min (10.0, std::max (0.0, g.spraySec)) : 0.0) + 0.1,
                                          v.steps != 0 || v.settings.snapStrength > 0.0f);
    time = static_cast<float> (std::min (maxLevelGain, 1.0 / std::sqrt (std::max (p.timePower.factor (p.time.classic() ? 1.0 : share), 1e-9))));
    tiles = static_cast<float> (std::min (maxLevelGain, 1.0 / std::sqrt (share)));
}

void Instrument::renderVoice (Voice& v, float* left, float* right, int count) noexcept
{
    if (v.stage == Voice::Stage::idle || v.stage == Voice::Stage::waiting)
        return;
    const double sr = asset->sampleRate;
    if (v.fadeDir != 0)
    {
        // Over a clips' overlap: in (or out) as far as its playhead has gone through it, eased
        // over this call.
        const double u = std::clamp ((timelineNow (v) - v.fadeFrom) / std::max (1.0e-9, v.fadeTo - v.fadeFrom), 0.0, 1.0);
        const double target = v.fadeDir > 0 ? u : 1.0 - u;
        if (v.fadeDir > 0 && v.xfade >= 1.0 && u >= 1.0)
        {
            v.fadeDir = 0;  // (all of it now)
            v.xfadeStep = 0.0;
        }
        else
            v.xfadeStep = (target - v.xfade) / std::max (1, count);
        if (v.fadeDir < 0 && target <= 0.0 && v.xfade <= 0.0)
            v.xfadeStep = -1.0;  // (gone: retired below)
    }
    const double gateStep = 1.0 / std::max (1.0, restartFadeSec * sr);
    bool timeOn[2] {}, transientsOn[2] {};
    for (int i = 0; i < 2; ++i)
    {
        Part& p = v.part[i];
        if (! p.on)
            continue;
        // The time-domain part: from when its streams are filled.
        if (p.useTime)
        {
            if (! p.timeStarted && timeReady (v))
            {
                p.timeStarted = true;
                if (v.fillAsked != 0)
                {
                    // (the fills are done: their timing is in, published by the count reaching 0)
                    const double tick = static_cast<double> (std::chrono::steady_clock::period::num) / std::chrono::steady_clock::period::den * 1000.0;
                    const double wall = static_cast<double> (v.fillDone.load (std::memory_order_relaxed) - v.fillAsked) * tick;
                    ++counters.fills;
                    counters.fillWallMs += wall;
                    counters.worstFillWallMs = std::max (counters.worstFillWallMs, wall);
                    counters.fillWorkMs += static_cast<double> (v.fillWork.load (std::memory_order_relaxed)) * tick;
                    v.fillAsked = 0;
                }
                if (now > v.startAt)
                {
                    p.timeFade = 0.0;
                    if (i == 0)
                    {
                        ++counters.lateNotes;
                        counters.worstLateMs = std::max (counters.worstLateMs, static_cast<double> (now - v.startAt) * 1000.0 / sr);
                    }
                }
            }
            if (p.timeStarted)
            {
                if (p.timeBendSteps != bendSteps || p.timeBendSemitones != bendSemitones)
                {
                    p.time.setBend (bendSteps, bendSemitones);  // (a bend that came while its streams were filled)
                    p.timeBendSteps = bendSteps;
                    p.timeBendSemitones = bendSemitones;
                }
                std::fill_n (timeBuffer[i][0].data(), count, 0.0f);
                std::fill_n (timeBuffer[i][1].data(), count, 0.0f);
                if (const unsigned active = room::activeSends (v.settings.room); active != 0u)  // (stage 5e: the grains' sends, of the objects that are on)
                {
                    float* sends[2 * room::numSends];
                    for (int k = 0; k < room::numSends; ++k)
                        for (int c = 0; c < 2; ++c)
                        {
                            const bool on = ((active >> k) & 1u) != 0u;
                            if (on)
                                std::fill_n (timeSend[i][k][c].data(), count, 0.0f);
                            sends[2 * k + c] = on ? timeSend[i][k][c].data() : nullptr;
                        }
                    p.time.setSendOutputs (sends);
                }
                else
                    p.time.setSendOutputs (nullptr);
                p.time.render (timeBuffer[i][0].data(), timeBuffer[i][1].data(), count);
                timeOn[i] = true;
            }
        }
        // The transient part: always on time.
        transientsOn[i] = p.grouped ? p.transientGroups.active() : p.transients.active();
        if (transientsOn[i])
        {
            std::fill_n (transientBuffer[i][0].data(), count, 0.0f);
            std::fill_n (transientBuffer[i][1].data(), count, 0.0f);
            if (p.grouped)
                p.transientGroups.render (transientBuffer[i][0].data(), transientBuffer[i][1].data(), count);
            else
                p.transients.render (transientBuffer[i][0].data(), transientBuffer[i][1].data(), count);
            // (2026-11-26) Tune noise: the attacks rung on its notes
            p.attackTune.set (v.noiseTune, v.tunePcs);
            p.attackTune.process (transientBuffer[i][0].data(), transientBuffer[i][1].data(), count);
        }
    }
    const double attack = std::max (1.0, v.settings.attackSec * sr), decay = std::max (1.0, v.settings.decaySec * sr);
    const double sustain = std::clamp (static_cast<double> (v.settings.sustain), 0.0, 1.0);
    const double fadeStep = 1.0 / std::max (1.0, lateFadeSec * sr);
    const unsigned active = room::activeSends (v.settings.room);  // (stage 5e: the sends of the objects that are on)
    const bool sending = active != 0u;
    for (int i = 0; i < count; ++i)
    {
        // Envelope.
        if (v.xfadeStep < 0.0 && v.xfade <= 0.0 && (v.fadeDir == 0 || v.xfadeStep <= -1.0))
        {
            retire (v);  // crossfaded out (a restart took over)
            break;
        }
        if (v.stage == Voice::Stage::sounding || (v.stage == Voice::Stage::fade && v.envFollows))
        {
            const auto a = static_cast<double> (v.envClock);
            v.env = a < attack ? a / attack : a < attack + decay ? 1.0 - (1.0 - sustain) * (a - attack) / decay : sustain;
        }
        else
        {
            v.env = std::max (0.0, v.env - v.fallStep);
            if (v.env <= 0.0)
            {
                retire (v);
                break;
            }
        }
        float l = 0.0f, r = 0.0f;
        float sl[room::numSends] {}, sr[room::numSends] {};  // (stage 5e) the sends, as l and r
        for (int k = 0; k < 2; ++k)
        {
            Part& p = v.part[k];
            if (! p.on)
                continue;
            float pl = 0.0f, pr = 0.0f;
            float psl[room::numSends] {}, psr[room::numSends] {};
            if (transientsOn[k])
            {
                pl = transientBuffer[k][0][static_cast<std::size_t> (i)];
                pr = transientBuffer[k][1][static_cast<std::size_t> (i)];
            }
            // Level gains (K9): new targets every levelStep samples of the note, from where the
            // playheads are then, ramped to over the next levelStep samples (the same whatever the
            // block size).
            if (v.age % levelStep == 0)
            {
                float time, tiles;
                partLevels (v, p, time, tiles);
                if (v.age == 0)
                {
                    p.levelTime = time;
                    p.levelTiles = tiles;
                }
                p.stepTime = (time - p.levelTime) / levelStep;
                p.stepTiles = (tiles - p.levelTiles) / levelStep;
            }
            p.levelTime += p.stepTime;
            p.levelTiles += p.stepTiles;
            const float levelT = p.levelTime, levelS = p.levelTiles;
            if (timeOn[k])
            {
                const auto g = static_cast<float> (v.gainTime * p.timeFade) * levelT * (timePart ? 1.0f : 0.0f);
                pl += timeBuffer[k][0][static_cast<std::size_t> (i)] * g;
                pr += timeBuffer[k][1][static_cast<std::size_t> (i)] * g;
                if (sending)
                    for (int b = 0; b < room::numSends; ++b)
                        if ((active >> b) & 1u)
                    {
                        psl[b] += timeSend[k][b][0][static_cast<std::size_t> (i)] * g;
                        psr[b] += timeSend[k][b][1][static_cast<std::size_t> (i)] * g;
                    }
                p.timeFade = std::min (1.0, p.timeFade + fadeStep);
            }
            if (p.useTiles)
            {
                if (p.tileRead >= p.asset->hop)
                    takeTileFrame (p);
                const float tilesGain = v.gainTiles * levelS * (tilesPart ? 1.0f : 0.0f);
                pl += p.tileOut[0][static_cast<std::size_t> (p.tileRead)] * tilesGain;
                pr += p.tileOut[1][static_cast<std::size_t> (p.tileRead)] * tilesGain;
                if (sending)
                    for (int b = 0; b < room::numSends; ++b)
                        if ((active >> b) & 1u)
                    {
                        psl[b] += p.tileSendOut[b][0][static_cast<std::size_t> (p.tileRead)] * tilesGain;
                        psr[b] += p.tileSendOut[b][1][static_cast<std::size_t> (p.tileRead)] * tilesGain;
                    }
                ++p.tileRead;
            }
            l += pl * p.gain;
            r += pr * p.gain;
            if (sending)
                for (int b = 0; b < room::numSends; ++b)
                    if ((active >> b) & 1u)
                {
                    sl[b] += psl[b] * p.gain;
                    sr[b] += psr[b] * p.gain;
                }
        }
        if (v.filter != InstrumentSettings::Filter::off)
        {
            float* io[2] = { &l, &r };
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = *io[ch];
                const float v3 = x - v.ic2[ch];
                const float v1 = v.fa1 * v.ic1[ch] + v.fa2 * v3;
                const float v2 = v.ic2[ch] + v.fa2 * v.ic1[ch] + v.fa3 * v3;
                v.ic1[ch] = 2.0f * v1 - v.ic1[ch];
                v.ic2[ch] = 2.0f * v2 - v.ic2[ch];
                switch (v.filter)
                {
                    case InstrumentSettings::Filter::lowPass: *io[ch] = v2; break;
                    case InstrumentSettings::Filter::highPass: *io[ch] = x - v.fk * v1 - v2; break;
                    case InstrumentSettings::Filter::bandPass: *io[ch] = v.fk * v1; break;  // (unity at the centre)
                    case InstrumentSettings::Filter::notch: *io[ch] = x - v.fk * v1; break;
                    case InstrumentSettings::Filter::off: break;
                }
            }
            // (stage 5e) the sends through the same filter, each with its own state
            for (int b = 0; b < room::numSends && sending; ++b)
            {
                if (((active >> b) & 1u) == 0u)
                    continue;
                float* sio[2] = { &sl[b], &sr[b] };
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float x = *sio[ch];
                    const float v3 = x - v.sic2[b][ch];
                    const float v1 = v.fa1 * v.sic1[b][ch] + v.fa2 * v3;
                    const float v2 = v.sic2[b][ch] + v.fa2 * v.sic1[b][ch] + v.fa3 * v3;
                    v.sic1[b][ch] = 2.0f * v1 - v.sic1[b][ch];
                    v.sic2[b][ch] = 2.0f * v2 - v.sic2[b][ch];
                    switch (v.filter)
                    {
                        case InstrumentSettings::Filter::lowPass: *sio[ch] = v2; break;
                        case InstrumentSettings::Filter::highPass: *sio[ch] = x - v.fk * v1 - v2; break;
                        case InstrumentSettings::Filter::bandPass: *sio[ch] = v.fk * v1; break;
                        case InstrumentSettings::Filter::notch: *sio[ch] = x - v.fk * v1; break;
                        case InstrumentSettings::Filter::off: break;
                    }
                }
            }
        }
        const double xfade = v.xfade >= 1.0 ? 1.0 : std::sin (v.xfade * halfPi);  // sin^2 + cos^2: equal power
        if (v.gate != v.gateTarget)
            v.gate = v.gate < v.gateTarget ? std::min (v.gateTarget, v.gate + gateStep) : std::max (v.gateTarget, v.gate - gateStep);
        const auto gain = static_cast<float> (v.env * v.level * xfade * v.gate);
        left[i] += l * gain;
        right[i] += r * gain;
        if (sending)
            for (int b = 0; b < room::numSends; ++b)
                if ((active >> b) & 1u)
            {
                roomSend[b][0][static_cast<std::size_t> (i)] += sl[b] * gain;
                roomSend[b][1][static_cast<std::size_t> (i)] += sr[b] * gain;
            }
        if (v.xfadeStep != 0.0)
            v.xfade = std::clamp (v.xfade + v.xfadeStep, 0.0, 1.0);
        ++v.age;
        ++v.envClock;
    }
}

// Level gains (K9) with the layers' playheads apart: every layer is given its fair part of the
// source's power where it reads (its own energy over the share there: the layers' overlap
// spread over them), g^2 E / share. The tiles keep the layers' powers (g^2 E each); the
// time-domain grains give apart x g^2 E per layer, plus, for the layers that read alike (one
// playhead), alike x their energy summed in amplitude: their own plus the overlap between them,
// estimated as the whole overlap times the square of their part of the layers' energy (all the
// layers: all of it, the gains of the one-playhead case; one layer: none). (A thinned layer,
// A/B, gives its keep of all this: its share of the mix.)
void Instrument::layeredLevels (const Voice& v, const Part& pt, float& time, float& tiles) const noexcept
{
    time = tiles = 1.0f;
    const SlotAsset& a = *pt.asset;
    const int layers = std::min (a.numLayers, InstrumentSettings::maxLayers);
    const GrainSettings& g = pt.grains;
    const double outSec = static_cast<double> (v.age) / a.sampleRate;
    const double spray = std::isfinite (g.spraySec) ? std::min (10.0, std::max (0.0, g.spraySec)) : 0.0;
    const bool moved = v.steps != 0 || v.settings.snapStrength > 0.0f;
    const double sampleSeconds = static_cast<double> (a.numSamples) / a.sampleRate;
    double each[InstrumentSettings::maxLayers] {};
    double target = 0.0, timeActual = 0.0, tilesActual = 0.0;
    for (int k = 0; k < layers; ++k)
    {
        if (pt.groupOf[static_cast<std::size_t> (k)] != k)
            continue;  // the first layer of a playhead stands for its group
        const GrainProgram& p = pt.programs[static_cast<std::size_t> (k)];
        const double at = g.startSec + p.offsetSec + g.speed * p.speedScale * outSec;
        if ((p.offsetSec != 0.0 || p.speedScale != 1.0) && (at < 0.0 || at > sampleSeconds))
            continue;  // a playhead of its own outside the sample: silent there (TileEngine)
        double frame = 0.0, all = 0.0;
        if (! pt.shares->energies (at, spray * p.sprayScale + 0.1, moved, frame, all, each))
        {
            // No level tables: as the one-playhead case without them (share 1).
            time = static_cast<float> (std::min (maxLevelGain, 1.0 / std::sqrt (std::max (pt.timePower.factor (1.0), 1e-9))));
            tiles = 1.0f;
            return;
        }
        const double share = frame > 1e-20 ? std::clamp (all / frame, 0.05, 1.0) : 1.0;
        double held = 0.0, members = 0.0, apart = 0.0, alike = 0.0;
        for (int j = k; j < layers; ++j)
            if (pt.groupOf[static_cast<std::size_t> (j)] == k)
            {
                const auto gain = static_cast<double> (pt.programs[static_cast<std::size_t> (j)].gain);
                const double e = gain * gain * each[j];
                held += e;
                members += each[j];
                apart += e * pt.layerPower[static_cast<std::size_t> (j)].apart;
                alike += e * pt.layerPower[static_cast<std::size_t> (j)].alike;
            }
        const double part = all > 1e-30 ? members / all : 0.0;
        target += held / share;
        timeActual += apart + alike * (1.0 + (1.0 / share - 1.0) * part * part);
        tilesActual += held;
    }
    if (timeActual > 1e-30)
        time = static_cast<float> (std::min (maxLevelGain, std::sqrt (target / timeActual)));
    if (tilesActual > 1e-30)
        tiles = static_cast<float> (std::min (maxLevelGain, std::sqrt (target / tilesActual)));
}

// How long the voice a restart replaces fades out: the crossfade's 30 ms, or, where the new
// voice has spectral tiles, a whole FFT window (its overlap-add takes that long to fill: the
// tiles would be heard quieter all along a scrub restarting every 40 ms).
double Instrument::restartFadeOut (const Voice& newVoice) const noexcept
{
    return newVoice.part[0].useTiles ? std::max (restartFadeSec, static_cast<double> (asset->fftSize) / asset->sampleRate) : restartFadeSec;
}

// The sounding note follows the controls (see setSettings). Real-time safe.
void Instrument::applyLive (Voice& v) noexcept
{
    const double sr = asset->sampleRate;
    InstrumentSettings s = pending;
    if (s.playheadMode == PlayheadMode::hold || v.frozen)
        s.grains.speed = 0.0;
    s = atTimeline (s, timelineNow (v));
    Part& a = v.part[0];
    Part& b = v.part[1];
    if (s.filter != v.settings.filter || s.filterHz != v.settings.filterHz || s.filterResonance != v.settings.filterResonance
        || s.filterKeyTrack != v.settings.filterKeyTrack || s.filterVelocity != v.settings.filterVelocity)
    {
        if (s.filter != v.settings.filter)
            for (int ch = 0; ch < 2; ++ch)
                v.ic1[ch] = v.ic2[ch] = 0.0f;
        setupFilter (v, s);
        v.settings.filter = s.filter;
        v.settings.filterHz = s.filterHz;
        v.settings.filterResonance = s.filterResonance;
        v.settings.filterKeyTrack = s.filterKeyTrack;
        v.settings.filterVelocity = s.filterVelocity;
    }
    v.settings.width = s.width;
    // The envelope, at once (a release under way goes on at the new rate); the parts' gains.
    v.settings.attackSec = s.attackSec;
    v.settings.decaySec = s.decaySec;
    v.settings.sustain = s.sustain;
    if (s.releaseSec != v.settings.releaseSec)
    {
        v.settings.releaseSec = s.releaseSec;
        if (v.stage == Voice::Stage::release)
            v.fallStep = v.env / std::max (1.0, (std::isfinite (s.releaseSec) ? std::max (0.0, s.releaseSec) : 0.5) * sr);
    }
    a.gain = partGain (0, v.piece[0], s);
    b.gain = partGain (1, v.piece[1], s);
    // The tracks (2026-11-07): a clip over, the next one (a new voice, crossfaded); the next one
    // overlapping this one, crossfaded over the overlap; between clips, silent.
    bool nextClip = false;
    {
        const double t = timelineNow (v);
        gapGate (v, s, t);
        for (int track = 0; track < (assetB != nullptr ? 2 : 1) && ! nextClip; ++track)
        {
            const int cur = v.piece[static_cast<std::size_t> (track)];
            const int at = pieceAt (track, s, t, cur);
            if (at < 0)
                continue;  // (no clip of it here: as it is)
            if (at != cur)
            {
                nextClip = true;
                continue;
            }
            if (v.fadeDir != 0)
                continue;  // (one overlap at a time)
            const ClipPlace here = clipOf (clipSlot (track, cur), s);
            for (int q = 0; q < maxPieces; ++q)
                if (const ClipPlace c = clipOf (clipSlot (track, q), s);
                    q != cur && c.covers (t) && c.start > here.start && std::min (here.end, c.end) - c.start > overlapLeastSec)
                {
                    // Over the overlap; a clip within this one: in over its first quarter (30 ms
                    // .. 1 s), and back to this one at its end (a restart).
                    const double to = c.end < here.end ? c.start + std::clamp (0.25 * (c.end - c.start), 0.03, 1.0) : here.end;
                    if (startOverlap (v, track, q, c.start, to))
                        return;
                    break;
                }
        }
    }
    // The layers' playheads as the controls make them now (with the note's random draws), and
    // with B: each kept with its share (B's from A's, as at the start).
    const int layers = std::min (asset->numLayers, InstrumentSettings::maxLayers);
    std::array<GrainProgram, InstrumentSettings::maxLayers> next {};
    layerPrograms (s, layers, 0.0, timelineSeconds (s), next, v.seed);
    const bool classic = a.curves.on();
    bool wantB = false;
    if (assetB != nullptr)
        for (int k = 0; k < std::max (layers, b.asset->numLayers); ++k)
            wantB = wantB || mixOf (s, k) > 0.0f;
    if (classic)
        wantB = assetB != nullptr && largestMixB (s.curves, s.mixB) > 0.0f;
    if ((b.on || wantB) && ! classic)
        for (int k = 0; k < layers; ++k)
            next[static_cast<std::size_t> (k)].keep = 1.0f - mixOf (s, k);
    // A new shape, start position or layer offset, or layers whose attacks no longer fit the
    // streams the note started with (a group's layers apart, a single stream's layers apart or
    // at another volume, a muted group back), or B wanted but not started: the note starts
    // again on a new voice (crossfaded). Meanwhile, and for all else, it carries on.
    // (A new snap strength the time-domain grains would take long to bring in, at a slow
    // playhead or a still one, used to start it again too. Since 2026-11-13 their streams render
    // again what the grains read: TimeVoice::setLive, ARCHITECTURE 13.15. The old way is kept
    // for listening comparisons: setSnapRestartsForTests.)
    if (snapRestarts && a.useTime && s.snapStrength != v.settings.snapStrength)
    {
        const double speed = std::isfinite (s.grains.speed) ? std::max (0.0, s.grains.speed) : 0.0;
        const double grain = a.time.grains().longestLifeSeconds (0) + 2.0 * asset->hop / sr;
        for (int k = 0; k < std::min (layers, a.time.numLayers()) && ! v.stale; ++k)
        {
            const auto i = static_cast<std::size_t> (k);
            const double reach = 2.0 * a.time.layerSpray (k) + grain;
            v.stale = next[i].gain > 0.0f && speed * next[i].speedScale * TimeVoice::snapAgainAfter < reach;
        }
    }
    // Loop (2026-11-21): a playhead that will be past the timeline's end when a new voice could take
    // over: the note starts again there (restart: each playhead wrapped on its own, the others where
    // they read). Classic: by the main playhead (the bands' own speeds aside).
    bool round = false;
    if (s.loop && s.playheadMode != PlayheadMode::hold && ! v.frozen)
    {
        const double end = timelineSeconds (s);
        const GrainSettings& was = v.settings.grains;
        if (end > loopLeastSec && was.speed > 0.0)
        {
            const double ahead = static_cast<double> (v.age + latencySamples) / sr;
            round = was.startSec + a.mainOffset / a.ratio + was.speed * ahead >= end;
            for (int k = 0; k < layers && ! round && ! classic; ++k)
            {
                const GrainProgram& p = a.programs[static_cast<std::size_t> (k)];
                round = p.gain > 0.0f && was.startSec + p.offsetSec / a.ratio + was.speed * p.speedScale * ahead >= end;
            }
        }
    }
    // (2026-11-23) On the hits: the main playhead come to the next hit, its own from its beginning.
    bool hitRound = false;
    if (s.positionOnHits && v.settings.positionOnHits && s.playheadMode == PlayheadMode::retrigger && ! v.frozen && ! classic)
    {
        // (after the last hit: its own again only with Loop on; Loop off reads on, silent past
        // the end. Each track by its own hits, B's hitShiftB after A's; the first come round
        // starts both again: neither plays on into its next hit.)
        const GrainSettings& was = v.settings.grains;
        const double ahead = static_cast<double> (v.age + latencySamples) / sr;
        const double at = was.startSec + a.mainOffset / a.ratio + was.speed * ahead;
        for (int track = 0; track < (b.on ? 2 : 1) && ! hitRound && was.speed > 0.0; ++track)
        {
            if (! hasHits (v.settings, track))
                continue;
            const double shift = track == 1 && std::isfinite (v.settings.hitShiftB) ? v.settings.hitShiftB : 0.0;
            bool another = false;
            const double end = hitAfter (v.settings, was.startSec + shift, track, &another);
            hitRound = (another || s.loop) && end - (was.startSec + shift) > loopLeastSec && at + shift >= end;
        }
    }
    // (B's own hit too, while B can sound)
    const bool newHit = s.grains.startSec != v.knobStart || ((b.on || wantB) && s.hitShiftB != v.settings.hitShiftB);
    bool again = nextClip || round || v.stale || s.grains.shape != v.settings.grains.shape || newHit || (wantB && ! b.on)
              || classic != classicFor (s) || s.randomSteps != v.settings.randomSteps || ! (s.clips == v.settings.clips);
    // (stage 5d) a new prism chord for a cloud that acts (Classic: the whole's; Modern: the layers
    // there are): its copies' streams are the note's
    {
        const auto now = layerParticles (a, s), was = layerParticles (a, v.settings);
        // (2026-11-23: against the chord its copies were made from, so a restart refused now is tried again)
        const bool newChord = prismCopies (v.key, v.steps, s.chordHeld) != v.prismChord;
        for (int k = 0; k < (classic ? 1 : layers) && ! again; ++k)
            again = now[static_cast<std::size_t> (k)].prism != was[static_cast<std::size_t> (k)].prism
                 || (newChord && now[static_cast<std::size_t> (k)].prism == PrismChord::chord);
    }
    // Classic: new offsets along the curves take a new voice too (the bands start apart).
    if (classic)
        again = again || ! (s.curves.offset == v.startOffset) || s.curves.offsetRangeSec != v.startOffsetRange;
    for (int k = 0; k < layers && ! again; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        const GrainProgram& p = next[i];
        const GrainProgram& f = next[a.grouped ? static_cast<std::size_t> (a.groupOf[i]) : 0];
        again = p.offsetSec != v.baseOffsets[i] || p.speedScale != f.speedScale || p.sprayScale != f.sprayScale
             || (! a.grouped && (p.gain != 1.0f || p.keep != 1.0f));
    }
    if (b.on && ! b.grouped && ! classic)  // (B's single stream cannot take a share either)
        for (int k = 0; k < b.asset->numLayers && ! again; ++k)
            again = mixOf (s, k) != 1.0f || (k < layers && next[static_cast<std::size_t> (k)].gain != 1.0f);
    const GrainSettings& g = s.grains;
    GrainSettings& h = v.settings.grains;
    const double newSpeed = std::isfinite (g.speed) ? std::max (0.0, g.speed) : h.speed;
    bool changed = g.lengthScale != h.lengthScale || g.lengthJitter != h.lengthJitter || g.overlap != h.overlap || g.spraySec != h.spraySec
                || g.envelope != h.envelope || g.skew != h.skew || g.skewRandom != h.skewRandom || g.volumeRandomDb != h.volumeRandomDb
                || g.balanceRandom != h.balanceRandom || g.reverseProbability != h.reverseProbability
                || g.octaveProbability != h.octaveProbability || newSpeed != h.speed || s.snapStrength != v.settings.snapStrength
                || s.transientProtect != v.settings.transientProtect || g.onsetJitter != h.onsetJitter
                || s.pitchedGain != v.settings.pitchedGain || s.noiseGain != v.settings.noiseGain || s.noiseFollow != v.settings.noiseFollow
                || s.transientFollow != v.settings.transientFollow || s.noiseSnap != v.settings.noiseSnap
                || s.places != v.settings.places || s.wholePlace != v.settings.wholePlace || s.attackPlace != v.settings.attackPlace
                || motionsDiffer (s, v.settings)
                || s.attackOwnPlace != v.settings.attackOwnPlace
                || s.materials != v.settings.materials || ! (s.wholeMaterial == v.settings.wholeMaterial)
                || s.particles != v.settings.particles || ! (s.wholeParticle == v.settings.wholeParticle) || ! (s.well.used() == v.settings.well.used())
                || s.glitches != v.settings.glitches || ! (s.wholeGlitch == v.settings.wholeGlitch) || s.glitchAttacks != v.settings.glitchAttacks
                || std::abs (s.beatSec - v.settings.beatSec) > 0.005 * std::max (v.settings.beatSec, 0.01)  // (a tempo drifting a little: not every block)
                || ! (s.room.used() == v.settings.room.used()) || s.chordHeld != v.settings.chordHeld;
    for (int k = 0; k < layers && ! changed; ++k)
    {
        const GrainProgram& p = next[static_cast<std::size_t> (k)];
        const GrainProgram& q = a.programs[static_cast<std::size_t> (k)];
        changed = p.speedScale != q.speedScale || p.sprayScale != q.sprayScale || p.gain != q.gain || p.keep != q.keep;
    }
    if (b.on && ! classic)
        for (int k = 0; k < b.asset->numLayers && ! changed; ++k)
            changed = b.programs[static_cast<std::size_t> (k)].keep != mixOf (s, k);
    if (classic)
        changed = changed || ! (s.curves == v.settings.curves) || s.mixB != v.settings.mixB;
    // Not while helpers fill its streams (the next chunk then). A restart after these: it goes
    // on from where the voice reads at its new speed.
    if (changed && ! ((a.useTime || b.on) && v.pendingFills.load (std::memory_order_acquire) > 0))
    {
        // (counted: its time, and of that the waits for frames ahead its first touch of the streams takes)
        const Ticks began = ticksNow();
        const std::int64_t waitedBefore = a.time.waitedSoFar() + b.time.waitedSoFar();
        applyChanges (v, s, next, layers);
        ++counters.changes;
        counters.changeWaitMs += msOf (a.time.waitedSoFar() + b.time.waitedSoFar() - waitedBefore);
        counters.changeMs += msOf (ticksNow() - began);
    }
    // (2026-11-25) Snap to the chord: a new chord (or the switch) into the sounding voice's streams
    // and tiles, its frames ahead rendered again (not while helpers fill them: the next block).
    if (const std::uint16_t chord = snapChordOf (v.steps, s); chord != v.snapChord && v.pendingFills.load (std::memory_order_acquire) == 0)
    {
        for (Part& pt : v.part)
        {
            if (! pt.on)
                continue;
            if (pt.useTime)
                pt.time.setChordMap (chord);
            if (pt.useTiles)
                pt.tiles.setChordMap (chord);
        }
        v.snapChord = chord;
    }
    // (2026-11-26) Tune noise: how strongly and on which notes (the chord just set, or the key's).
    if (const float tune = std::isfinite (s.noiseTune) ? std::clamp (s.noiseTune, 0.0f, 1.0f) : 0.0f;
        (tune != v.noiseTune || tunePcsOf (v.snapChord) != v.tunePcs) && v.pendingFills.load (std::memory_order_acquire) == 0)
    {
        v.noiseTune = tune;
        v.tunePcs = tunePcsOf (v.snapChord);
        for (Part& pt : v.part)
        {
            if (! pt.on)
                continue;
            if (pt.useTime)
                pt.time.setNoiseTune (v.noiseTune, v.tunePcs);
            if (pt.useTiles)
                pt.tiles.setNoiseTune (v.noiseTune, v.tunePcs);
        }
    }
    if (jumpPending || hitRound)
    {
        if (restart (v, true))
            jumpPending = false;  // (else at the next live update)
        return;
    }
    if (again || v.stale)
        restart (v, s.positionOnHits && s.playheadMode == PlayheadMode::retrigger && newHit);  // (on the hits: another hit, from its beginning)
}

void Instrument::setSnapRestartsForTests (bool on) noexcept
{
    snapRestarts = on;
    for (auto& v : voices)
        if (v != nullptr)
            for (Part& p : v->part)
                p.time.setSnapAgain (! on);
}

// applyLive's continuous part: the voice's settings and engines from `s` (and the layers'
// programs `next`), every playhead going on from where it reads now.
void Instrument::applyChanges (Voice& v, const InstrumentSettings& s, const std::array<GrainProgram, InstrumentSettings::maxLayers>& next,
                               int layers) noexcept
{
    const double sr = asset->sampleRate;
    const GrainSettings& g = s.grains;
    GrainSettings& h = v.settings.grains;
    const double newSpeed = std::isfinite (g.speed) ? std::max (0.0, g.speed) : h.speed;
    // Every playhead goes on from where it reads now (for the levels and the display too).
    const double t = static_cast<double> (v.age) / sr;
    // (a clip moved, stretched or trimmed: the voice starts again, applyLive)
    const double oldSpeed = h.speed;
    const float shape = h.shape;
    const double start = h.startSec;
    const bool classic = v.part[0].curves.on();
    if (classic)
    {
        // The bands' curves as they are now (the parts' point to the voice's copy).
        v.settings.curves = s.curves;
        v.settings.mixB = s.mixB;
        v.part[0].grains.speed = newSpeed;
        v.part[0].grains.spraySec = g.spraySec;
        bandCurvesOf (v, s);
        for (Part& pt : v.part)
            pt.curves.offsetScale = pt.ratio;
    }
    for (int i = 0; i < 2; ++i)
    {
        Part& pt = v.part[i];
        if (! pt.on)
            continue;
        const double r = pt.ratio;  // (its seconds per A second: speeds and offsets scale)
        pt.mainOffset += (oldSpeed - newSpeed) * r * t;
        const int count = std::min (pt.asset->numLayers, InstrumentSettings::maxLayers);
        for (int k = 0; k < count; ++k)
        {
            GrainProgram& p = pt.programs[static_cast<std::size_t> (k)];
            const GrainProgram q = k < layers ? next[static_cast<std::size_t> (k)] : GrainProgram {};
            p.offsetSec += (oldSpeed * p.speedScale - newSpeed * q.speedScale) * r * t;
            p.speedScale = q.speedScale;
            p.sprayScale = q.sprayScale;
            p.gain = q.gain;
            p.keep = classic ? 1.0f : i == 0 ? q.keep : mixOf (s, k);
            // Apart from the main playhead (which went on just as the layers on it did)?
            pt.layered = pt.layered || p.offsetSec != pt.mainOffset || p.speedScale != 1.0 || p.sprayScale != 1.0 || p.gain != 1.0f
                      || p.keep != 1.0f;
        }
        GrainSettings& pg = pt.grains;
        pg = g;
        pg.shape = shape;  // (these two take a new voice)
        pg.startSec = pt.origin + start * r;
        pg.speed = newSpeed * r;
        if (pt.useTime)
        {
            // (the places first: the sprays are then fitted to the rings for the new lateness)
            const auto places = layerPlaces (pt, s);
            pt.time.setPlaces (places.data(), static_cast<int> (places.size()));
            const auto motions = layerMotions (v, pt, s);
            pt.time.setMotions (motions.data(), static_cast<int> (motions.size()));
            pt.time.setBeat (s.beatSec);
            const auto glitches = layerGlitches (pt, s);
            pt.time.setGlitches (glitches.data(), static_cast<int> (glitches.size()));
            chordTones (v, pt, s);
            auto materials = layerMaterials (pt, s);
            withChord (v, s, nullptr, &materials);
            pt.time.setMaterials (materials.data(), static_cast<int> (materials.size()));
            pt.time.setLive (pg, pt.programs.data(), s.snapStrength, classic ? &pt.curves : nullptr);
            auto particles = layerParticles (pt, s);
            withChord (v, s, &particles, nullptr);
            pt.time.setParticles (particles.data(), static_cast<int> (particles.size()));
            pt.time.setWell (s.well);
            pt.time.setRoom (s.room);
            pt.time.setBalance (s.pitchedGain, s.noiseGain);
            pt.time.setNoiseMove (static_cast<float> (followRatio (v.steps, s.noiseFollow)), std::isfinite (s.noiseSnap) ? std::clamp (s.noiseSnap, 0.0f, 1.0f) : 0.0f);
            computePowers (pt);
        }
        if (pt.useTiles)
        {
            TileSettings tiles;
            tiles.spraySec = pg.spraySec;
            tiles.speed = pg.speed;
            tiles.layers = pt.programs;  // (their offsets are not used)
            if (classic)
                tiles.curves = pt.curves;
            tiles.pitchedGain = s.pitchedGain;
            tiles.staticGain = s.noiseGain;
            tiles.noiseRatio = static_cast<float> (followRatio (v.steps, s.noiseFollow));
            tiles.noiseSnap = std::isfinite (s.noiseSnap) ? std::clamp (s.noiseSnap, 0.0f, 1.0f) : 0.0f;
            tiles.places = layerPlaces (pt, s);
            tiles.motions = layerMotions (v, pt, s);
            tiles.materials = layerMaterials (pt, s);
            tiles.particles = layerParticles (pt, s);
            withChord (v, s, &tiles.particles, &tiles.materials);
            tiles.well = s.well.used();
            tiles.room = s.room.used();
            setTilesLive (pt, tiles, s.snapStrength);
        }
        GrainSettings attacks = pg;
        attacks.pitchRatio = static_cast<float> (followRatio (v.steps, s.transientFollow));
        if (classic)
        {
            GrainProgram attack = pt.curves.at (pt.transientX);
            attack.offsetSec = pt.programs[0].offsetSec;  // (not used live)
            pt.transients.setLive (attacks, s.transientProtect, count, &attack, attack.keep);
        }
        else if (pt.grouped)
        {
            std::array<GrainProgram, InstrumentSettings::maxLayers> attackPrograms = pt.programs;
            for (auto& q : attackPrograms)
                if (q.keep < 1.0f)
                {
                    q.gain *= std::sqrt (std::max (0.0f, q.keep));
                    q.keep = 1.0f;
                }
            if (! pt.transientGroups.setLive (attacks, s.transientProtect, count, attackPrograms.data()))
                v.stale = true;  // until it starts again (applyLive)
        }
        else
            pt.transients.setLive (attacks, s.transientProtect, count, &pt.programs[0], pt.programs[0].keep);  // (its layers all alike)
        placeAttacks (v, pt, s);
        applyAttackGlitch (pt, s, count);
    }
    h = g;
    h.shape = shape;
    h.startSec = start;
    h.speed = newSpeed;
    v.settings.snapStrength = s.snapStrength;
    v.settings.transientProtect = s.transientProtect;
    v.settings.pitchedGain = s.pitchedGain;
    v.settings.noiseGain = s.noiseGain;
    v.settings.noiseFollow = s.noiseFollow;
    v.settings.transientFollow = s.transientFollow;
    v.settings.noiseSnap = s.noiseSnap;
    v.settings.places = s.places;
    v.settings.motions = s.motions;
    v.settings.wholeMotion = s.wholeMotion;
    v.settings.materials = s.materials;
    v.settings.wholeMaterial = s.wholeMaterial;
    v.settings.particles = s.particles;
    v.settings.chordHeld = s.chordHeld;  // (2026-11-23: the rest follow it live; the prism's copies by v.prismChord)
    v.settings.wholeParticle = s.wholeParticle;
    v.settings.well = s.well;
    v.settings.room = s.room;
    v.settings.glitches = s.glitches;  // (2026-11-09)
    v.settings.wholeGlitch = s.wholeGlitch;
    v.settings.glitchAttacks = s.glitchAttacks;
    v.settings.beatSec = s.beatSec;
    v.settings.wholePlace = s.wholePlace;
    v.settings.attackPlace = s.attackPlace;
    v.settings.attackOwnPlace = s.attackOwnPlace;
}

// The sounding note again on a new voice, as the controls make it now, its playheads going on
// from where the old one reads (moved by any change of Position or of a layer's offset), its
// envelope where the old one's is; the two crossfaded at equal power when the new one is due (a
// latency from now, as a note-on: its streams are filled meanwhile). At most one every 40 ms,
// and only on a free voice (never one a note waits for, nor a releasing one cut short). B's
// part, if any, follows A's (deriveB).
bool Instrument::startOverlap (Voice& v, int track, int piece, double from, double to) noexcept
{
    return restart (v, false, track, piece, from, to);
}

bool Instrument::restart (Voice& v, bool toStart, int track, int piece, double fadeFrom, double fadeTo) noexcept
{
    if (restartPending || now < nextRestart || numEvents >= static_cast<int> (events.size()))
        return false;
    Voice* w = takeVoice (&v, false);
    if (w == nullptr)
        return false;
    const Timed timed (counters.restartMs);
    const double sr = asset->sampleRate;
    InstrumentSettings s = pending;
    if (s.playheadMode == PlayheadMode::hold)
        s.grains.speed = 0.0;
    const double sampleSeconds = timelineSeconds (s);  // (the timeline's)
    const int layers = std::min (asset->numLayers, InstrumentSettings::maxLayers);
    std::array<GrainProgram, InstrumentSettings::maxLayers> next {};
    layerPrograms (s, layers, 0.0, sampleSeconds, next, v.seed);
    // Where the old voice's main playhead will read when the new one takes over, moved as far as
    // Position was.
    const Part& a = v.part[0];
    const GrainSettings& h = v.settings.grains;
    const double t = static_cast<double> (v.age + latencySamples) / sr;
    const double oldMain = h.startSec + a.mainOffset / a.ratio + h.speed * t;  // (on the timeline)
    const double moved = std::isfinite (s.grains.startSec) && std::isfinite (v.knobStart) ? s.grains.startSec - v.knobStart : 0.0;
    // Global sync: every playhead kept in the sample, each wrapped on its own (as at a note-on).
    // Loop (2026-11-21): one past the end, from the start again (one before the start stays: it
    // has not come in yet; one that stands still stays where it is put, at the end too: Position
    // at 100 % with Speed at 0 is the end, not the start).
    const bool sync = s.playheadMode == PlayheadMode::globalSync && sampleSeconds > 0.0;
    const bool loop = s.loop && s.playheadMode != PlayheadMode::hold && ! v.frozen && sampleSeconds > loopLeastSec
                      && std::isfinite (s.grains.speed) && s.grains.speed > 0.0;
    const auto inSample = [sync, loop, sampleSeconds] (double at, bool moves) {
        return std::isfinite (at) && (sync || (loop && moves && at >= sampleSeconds)) ? at - std::floor (at / sampleSeconds) * sampleSeconds : at;
    };
    const double main = toStart ? s.grains.startSec : inSample (oldMain + moved, true);
    w->seed = v.seed;
    w->grainSeed = v.grainSeed + 0x9e3779b97f4a7c15ull;
    w->serial = v.serial;
    w->knobStart = s.grains.startSec;
    w->motionClock = v.motionClock + t;  // (its clouds go on from where the old voice's are when it takes over)
    w->motionBars = v.motionBars;
    w->wholeBar = v.wholeBar;
    w->motionClocks = v.motionClocks;
    w->wholeClock = v.wholeClock;
    w->songAt = v.songAt;
    w->songBar = v.songBar;
    Part& wa = w->part[0];
    wa.mainOffset = 0.0;
    bool layered = false;
    for (int k = 0; k < InstrumentSettings::maxLayers; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        GrainProgram q = next[i];
        if (k < layers)
        {
            // Where it reads, moved with Position and by its own offset's change (a jump: its
            // own offset from the start).
            const GrainProgram& p = a.programs[i];
            const double at = h.startSec + p.offsetSec / a.ratio + h.speed * p.speedScale * t;
            q.offsetSec = toStart ? next[i].offsetSec : inSample (at + moved + (next[i].offsetSec - v.baseOffsets[i]), next[i].speedScale > 0.0) - main;
        }
        wa.programs[i] = q;
        w->baseOffsets[i] = next[i].offsetSec;
        layered = layered || q.offsetSec != 0.0 || q.speedScale != 1.0 || q.sprayScale != 1.0 || q.gain != 1.0f;
    }
    wa.layered = layered;
    s.grains.startSec = main;
    // Its samples: the clips under its playhead (the old voice's where they still are), or for an
    // overlap the next one on that track.
    const bool overlap = track >= 0 && track < 2 && pieceAsset (track, piece) != nullptr && fadeTo > fadeFrom;
    w->piece = v.piece;
    if (overlap)
        w->piece[static_cast<std::size_t> (track)] = piece;
    else
        choosePieces (*w, s, main);
    gapGate (*w, s, main);
    w->gate = w->gateTarget;
    s = atTimeline (s, main);
    setupVoice (*w, v.key, v.steps, v.velocity, s);
    Event e { now + latencySamples, v.key, true, w, &v };
    e.byPosition = overlap;
    e.fadeFrom = fadeFrom;
    e.fadeTo = fadeTo;
    queue (e);
    restartPending = true;
    nextRestart = now + static_cast<std::int64_t> (std::max (restartEverySec, restartFadeOut (*w) + 0.01) * sr);
    return true;
}

void Instrument::setParticleSink (ParticleSink* sink) noexcept
{
    particleSink = sink;
    for (auto& v : voices)
        if (v != nullptr)
            for (int i = 0; i < 2; ++i)
            {
                Part& p = v->part[i];
                if (p.asset == nullptr)
                    continue;
                settleTiles (p);
                const int slot = clipSlot (i, p.piece);  // (the clip slot of the sample it reads)
                p.time.setParticleSink (sink, slot);
                // (held with their frame, passed on when it is taken)
                p.tiles.setParticleSink (sink != nullptr ? p.tileParticles.get() : nullptr, slot);
                p.transients.grains().setParticleSink (sink, Particle::Kind::attack, 1, nullptr, -1, slot);
                p.transientGroups.setParticleSink (sink, slot);
            }
}

void Instrument::beginTileFrame (Part& p) noexcept
{
    std::fill (p.tileNext[0].begin(), p.tileNext[0].end(), 0.0f);
    std::fill (p.tileNext[1].begin(), p.tileNext[1].end(), 0.0f);
    for (int k = 0; k < room::numSends; ++k)
        for (int c = 0; c < 2; ++c)
            std::fill (p.tileSendNext[k][c].begin(), p.tileSendNext[k][c].end(), 0.0f);
    p.tiles.beginFrame();
}

bool Instrument::sliceTileFrame (Part& p, double upTo) noexcept
{
    float* sends[2 * room::numSends];
    for (int k = 0; k < room::numSends; ++k)
        for (int c = 0; c < 2; ++c)
            sends[2 * k + c] = p.tileSendNext[k][c].data();
    return p.tiles.continueFrame (p.tileNext[0].data(), p.tileNext[1].data(), sends, upTo);
}

void Instrument::tileJob (void* context, int) noexcept
{
    auto* p = static_cast<Part*> (context);
    beginTileFrame (*p);
    sliceTileFrame (*p, 1.0);
    p->tilePending.fetch_sub (1, std::memory_order_release);
}

void Instrument::askTileFrame (Part& p) noexcept
{
    p.tileAsked = true;
    p.tileRatioBefore = p.tiles.makeUpRatio();  // (put back if the frame is never heard: dropTileFrame)
    if (tilesOnHelpers && workers != nullptr && workers->numThreads() > 0)
    {
        p.tilePending.store (1, std::memory_order_release);  // (first: a helper may take it at once)
        if (workers->push (&Instrument::tileJob, &p, 1, RealtimeWorkers::Priority::urgent))
            return;
        p.tilePending.store (0, std::memory_order_release);
        ++counters.tileFramesNoRoom;
    }
    // Here (no helper, or no room): the same frame, begun now and rendered a slice a block
    // (planTileFrames) until it is needed.
    beginTileFrame (p);
    p.tileSliced = true;
    ++counters.tileFramesHere;
}

void Instrument::settleTiles (Part& p) noexcept
{
    if (p.tileSliced)
    {
        // (in slices here and wanted whole now: a block longer than the last, the sink changed)
        const Timed timed (counters.tileNowMs);
        counters.tileWorkHere += 1.0 - p.tiles.frameDone();
        sliceTileFrame (p, 1.0);
        p.tileSliced = false;
        return;
    }
    // (a frame still queued is run here; one a helper has begun, waited for)
    if (p.tilePending.load (std::memory_order_acquire) <= 0)
        return;
    const Ticks began = ticksNow();
    while (p.tilePending.load (std::memory_order_acquire) > 0)
        if (workers == nullptr || ! workers->runOne (RealtimeWorkers::Priority::urgent))
            relax();
    const Ticks took = ticksNow() - began;
    tileWaited = std::max (tileWaited, took);
    tileWaitedAll += took;
}

void Instrument::useHelpersAhead (bool onHelpers) noexcept
{
    tilesOnHelpers = onHelpers;
    for (auto& v : voices)
        if (v != nullptr)
            for (Part& p : v->part)
                p.time.setAheadOnHelpers (onHelpers);
}

void Instrument::watchWaits (int count) noexcept
{
    // A wait for a frame ahead longer than a quarter of the call (0.3 ms at least): a helper was
    // held up (the machine busy, the helper put aside for threads above it) and the audio thread
    // stood idle. For a while (5 s, twice that each time it comes back within 30 s of trying
    // again, 80 s at most) the frames ahead are rendered here, as without helpers: the same
    // frames, so the same sound; the note-on fills stay on the helpers.
    Ticks waited = tileWaited;
    tileWaited = 0;
    for (auto& v : voices)
        if (v != nullptr)
            for (Part& p : v->part)
                waited = std::max (waited, p.time.takeWaited());
    const double tick = static_cast<double> (std::chrono::steady_clock::period::num) / std::chrono::steady_clock::period::den;
    counters.longestWaitMs = std::max (counters.longestWaitMs, static_cast<double> (waited) * tick * 1000.0);
    if (! aheadAllowed)
        return;
    const double sr = asset->sampleRate;
    if (waited > std::max (ticksOf (0.3e-3), ticksOf (0.25 * count / sr)))
    {
        ++counters.slowWaits;
        if (! aheadHere)
        {
            const bool soonAgain = aheadTried > 0 && now - aheadTried < static_cast<std::int64_t> (30.0 * sr);
            aheadSteps = soonAgain ? std::min (aheadSteps + 1, 4) : 0;
            aheadUntil = now + static_cast<std::int64_t> (5.0 * sr) * (std::int64_t { 1 } << aheadSteps);
            aheadHere = true;
            ++counters.aheadHere;
            useHelpersAhead (false);
        }
    }
    else if (aheadHere && now >= aheadUntil)
    {
        aheadHere = false;
        aheadTried = now;
        useHelpersAhead (true);
    }
}

void Instrument::dropTileFrame (Part& p) noexcept
{
    if (! p.tileSliced)
        settleTiles (p);  // (a helper's: it writes to this part until it is done)
    if (p.tileAsked)
        p.tiles.setMakeUpRatio (p.tileRatioBefore);
    p.tileAsked = p.tileSliced = p.tileLiveWaiting = p.tileBendWaiting = false;
}

void Instrument::settleAllTiles() noexcept
{
    for (const auto& v : voices)
        if (v != nullptr)
            for (Part& p : v->part)
                dropTileFrame (p);
}

void Instrument::takeTileFrame (Part& p) noexcept
{
    if (p.tileAsked)
    {
        settleTiles (p);
        std::swap (p.tileOut[0], p.tileNext[0]);
        std::swap (p.tileOut[1], p.tileNext[1]);
        for (int k = 0; k < room::numSends; ++k)
            for (int c = 0; c < 2; ++c)
                std::swap (p.tileSendOut[k][c], p.tileSendNext[k][c]);
        p.tileAsked = false;
        // What came for the tiles while it was on its way: from the frames after it.
        if (p.tileLiveWaiting)
        {
            p.tiles.setLive (p.tileLive);
            p.tiles.setSnapStrength (p.tileSnap);
            p.tileLiveWaiting = false;
        }
        if (p.tileBendWaiting)
        {
            p.tiles.setBend (bendSteps, bendSemitones);
            p.tileBendWaiting = false;
        }
    }
    else
    {
        // Not asked for (a block longer than the last, a note's first frame when the blocks
        // gave no warning): rendered here, now.
        const Timed timed (counters.tileNowMs);
        ++counters.tileFramesHere;
        counters.tileWorkHere += 1.0;
        std::fill (p.tileOut[0].begin(), p.tileOut[0].end(), 0.0f);
        std::fill (p.tileOut[1].begin(), p.tileOut[1].end(), 0.0f);
        float* sends[2 * room::numSends];
        for (int k = 0; k < room::numSends; ++k)
            for (int c = 0; c < 2; ++c)
            {
                std::fill (p.tileSendOut[k][c].begin(), p.tileSendOut[k][c].end(), 0.0f);
                sends[2 * k + c] = p.tileSendOut[k][c].data();
            }
        p.tiles.renderFrame (p.tileOut[0].data(), p.tileOut[1].data(), sends);
    }
    if (p.tileParticles != nullptr)
        counters.droppedParticles += static_cast<int> (p.tileParticles->passOn (particleSink));
    ++p.tileShown;
    p.tileRead = 0;
}

void Instrument::setTilesLive (Part& p, const TileSettings& live, float snapStrength) noexcept
{
    if (p.tileAsked)
    {
        // (the latest of any that come meanwhile: each goes on from where the tiles read then,
        // the same place)
        p.tileLive = live;
        p.tileSnap = snapStrength;
        p.tileLiveWaiting = true;
        return;
    }
    p.tiles.setLive (live);
    p.tiles.setSnapStrength (snapStrength);
}

void Instrument::setTilesBend (Part& p) noexcept
{
    if (p.tileAsked)
        p.tileBendWaiting = true;  // (the bend as it is when the frame is taken)
    else
        p.tiles.setBend (bendSteps, bendSemitones);
}

void Instrument::planTileFrames (Voice& v, int nextBlock) noexcept
{
    if (v.stage == Voice::Stage::idle)
        return;
    std::int64_t wait = 0;  // a note still to start: from when it starts
    if (v.stage == Voice::Stage::waiting)
    {
        wait = -1;
        for (int i = 0; i < numEvents; ++i)
        {
            const Event& e = events[static_cast<std::size_t> (i)];
            if (e.voice == &v && e.on)
            {
                wait = e.time - now;
                break;
            }
        }
        if (wait < 0)
            return;
    }
    for (Part& p : v.part)
    {
        if (! (p.on && p.useTiles))
            continue;
        // Asked for a frame ahead (a sounding part: at the end of the block that took the frame
        // before it), so a helper has a frame's time for it and the audio thread can spread it.
        const std::int64_t due = wait + (p.asset->hop - p.tileRead);  // from the next block's start
        if (! p.tileAsked && (due < nextBlock || due <= p.asset->hop))
            askTileFrame (p);
        if (p.tileSliced)
        {
            // Rendered here: what is left of it in equal parts over the blocks (as long as this
            // one) before the one that needs it; all of it if that is the next.
            const std::int64_t blocks = due > 0 ? due / std::max (1, nextBlock) : 0;
            const double before = p.tiles.frameDone();
            const bool whole = sliceTileFrame (p, blocks <= 0 ? 1.0 : before + (1.0 - before) / static_cast<double> (blocks + 1));
            counters.tileWorkHere += (whole ? 1.0 : p.tiles.frameDone()) - before;
            if (whole)
                p.tileSliced = false;
        }
    }
}

// The room's objects (stage 5e): what the voices sent each, ringing on (each until it has died away
// once off, as it was set).
void Instrument::renderRoom (float* left, float* right, int n) noexcept
{
    const Room r = pending.room.used();
    // (the chord: the latest note's, with the chord input's notes if any; 2026-11-23)
    if (current != nullptr)
        lastChord = chordOf (current->steps, chordHeld);
    int chordPcs[maxChordNotes] {};
    const int chordCount = pcsOf (lastChord, chordPcs);
    const int* chord = chordCount > 0 ? chordPcs : nullptr;
    if (r.fog.on() || ! fog.idle())
    {
        if (r.fog.on())
            fog.setSettings (r.fog.tail, r.fog.inKey, asset->key, r.fog.inChord ? lastChord : static_cast<std::uint16_t> (0));
        fog.process (r.fog.on() ? roomSend[room::fogSend][0].data() : nullptr, r.fog.on() ? roomSend[room::fogSend][1].data() : nullptr, left, right, n);
    }
    if (r.strings.on() || ! strings.idle())
    {
        if (r.strings.on())
        {
            const bool toChord = r.strings.tuning == StringTuning::chord && chord != nullptr;
            strings.setTuning (asset->key, r.strings.decay, toChord ? chord : nullptr, toChord ? chordCount : 0);
        }
        strings.process (r.strings.on() ? roomSend[room::stringsSend][0].data() : nullptr, r.strings.on() ? roomSend[room::stringsSend][1].data() : nullptr,
                         left, right, n);
    }
    // (2026-11-09) The talking glass's clock: the song's beats (its bars at the beat's length).
    const double beatSamples = (std::isfinite (pending.beatSec) && pending.beatSec > 0.0 ? pending.beatSec : 0.5) * asset->sampleRate;
    const double beats = motionBar * barSamples() / beatSamples;
    for (int i = 0; i < Room::maxPanes; ++i)
    {
        const GlassPane& pane = r.panes[static_cast<std::size_t> (i)];
        const float* inL = pane.on() ? roomSend[room::glassSend + i][0].data() : nullptr;
        const float* inR = pane.on() ? roomSend[room::glassSend + i][1].data() : nullptr;
        const auto as = [&pane] (GlassType t) { return pane.on() && pane.type == t; };
        // (each kind rings out on its own when the pane changes or goes)
        dsp::Glass& g = glass[static_cast<std::size_t> (i)];
        if (as (GlassType::colour) || ! g.idle())
        {
            if (as (GlassType::colour))
                g.setColour (pane.colour, asset->key, chord, chordCount);
            g.process (as (GlassType::colour) ? inL : nullptr, as (GlassType::colour) ? inR : nullptr, left, right, n);
        }
        dsp::TalkGlass& t = talkGlass[static_cast<std::size_t> (i)];
        if (as (GlassType::talk) || ! t.idle())
            t.process (as (GlassType::talk) ? inL : nullptr, as (GlassType::talk) ? inR : nullptr, left, right, n, beats, beatSamples, pane.tone);
        dsp::FrostGlass& f = frostGlass[static_cast<std::size_t> (i)];
        if (as (GlassType::frost) || ! f.idle())
        {
            if (as (GlassType::frost))
                f.setSettings (pane.tone, pane.inKey, asset->key);
            f.process (as (GlassType::frost) ? inL : nullptr, as (GlassType::frost) ? inR : nullptr, left, right, n);
        }
        dsp::ShatterGlass& sh = shatterGlass[static_cast<std::size_t> (i)];
        if (as (GlassType::shatter) || ! sh.idle())
            sh.process (as (GlassType::shatter) ? inL : nullptr, as (GlassType::shatter) ? inR : nullptr, left, right, n, pane.tone);
        dsp::ShiftGlass& sf = shiftGlass[static_cast<std::size_t> (i)];
        if (as (GlassType::shift) || ! sf.idle())
        {
            if (as (GlassType::shift))
                sf.setSettings (pane.shiftHz, pane.shiftRandom, pane.inKey, asset->key);
            sf.process (as (GlassType::shift) ? inL : nullptr, as (GlassType::shift) ? inR : nullptr, left, right, n);
        }
    }
}

void Instrument::render (float* left, float* right, int count) noexcept
{
    std::fill_n (left, count, 0.0f);
    std::fill_n (right, count, 0.0f);
    const Ticks began = ticksNow();
    waitDeadline = began + ticksOf (waitShare * count / asset->sampleRate);
    for (int done = 0; done < count;)
    {
        // Events due now, then up to the next one (or a chunk, or the block's end).
        int applied = 0;
        while (applied < numEvents && events[static_cast<std::size_t> (applied)].time <= now)
            startNote (events[static_cast<std::size_t> (applied++)]);
        if (applied > 0)
        {
            std::copy (events.begin() + applied, events.begin() + numEvents, events.begin());
            numEvents -= applied;
        }
        int n = std::min (chunk, count - done);
        if (numEvents > 0)
            n = static_cast<int> (std::min<std::int64_t> (n, events[0].time - now));
        if (current != nullptr && (current->stage == Voice::Stage::sounding || current->stage == Voice::Stage::release) && now >= nextLive)
        {
            const Timed timed (counters.liveMs);
            applyLive (*current);  // the sounding note follows the controls, every 256 samples at most
            nextLive = now + liveEverySamples;
        }
        // (stage 5e) the voices' sends, a chunk at a time: those any voice (or the controls) has on
        unsigned sendsOn = room::activeSends (pending.room.used());
        for (auto& v : voices)
            if (v != nullptr && v->stage != Voice::Stage::idle)
                sendsOn |= room::activeSends (v->settings.room);
        for (int k = 0; k < room::numSends; ++k)
            if ((sendsOn >> k) & 1u)
                for (auto& c : roomSend[k])
                    std::fill_n (c.data(), n, 0.0f);
        shareWorkCeiling();  // (2026-11-18: the grains' work ceiling, as the settings are now)
        for (auto& v : voices)
        {
            if (v->stage == Voice::Stage::idle || v->stage == Voice::Stage::waiting)
                continue;  // (renderVoice does nothing for these)
            const bool fading = v->stage == Voice::Stage::fade;
            const Ticks voiceBegan = ticksNow();
            renderVoice (*v, left + done, right + done, n);
            const double took = msOf (ticksNow() - voiceBegan);
            counters.voicesMs += took;
            if (fading)
                counters.fadingMs += took;
        }
        {
            const Timed timed (counters.roomMs);
            renderRoom (left + done, right + done, n);
        }
        if (pending.playheadMode == PlayheadMode::globalSync && (pending.runFree || noteHeld()))
            timeline += n;
        motionSong += n;
        motionBar += n / barSamples();
        now += n;
        done += n;
    }
    // The tiles' next frames that the next block (if as long as this one) will need: rendered
    // meanwhile, on the helpers.
    {
        const Timed timed (counters.tilePlanMs);
        for (auto& v : voices)
            planTileFrames (*v, count);
    }
    // Time to spare in this call (up to helpShare of its length): the note-on fills under way.
    if (helpShare > 0.0)
    {
        const Timed timed (counters.helpMs);
        helpFills (began + ticksOf (helpShare * count / asset->sampleRate));
    }
    watchWaits (count);
    // The stereo width: the sides scaled (1: as it is).
    const float width = std::isfinite (pending.width) ? std::clamp (pending.width, 0.0f, 2.0f) : 1.0f;
    if (width != 1.0f)
        for (int i = 0; i < count; ++i)
        {
            const float mid = 0.5f * (left[i] + right[i]), side = 0.5f * (left[i] - right[i]) * width;
            left[i] = mid + side;
            right[i] = mid - side;
        }
    // (benchmarks) where this call's time went: the streams' own counts, the tiles' waits, all of it.
    counters.grainsNow = 0;
    counters.grainKeep = 1.0;
    for (auto& v : voices)
        if (v != nullptr)
            for (Part& p : v->part)
            {
                const TimeVoice::Work w = p.time.takeWork();
                counters.fillFrames += w.fillFrames;
                counters.aheadFrames += w.aheadFrames;
                counters.againFrames += w.againFrames;
                counters.fillMs += msOf (w.fillTicks);
                counters.aheadMs += msOf (w.aheadTicks);
                counters.grainMs += msOf (w.grainTicks);
                counters.grainSamples += w.grains.samples;
                counters.crushedSamples += w.grains.crushed;
                counters.matrixSamples += w.grains.matrix;
                counters.steppedSamples += w.grains.stepped;
                counters.bentSamples += w.grains.bent;
                counters.grainsNow += w.grainsNow;
                counters.thinnedGrains += w.grains.thinned;
                counters.gatedGrains += w.grains.gated;
                counters.grainKeep = std::min (counters.grainKeep, w.keep);
                counters.waitMs += msOf (w.waitTicks);
            }
    counters.waitMs += msOf (tileWaitedAll);
    tileWaitedAll = 0;
    counters.aheadHereNow = aheadHere;
    counters.renderMs += msOf (ticksNow() - began);
}

bool Instrument::layerPrograms (const InstrumentSettings& s, int numLayers, double elapsedSec, double sampleSeconds,
                                std::array<GrainProgram, InstrumentSettings::maxLayers>& out, std::uint64_t seed) noexcept
{
    // The note's random draws: three per layer in [-1, 1) (splitmix64 of the seed and layer).
    const auto draw = [seed] (int layer, int which) {
        std::uint64_t z = seed + 0x9e3779b97f4a7c15ull * static_cast<std::uint64_t> (layer * 3 + which + 1);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        z ^= z >> 31;
        return static_cast<double> (z >> 11) * (2.0 / 9007199254740992.0) - 1.0;
    };
    const auto amount = [] (double v, double most) { return std::isfinite (v) ? std::clamp (v, 0.0, most) : 0.0; };
    const double randomOffset = amount (s.layerRandom.offsetSec, maxRandomOffsetSec);
    const double randomSpeed = amount (s.layerRandom.speedOctaves, maxRandomOctaves);
    const double randomSpray = amount (s.layerRandom.sprayOctaves, maxRandomOctaves);
    const auto finiteOr = [] (double v, double otherwise) { return std::isfinite (v) ? v : otherwise; };
    // Values a host's parameter round trip leaves a hair off the defaults count as them.
    const auto snap = [] (double v, double to, double within) { return std::abs (v - to) < within ? to : v; };
    const double speed = std::max (0.0, finiteOr (s.grains.speed, 1.0));
    const double spray = std::max (0.0, finiteOr (s.grains.spraySec, 0.0));
    const double start = finiteOr (s.grains.startSec, 0.0);
    numLayers = std::clamp (numLayers, 0, InstrumentSettings::maxLayers);
    if (s.layerMode == LayerMode::classic)
    {
        out.fill (GrainProgram {});  // Classic: the bands' playheads come from the curves
        return false;
    }
    const bool byCurves = numLayers > InstrumentSettings::maxControlledLayers;
    bool layered = false;
    for (int k = 0; k < InstrumentSettings::maxLayers; ++k)
    {
        GrainProgram p;
        if (k < numLayers)
        {
            LayerPlayhead layer = byCurves ? curveLayer (s.curves, k, numLayers) : s.layers[static_cast<std::size_t> (k)];
            // Past the controlled layers the playheads are the curves', but a layer's own gain still
            // counts over the curve's (2026-11-10: its mute and solo, which the curves do not know).
            if (byCurves)
            {
                const float own = s.layers[static_cast<std::size_t> (k)].gain;
                layer.gain *= std::isfinite (own) ? std::max (0.0f, own) : 1.0f;
            }
            // Faster or wider than the limits only as far as the main playhead already is.
            double speedScale = layer.frozen ? 0.0 : snap (std::max (0.0, finiteOr (layer.speedScale, 1.0)), 1.0, 1e-4);
            if (randomSpeed > 0.0)
                speedScale *= std::exp2 (randomSpeed * draw (k, 1));
            if (speedScale > 1.0 && speed * speedScale > maxSpeed)
                speedScale = std::max (1.0, maxSpeed / speed);
            double sprayScale = snap (std::max (0.0, finiteOr (layer.sprayScale, 1.0)), 1.0, 1e-4);
            if (randomSpray > 0.0)
                sprayScale *= std::exp2 (randomSpray * draw (k, 2));
            if (sprayScale > 1.0 && spray * sprayScale > maxSpraySec)
                sprayScale = std::max (1.0, maxSpraySec / spray);
            p.speedScale = speedScale;
            p.sprayScale = sprayScale;
            double offset = snap (finiteOr (layer.offsetSec, 0.0), 0.0, 1e-6);
            if (randomOffset > 0.0)
                offset += randomOffset * draw (k, 0);
            p.offsetSec = 0.0 - offset;  // heard later: reads earlier (and never -0)
            if (elapsedSec > 0.0 && std::isfinite (elapsedSec) && sampleSeconds > 0.0)
            {
                // Where the timeline took the layer, its start included, wrapped round the sample.
                double at = std::fmod (start + p.offsetSec + speed * speedScale * elapsedSec, sampleSeconds);
                if (at < 0.0)
                    at += sampleSeconds;
                p.offsetSec = at - start;
            }
            p.gain = std::isfinite (layer.gain) ? std::max (0.0f, layer.gain) : 1.0f;
            if (std::abs (p.gain - 1.0f) < 1e-5f)
                p.gain = 1.0f;
            layered = layered || p.offsetSec != 0.0 || p.speedScale != 1.0 || p.sprayScale != 1.0 || p.gain != 1.0f;
        }
        out[static_cast<std::size_t> (k)] = p;
    }
    return layered;
}

void LayerShareTable::build (const SlotAsset& a)
{
    frames = a.frameEnergy.size() == static_cast<std::size_t> (a.numFrames) ? a.numFrames : 0;
    framesPerSecond = static_cast<double> (a.sampleRate) / a.hop;
    const auto count = static_cast<std::size_t> (frames);
    numLayers = frames > 0 ? a.numLayers : 0;
    energy.assign (count + 1, 0.0);
    layers.assign (count + 1, 0.0);
    movedLayers.assign (count + 1, 0.0);
    perLayer.assign (static_cast<std::size_t> (numLayers) * (count + 1), 0.0);
    for (std::size_t m = 0; m < count; ++m)
    {
        double sum = 0.0;
        for (int k = 0; k < a.numLayers; ++k)
        {
            const double e = a.layerEnergy[static_cast<std::size_t> (k) * count + m];
            sum += e;
            double* prefix = perLayer.data() + static_cast<std::size_t> (k) * (count + 1);
            prefix[m + 1] = prefix[m] + e;
        }
        energy[m + 1] = energy[m] + a.frameEnergy[m];
        layers[m + 1] = layers[m] + sum;
        movedLayers[m + 1] = movedLayers[m] + (a.movedEnergy.size() == count ? a.movedEnergy[m] : sum);
    }
}

bool LayerShareTable::window (double atSec, double halfWidthSec, int& first, int& last) const noexcept
{
    if (frames <= 0 || ! std::isfinite (atSec) || ! std::isfinite (halfWidthSec))
        return false;
    const double width = std::max (0.0, halfWidthSec) * framesPerSecond, at = atSec * framesPerSecond;
    const auto clampFrame = [this] (double m) { return static_cast<int> (std::clamp (m, 0.0, frames - 1.0)); };
    first = clampFrame (std::floor (at - width));
    last = std::max (first, clampFrame (std::ceil (at + width)));
    return true;
}

bool LayerShareTable::energies (double atSec, double halfWidthSec, bool moved, double& frame, double& layersTogether,
                                double* each) const noexcept
{
    int first = 0, last = 0;
    if (! window (atSec, halfWidthSec, first, last))
        return false;
    // Means per frame (windows of different widths compare).
    const auto from = static_cast<std::size_t> (first), to = static_cast<std::size_t> (last) + 1;
    const double perFrame = 1.0 / static_cast<double> (to - from);
    frame = (energy[to] - energy[from]) * perFrame;
    const double plain = (layers[to] - layers[from]) * perFrame;
    layersTogether = moved ? (movedLayers[to] - movedLayers[from]) * perFrame : plain;
    const double scale = (moved ? (plain > 1e-30 ? layersTogether / plain : 1.0) : 1.0) * perFrame;
    const auto stride = static_cast<std::size_t> (frames) + 1;
    for (int k = 0; k < numLayers; ++k)
    {
        const double* prefix = perLayer.data() + static_cast<std::size_t> (k) * stride;
        each[k] = (prefix[to] - prefix[from]) * scale;
    }
    return true;
}

double LayerShareTable::share (double atSec, double halfWidthSec, bool moved) const noexcept
{
    if (frames <= 0 || ! std::isfinite (atSec) || ! std::isfinite (halfWidthSec))
        return 1.0;
    // Frames [first, last], each clamped into the sample.
    const double width = std::max (0.0, halfWidthSec) * framesPerSecond, at = atSec * framesPerSecond;
    const auto clampFrame = [this] (double m) { return static_cast<int> (std::clamp (m, 0.0, frames - 1.0)); };
    const int first = clampFrame (std::floor (at - width)), last = std::max (first, clampFrame (std::ceil (at + width)));
    const double total = energy[static_cast<std::size_t> (last) + 1] - energy[static_cast<std::size_t> (first)];
    const std::vector<double>& part = moved ? movedLayers : layers;
    const double held = part[static_cast<std::size_t> (last) + 1] - part[static_cast<std::size_t> (first)];
    return total > 1e-20 ? std::clamp (held / total, 0.05, 1.0) : 1.0;
}

void Instrument::crossfadeGains (float shape, float& timeGain, float& tilesGain, InstrumentSettings::Quality quality) noexcept
{
    // Both engines over 0.4 .. 0.6 (eco 0.45 .. 0.55, high 0.35 .. 0.65).
    const double half = quality == InstrumentSettings::Quality::eco ? 0.05 : quality == InstrumentSettings::Quality::high ? 0.15 : 0.1;
    const double u = std::isfinite (shape) ? std::clamp ((static_cast<double> (shape) - (0.5 - half)) / (2.0 * half), 0.0, 1.0) : 0.0;
    timeGain = u >= 1.0 ? 0.0f : static_cast<float> (std::cos (halfPi * u));
    tilesGain = u <= 0.0 ? 0.0f : static_cast<float> (std::sin (halfPi * u));
}

} // namespace gss
