// GssAudioProcessor: loading samples, the analysis thread that decodes, analyses and builds the instruments,
// the slots' status and overviews, the analysis cache (split from PluginProcessor.cpp, 2026-11-09).

#include "plugin/PluginProcessor.h"
#include "plugin/ProcessorShared.h"
#include "plugin/SwitchParameter.h"
#include "plugin/ThreadPriority.h"
#include "core/Scale.h"
#include "core/asset/Parallel.h"  // AnalysisCancelled, parallelFor
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <thread>

using namespace gssproc;

// Decodes, converts and analyses the requested samples (A and B), hands the instruments built for
// them to the audio thread and frees the ones it hands back. Wakes every 100 ms (or when asked)
// to compare what is wanted (each slot's sample, the key and its sample key settings, the host
// rate, instruments dropped) with what it built last: a slot out of date is analysed again (one
// at a time, looking again after each), and once both are, the instrument for them is built and
// handed over. A slot unchanged keeps its analysis (shared with the instrument still playing).
// Keeps each slot's decoded audio at the current rate, so a key change only analyses again.
class GssAudioProcessor::AnalysisThread final : public juce::Thread
{
public:
    explicit AnalysisThread (GssAudioProcessor& p) : juce::Thread ("GSS analysis"), owner (p) {}

    void run() override
    {
        while (! threadShouldExit())
        {
            if (heldAt (AnalysisStop::idle))
                continue;
            delete owner.outgoing.exchange (nullptr, std::memory_order_acq_rel);
            std::array<Request, numSlots> r;
            {
                // A newer request for the slot being built cancels it (newRequest); these are
                // read, so the next build runs (unless the processor is going: the destructor
                // stops it under the same lock).
                const juce::ScopedLock lock (owner.requestLock);
                r = owner.request;
                if (! threadShouldExit())
                    owner.cancelBuild.store (false);
            }
            const double rate = owner.hostRate.load();
            const gss::Key key = owner.currentKey();
            const int epoch = owner.dropEpoch.load();
            if (rate > 0.0 && std::any_of (r.begin(), r.end(), [] (const Request& q) { return q.generation > 0; }))
            {
                int stale = -1;
                for (int s = 0; s < numSlots && stale < 0; ++s)
                    if (! (built[static_cast<std::size_t> (s)].want == wantFor (s, r[static_cast<std::size_t> (s)], rate, key)))
                        stale = s;
                if (stale >= 0)
                {
                    const auto i = static_cast<std::size_t> (stale);
                    {
                        const juce::ScopedLock lock (owner.requestLock);
                        if (owner.request[i].generation != r[i].generation)
                            continue;  // asked for another meanwhile: read it first
                        owner.buildingSlot.store (stale);
                    }
                    // An instrument not taken yet is out of date: free it before building.
                    delete owner.incoming.exchange (nullptr, std::memory_order_acq_rel);
                    buildSlot (stale, r[i], wantFor (stale, r[i], rate, key), rate, key);
                    owner.buildingSlot.store (-1);
                    continue;  // look again at once: the requests may have changed meanwhile
                }
                Handed now { {}, epoch, owner.wantsClassic(), owner.wantedRandomSteps(), owner.wantedPrismCopies() };
                for (std::size_t s = 0; s < numSlots; ++s)
                    now.wants[s] = built[s].want;
                if (! (now == handed))
                {
                    handed = now;
                    delete owner.incoming.exchange (nullptr, std::memory_order_acq_rel);
                    assemble (rate, key, now.classic, now.randomSteps, now.prismCopies);
                    continue;
                }
            }
            wait (100);
        }
    }

private:
    // What a slot's analysis is for: its request, the rate, and (with a sample) the key and its
    // sample key settings.
    struct Want
    {
        int generation = -1;
        double rate = 0.0;
        int key = -1;
        int align = -1;
        int split = -1;  // layers and split seed (with a sample)
        bool operator== (const Want&) const = default;
    };
    struct Built
    {
        Want want;
        std::shared_ptr<const gss::SlotAsset> asset;  // null: no sample, or it failed
        juce::String name, status;                    // the line for the editor
        juce::String note;                            // what the user should know of it though it loaded ("": nothing)
        std::uint64_t cacheKey = 0;                   // for the analysis cache once it plays (0: nothing to store)
        double rmsDb = -200.0;                        // the sample's sounding RMS (load-time level alignment)
    };
    struct Handed
    {
        std::array<Want, numSlots> wants;
        int epoch = -1;
        bool classic = false;
        int randomSteps = 0;
        gss::PrismCopies prismCopies {};
        bool operator== (const Handed&) const = default;
    };
    // Each slot's sample at the current rate, decoded, and its detected key.
    struct Source
    {
        juce::AudioBuffer<float> audio;
        int generation = -1;
        double rate = 0.0;
        std::uint64_t hash = 0;  // of its samples (the analysis cache's key)
        gss::KeyGuess detected;
        int detectedFor = -1;    // the generation detected (-1: none)
        // Its length before it was cut to maxSampleSeconds (0: it was not), found when its file
        // was read: kept for the request (`cutFor`: its generation), so it is still known when
        // the sample kept (already cut) is decoded again for another rate.
        double fullSeconds = 0.0;
        int cutFor = -1;
    };

    Want wantFor (int slot, const Request& r, double rate, const gss::Key& key) const noexcept
    {
        const bool source = r.hasSource();
        return { r.generation, rate, source ? keyCode (key) : -1, source ? owner.currentAlignCode (slot) : -1, source ? owner.currentSplitCode() : -1 };
    }

    // Tests: true while held at `where` (saying so), after waiting a little.
    bool heldAt (AnalysisStop where)
    {
        const auto i = static_cast<std::size_t> (where);
        if (! owner.analysisHeld[i].load())
        {
            owner.analysisParked[i].store (false);
            return false;
        }
        owner.analysisParked[i].store (true);
        wait (2);
        return true;
    }

    void publish (std::unique_ptr<GssSlot> slot)
    {
        while (heldAt (AnalysisStop::publish) && ! threadShouldExit())
        {
        }
        delete owner.incoming.exchange (slot.release(), std::memory_order_acq_rel);  // one the audio thread never took
        owner.published.signal();
    }

    // The instrument for the slots as built (A's sample, B's if any) handed over; then their
    // analyses go into the cache (after they play: the sound first).
    void assemble (double rate, const gss::Key& key, bool classic, int randomSteps, const gss::PrismCopies& prismCopies)
    {
        const auto records = [&] (GssSlot& slot) {
            slot.sampleRate = rate;
            slot.key = key;
            slot.split = -1;
            for (const Built& b : built)
                if (slot.split < 0 && b.want.split >= 0)
                    slot.split = b.want.split;  // (the same for every sample there is)
            slot.classic = classic;
            slot.randomSteps = randomSteps;
            slot.randomStepsPrepared = randomSteps;
            slot.prismCopies = prismCopies;
            slot.prismCopiesPrepared = prismCopies;
            for (std::size_t s = 0; s < numSlots; ++s)
            {
                slot.generation[s] = built[s].want.generation;
                slot.alignCode[s] = built[s].want.align;
            }
        };
        juce::String error;
        try
        {
            auto slot = std::make_unique<GssSlot>();
            records (*slot);
            // Every sample on the tracks; A's first and B's first (the first present of each).
            gss::Instrument::Pieces pieces;
            int firstA = -1, firstB = -1;
            for (int s = 0; s < numSlots; ++s)
            {
                const auto& asset = built[static_cast<std::size_t> (s)].asset;
                slot->pieces[static_cast<std::size_t> (s)] = asset;
                pieces.asset[static_cast<std::size_t> (trackOf (s))][static_cast<std::size_t> (pieceOf (s))] = asset.get();
                if (asset != nullptr && (trackOf (s) == 0 ? firstA : firstB) < 0)
                    (trackOf (s) == 0 ? firstA : firstB) = s;
            }
            slot->asset = firstA >= 0 ? built[static_cast<std::size_t> (firstA)].asset : nullptr;
            slot->empty = slot->asset == nullptr;
            slot->alignGain = levelAlignGain (firstA >= 0 ? built[static_cast<std::size_t> (firstA)].rmsDb : -200.0);  // (B follows A, Match B to A)
            if (! slot->empty)
            {
                const gss::SlotAsset& a = *slot->asset;
                slot->assetB = firstB >= 0 ? built[static_cast<std::size_t> (firstB)].asset : nullptr;
                slot->layouts.build (a.sampleRate, a.fftSize, gss::timeBandSemitones (0.6f));
                // Random steps' and prism copies' streams within a limit on the voices' memory (K8):
                // fewer steps past it, then fewer copies.
                constexpr std::size_t voicesLimit = 1200u * 1000u * 1000u;
                gss::PrismCopies copies = prismCopies;
                for (int steps = randomSteps;;)
                {
                    const int most = gss::particle::mostCopies (copies);
                    bool fits = true;
                    try
                    {
                        slot->instrument.prepare (pieces, slot->layouts, &owner.workers, latencySamples, 0, classic, steps, copies);
                        fits = (steps == 0 && most == 0) || slot->instrument.bytes() <= voicesLimit;
                    }
                    catch (const std::bad_alloc&)
                    {
                        if (steps == 0 && most == 0)
                            throw;
                        fits = false;
                    }
                    slot->randomStepsPrepared = steps;
                    slot->prismCopiesPrepared = copies;
                    if (fits)
                        break;
                    if (steps > 0)
                        --steps;
                    else
                        for (auto& n : copies)  // (every layer one copy fewer than the most)
                            n = static_cast<std::uint8_t> (std::min (static_cast<int> (n), most - 1));
                }
                slot->instrument.setParticleSink (&owner.particleFan);
                slot->rootMidi = 60 + key.rootPc;
                slot->lengthSeconds = a.numSamples / rate;
            }
            const bool ready = ! slot->empty;
            const int preparedSteps = slot->randomStepsPrepared, preparedCopies = gss::particle::mostCopies (slot->prismCopiesPrepared);
            const int prismVoices = gss::particle::mostCopies (prismCopies);
            publish (std::move (slot));
            juce::String statusA = trackStatus (0), problemA = trackProblem (0);
            const auto held = [&] (const juce::String& what) {
                statusA << "; " << what;
                problemA << (problemA.isEmpty() ? "" : "; ") << what.substring (0, 1).toUpperCase() << what.substring (1);
            };
            if (ready && randomSteps > 0 && ! (randomSteps == preparedSteps))
                held ("pitch random held to +-" + juce::String (preparedSteps) + " steps (memory)");
            if (ready && prismVoices > 0 && preparedCopies < prismVoices)
                held ("prism held to " + juce::String (preparedCopies) + " copies (memory)");
            // (into the cache before it says so: a project opened at once finds them there)
            for (auto& b : built)
                if (b.cacheKey != 0 && b.asset != nullptr)
                {
                    const juce::ScopedLock lock (owner.cacheLock);
                    if (owner.analysisCache != nullptr)
                        owner.analysisCache->store (b.cacheKey, *b.asset);
                    b.cacheKey = 0;
                }
            owner.setBuilt (statusA, trackStatus (1), ready, problemA, trackProblem (1));
            return;
        }
        catch (const std::exception& e)
        {
            error = e.what();
        }
        catch (...)
        {
            error = "unexpected error";
        }
        // The instrument could not be made: nothing plays.
        auto empty = std::make_unique<GssSlot>();
        records (*empty);
        empty->empty = true;
        publish (std::move (empty));
        const juce::String failed = "Could not load " + built[0].name + ": " + error;
        owner.setBuilt (failed, trackStatus (1), false, failed, trackProblem (1));
    }

    // What the user should know about a track's samples ("": nothing): those that could not be
    // loaded and why, those cut to the limit.
    juce::String trackProblem (int track) const
    {
        juce::String problem;
        for (int s = track; s < numSlots; s += 2)
        {
            const Built& b = built[static_cast<std::size_t> (s)];
            const juce::String part = b.asset != nullptr ? b.note : b.status.startsWith ("Could not") ? b.status : juce::String();
            if (part.isNotEmpty())
                problem << (problem.isEmpty() ? "" : "; ") << part;
        }
        return problem;
    }

    // A track's line for the editor: its first sample's, how many more it has, and why any of
    // them could not be loaded.
    juce::String trackStatus (int track) const
    {
        juce::String line, failed;
        int more = 0, any = 0;
        for (int s = track; s < numSlots; s += 2)
            any += built[static_cast<std::size_t> (s)].asset != nullptr ? 1 : 0;
        for (int s = track; s < numSlots; s += 2)
        {
            const Built& b = built[static_cast<std::size_t> (s)];
            if (b.asset == nullptr)
            {
                if (b.status.startsWith ("Could not"))
                    failed << (failed.isEmpty() ? "" : "; ") << b.status;
                else if (line.isEmpty() && any == 0 && b.status.isNotEmpty())
                    line = b.status;  // ("No sample loaded")
                continue;
            }
            if (line.isEmpty())
                line = b.status;
            else
                ++more;
        }
        if (more > 0)
            line << " (+" << more << (more == 1 ? " more sample" : " more samples") << ")";
        if (failed.isNotEmpty())
            line = line.isEmpty() ? failed : line + "; " + failed;
        return line;
    }

    void buildSlot (int slotIndex, const Request& r, const Want& want, double rate, const gss::Key& key)
    {
        const auto s = static_cast<std::size_t> (slotIndex);
        Built& b = built[s];
        const Want before = finished[s];
        b = Built {};
        b.want = want;
        b.name = r.name;
        if (! r.hasSource())
        {
            b.status = slotIndex == slotA ? "No sample loaded" : "";
            owner.setOverview (slotIndex, nullptr);
            // (its sample's memory let go: decoded, and kept for the project)
            sources[s] = Source {};
            {
                const juce::ScopedLock lock (owner.embedLock);
                owner.embedded[s] = Embedded {};
            }
            return;
        }
        Source& src = sources[s];
        juce::String error;
        try
        {
            // The same sound split again (2026-11-07: the layers' count shows while it changes).
            const bool sameSound = before.generation == want.generation && before.rate == want.rate && before.key == want.key
                                && before.align == want.align && before.split >= 0 && want.split >= 0;
            const int layersBefore = (before.split >> 16) & 31, layersNow = (want.split >> 16) & 31;
            if (sameSound && layersBefore != layersNow)
                owner.setStatus (slotIndex, "Splitting " + r.name + " into " + juce::String (layersNow) + " layers...", true);
            else if (sameSound && before.split != want.split)
                owner.setStatus (slotIndex, "Splitting " + r.name + " again...", true);
            else
                owner.setStatus (slotIndex, "Analysing " + r.name + " (" + keyName (key) + ", " + juce::String (rate / 1000.0, 1) + " kHz)...", true);
            const auto started = juce::Time::getMillisecondCounterHiRes();
            if (src.generation != r.generation || src.rate != rate)
            {
                src.generation = -1;
                src.detectedFor = -1;
                if (src.cutFor != r.generation)
                {
                    src.cutFor = r.generation;  // (another sample: not cut, unless it is found to be below)
                    src.fullSeconds = 0.0;
                }
                juce::AudioBuffer<float> audio;
                double fileRate = r.audioRate;
                std::shared_ptr<const juce::MemoryBlock> kept;  // this request's sample, made lossless before (another rate now)
                float keptScale = 1.0f;
                if (r.flac == nullptr)
                {
                    const juce::ScopedLock lock (owner.embedLock);
                    if (owner.embedded[s].generation == r.generation && owner.embedded[s].flac != nullptr)
                    {
                        kept = owner.embedded[s].flac;
                        keptScale = owner.embedded[s].scale;
                    }
                }
                if (kept != nullptr)
                {
                    if (! decodeFlac (*kept, keptScale, audio, fileRate))
                        error = "the sample kept could not be read";
                }
                else if (r.flac != nullptr)
                {
                    if (! decodeFlac (*r.flac, r.flacScale, audio, fileRate))
                        error = "the sample saved with the project could not be read";
                    const juce::ScopedLock lock (owner.embedLock);
                    owner.embedded[s] = { r.flac, r.flacScale, r.generation };  // (kept as it was saved)
                }
                else if (r.audio != nullptr)
                {
                    const int length = std::min (r.audio->getNumSamples(), static_cast<int> (maxSampleSeconds * fileRate));
                    if (length < r.audio->getNumSamples() && fileRate > 0.0)
                        src.fullSeconds = r.audio->getNumSamples() / fileRate;
                    audio.setSize (2, std::max (0, length));
                    for (int c = 0; c < 2 && length > 0; ++c)
                        audio.copyFrom (c, 0, *r.audio, std::min (c, r.audio->getNumChannels() - 1), 0, length);
                }
                else
                    read (r.file, audio, fileRate, error, src.fullSeconds);
                if (error.isEmpty() && (audio.getNumSamples() == 0 || fileRate <= 0.0))
                    error = "no audio in it";
                if (error.isEmpty())
                {
                    // (the samples on the tracks in all within maxTotalSeconds: the memory)
                    double others = 0.0;
                    for (int k = 0; k < numSlots; ++k)
                        if (k != slotIndex && owner.requestHasSource[static_cast<std::size_t> (k)].load() && sources[static_cast<std::size_t> (k)].rate > 0.0)
                            others += sources[static_cast<std::size_t> (k)].audio.getNumSamples() / sources[static_cast<std::size_t> (k)].rate;
                    if (others + audio.getNumSamples() / fileRate > maxTotalSeconds + 0.5)
                        error = "the samples on the tracks would come to more than " + juce::String (juce::roundToInt (maxTotalSeconds / 60.0))
                              + " minutes in all";
                }
                if (error.isEmpty())
                {
                    // For the project: the sample lossless, once (not again for another rate).
                    bool alreadyKept = false;
                    {
                        const juce::ScopedLock lock (owner.embedLock);
                        alreadyKept = owner.embedded[s].generation == r.generation && owner.embedded[s].flac != nullptr;
                    }
                    if (! alreadyKept)
                    {
                        // ... and the audio analysed is that one's, decoded: a project reopened
                        // (from it) analyses the very same samples, plays the same and finds the
                        // same analysis in the cache (24-bit conversion is not exact both ways).
                        float scale = 1.0f;
                        auto flac = encodeFlac (audio, fileRate, scale);
                        if (flac != nullptr)
                        {
                            juce::AudioBuffer<float> decoded;
                            double decodedRate = fileRate;
                            if (decodeFlac (*flac, scale, decoded, decodedRate) && decoded.getNumSamples() == audio.getNumSamples())
                                audio = std::move (decoded);
                        }
                        gss::throwIfCancelled (&owner.cancelBuild);
                        const juce::ScopedLock lock (owner.embedLock);
                        owner.embedded[s] = { std::move (flac), scale, r.generation };
                    }
                    src.audio = std::abs (fileRate - rate) > 0.5 ? resample (audio, fileRate, rate) : std::move (audio);
                    src.generation = r.generation;
                    src.rate = rate;
                    const auto bytes = static_cast<std::size_t> (src.audio.getNumSamples()) * sizeof (float);
                    src.hash = gss::hashBytes (src.audio.getReadPointer (1), bytes, gss::hashBytes (src.audio.getReadPointer (0), bytes));
                }
            }
            if (error.isEmpty())
            {
                const float* channels[2] = { src.audio.getReadPointer (0), src.audio.getReadPointer (1) };
                const int sampleRate = juce::roundToInt (rate);
                gss::AssetBuildOptions options;
                options.threads = std::clamp (static_cast<int> (std::thread::hardware_concurrency()) / 2, 1, 4);  // leave the host its cores
                options.cancel = &owner.cancelBuild;
                options.numLayers = std::clamp ((want.split / 65536) % 32, 2, 16);
                const int retune = want.split / 65536 / 32;
                options.retuneMs = retune * 10.0;
                const int seedIndex = want.split % 65536;
                options.seed = 1 + static_cast<std::uint64_t> (seedIndex);
                // The sample's own key (PRODUCT_SPEC §3): set by hand, else detected (once per
                // sample) if confidently; else none, and it is snapped as it is.
                const int align = want.align;
                const int chosen = align / 3, mode = align % 3;
                if (chosen == 0 && src.detectedFor != src.generation)  // (not needed while the key is set by hand)
                {
                    src.detected = gss::detectKey (channels, 2, src.audio.getNumSamples(), sampleRate, options.threads, options.cancel);
                    src.detectedFor = src.generation;
                }
                juce::String keyInfo;
                if (chosen > 0)
                {
                    options.sourceKey = gss::Key { (chosen - 1) / 2, (chosen - 1) % 2 == 0 ? gss::Mode::major : gss::Mode::minor };
                    options.alignSource = true;
                    keyInfo = "sample in " + keyName (options.sourceKey) + " (set)";
                }
                else if (src.detected.confident())
                {
                    options.sourceKey = src.detected.key;
                    options.alignSource = true;
                    keyInfo = "sample in " + keyName (src.detected.key) + " (detected, r " + juce::String (src.detected.r, 2) + ")";
                }
                else
                    keyInfo = "sample key not detected (best " + keyName (src.detected.key) + ", r " + juce::String (src.detected.r, 2)
                            + "): snapped as it is";
                if (options.alignSource && static_cast<gss::AlignMode> (mode) == gss::AlignMode::none)
                {
                    options.alignSource = false;  // "No shift": snapped straight into the target key
                    keyInfo << ", not shifted";
                }
                else if (options.alignSource)
                {
                    options.alignShift = gss::alignShift (options.sourceKey, key, static_cast<gss::AlignMode> (mode));
                    keyInfo << ", moved " << (options.alignShift > 0 ? "+" : "") << options.alignShift << " st ("
                            << alignNames[mode].toLowerCase() << ") into " << keyName (key);
                }
                // From the analysis cache if it has this one (the same audio, rate, keys, version).
                const std::int64_t keyFields[] { analysisVersion, static_cast<std::int64_t> (gss::assetFileVersion), sampleRate,
                                                 src.audio.getNumSamples(), key.rootPc, static_cast<int> (key.mode), options.alignSource ? 1 : 0,
                                                 options.sourceKey.rootPc, static_cast<int> (options.sourceKey.mode), options.alignShift,
                                                 options.numLayers, options.fftSize, options.hop };
                std::uint64_t cacheKey = gss::hashBytes (keyFields, sizeof keyFields, src.hash);
                if (seedIndex != 0 || retune != 0)  // (the first split's keys at once as before)
                {
                    const std::int64_t more[] { seedIndex, retune };
                    cacheKey = gss::hashBytes (more, sizeof more, cacheKey);
                }
                auto asset = std::make_shared<gss::SlotAsset>();
                bool fromCache = false;
                {
                    const juce::ScopedLock lock (owner.cacheLock);
                    fromCache = owner.analysisCache != nullptr && owner.analysisCache->load (cacheKey, *asset)
                             && asset->sampleRate == sampleRate && asset->numSamples == src.audio.getNumSamples();
                }
                if (! fromCache)
                    *asset = gss::buildSlotAsset (channels, 2, src.audio.getNumSamples(), sampleRate, key, options);
                const double length = src.audio.getNumSamples() / rate;
                const double seconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
                b.status = "Ready: " + r.name + ", " + keyName (key);
                if (slotIndex == slotA)
                    b.status << " (root key " << rootNames[key.rootPc] << "4)";
                b.status << ", " << juce::String (length, 1) << " s at " << juce::String (rate / 1000.0, 1) << " kHz, "
                         << (fromCache ? "from the analysis cache in " : "analysed in ") << juce::String (seconds, 1) << " s; " << keyInfo;
                if (src.cutFor == r.generation && src.fullSeconds > maxSampleSeconds)
                {
                    const int full = juce::roundToInt (src.fullSeconds);
                    b.note = "Only the first " + juce::String (juce::roundToInt (maxSampleSeconds / 60.0)) + " min of " + r.name + " are used (it is "
                           + juce::String (full / 60) + ":" + juce::String (full % 60).paddedLeft ('0', 2) + " long)";
                }
                owner.setOverview (slotIndex, makeOverview (*asset, src.audio, r.name, keyInfo, options.alignSource ? options.sourceKey : key, options.threads));
                b.rmsDb = gss::soundingRmsDb (channels, 2, src.audio.getNumSamples(), static_cast<int> (std::lround (sampleRate)));
                b.asset = std::move (asset);
                b.cacheKey = fromCache ? 0 : cacheKey;
                finished[s] = want;
                return;
            }
        }
        catch (const gss::AnalysisCancelled&)
        {
            b = Built {};  // not built: looked at again (a newer request is waiting)
            return;
        }
        catch (const std::exception& e)
        {
            error = e.what();
        }
        catch (...)
        {
            error = "unexpected error";
        }
        if (threadShouldExit())
            return;
        // Failed: this slot plays nothing (not the sample before).
        b.asset = nullptr;
        b.status = "Could not load " + r.name + ": " + error;
        owner.setOverview (slotIndex, nullptr);
    }

    // The sample at a glance for the editor: the waveform (both channels), each layer's level and
    // spectrum over time, the whole spectrum in semitones and the key its lines show (S3-8).
    static std::shared_ptr<const Overview> makeOverview (const gss::SlotAsset& a, const juce::AudioBuffer<float>& audio, const juce::String& name,
                                                         const juce::String& keyInfo, const gss::Key& keyShown, int threads)
    {
        auto o = std::make_shared<Overview>();
        constexpr int columns = Overview::columns;
        o->name = name;
        o->keyShown = keyShown;
        o->keyInfo = keyInfo;
        o->hits = a.hits;
        o->seconds = static_cast<double> (audio.getNumSamples()) / a.sampleRate;
        o->sampleRate = static_cast<double> (a.sampleRate);
        o->waveMin.assign (columns, 0.0f);
        o->waveMax.assign (columns, 0.0f);
        const int n = audio.getNumSamples();
        for (int c = 0; c < columns && n > 0; ++c)
        {
            const int from = static_cast<int> (static_cast<juce::int64> (c) * n / columns);
            const int to = std::max (from + 1, static_cast<int> (static_cast<juce::int64> (c + 1) * n / columns));
            float lo = 0.0f, hi = 0.0f;
            for (int ch = 0; ch < std::min (2, audio.getNumChannels()); ++ch)
            {
                const auto range = juce::FloatVectorOperations::findMinAndMax (audio.getReadPointer (ch) + from, std::min (to, n) - from);
                lo = std::min (lo, range.getStart());
                hi = std::max (hi, range.getEnd());
            }
            o->waveMin[static_cast<std::size_t> (c)] = std::max (-1.0f, lo);  // float files may go past full scale
            o->waveMax[static_cast<std::size_t> (c)] = std::min (1.0f, hi);
        }
        const auto frames = static_cast<std::size_t> (a.numFrames);
        o->layers = a.layerEnergy.size() == static_cast<std::size_t> (a.numLayers) * frames ? a.numLayers : 0;
        o->layerLevel.assign (static_cast<std::size_t> (o->layers) * columns, 0.0f);
        std::vector<double> mean (o->layerLevel.size(), 0.0);
        double loudest = 1e-30;
        for (int k = 0; k < o->layers; ++k)
            for (int c = 0; c < columns; ++c)
            {
                const auto from = static_cast<std::size_t> (c) * frames / columns;
                const auto to = std::max (from + 1, static_cast<std::size_t> (c + 1) * frames / columns);
                double sum = 0.0;
                for (std::size_t m = from; m < std::min (to, frames); ++m)
                    sum += a.layerEnergy[static_cast<std::size_t> (k) * frames + m];
                const double e = sum / static_cast<double> (std::max<std::size_t> (1, std::min (to, frames) - from));
                mean[static_cast<std::size_t> (k) * columns + static_cast<std::size_t> (c)] = e;
                loudest = std::max (loudest, e);
            }
        for (std::size_t i = 0; i < mean.size(); ++i)
            o->layerLevel[i] = static_cast<float> (std::clamp ((10.0 * std::log10 (mean[i] / loudest + 1e-12) + 50.0) / 50.0, 0.0, 1.0));
        layerSpectra (a, *o, threads);
        wholeSpectrum (a, *o, threads);
        return o;
    }

    // Layer k at (frame m, bin b) is magnitude x W[b][k] x H[k][m] (SlotAsset): its power summed
    // into the overview's cells (columns of frames, rows of bins), both channels.
    static void layerSpectra (const gss::SlotAsset& a, Overview& o, int threads)
    {
        constexpr int columns = Overview::columns, rows = Overview::spectrumRows;
        const int layers = o.layers, frames = a.numFrames, bins = a.numBins;
        if (layers <= 0 || frames <= 0 || a.W.size() != static_cast<std::size_t> (bins) * static_cast<std::size_t> (layers)
            || a.H.size() != static_cast<std::size_t> (layers) * static_cast<std::size_t> (frames)
            || a.magnitude.size() < 2 * static_cast<std::size_t> (frames) * static_cast<std::size_t> (bins))
            return;
        // Each bin's row (-1: outside the range).
        std::vector<int> rowOf (static_cast<std::size_t> (bins), -1);
        const double binHz = static_cast<double> (a.sampleRate) / a.fftSize;
        const double span = std::log (Overview::spectrumHighHz / Overview::spectrumLowHz);
        for (int b = 1; b < bins; ++b)
        {
            const double x = std::log (b * binHz / Overview::spectrumLowHz) / span;
            if (x >= 0.0 && x < 1.0)
                rowOf[static_cast<std::size_t> (b)] = static_cast<int> (x * rows);
        }
        std::vector<double> sums (static_cast<std::size_t> (layers) * rows * columns, 0.0);
        gss::parallelFor (columns, std::max (1, threads), [&] (int begin, int end, int) {
            std::vector<double> cell (static_cast<std::size_t> (layers) * rows);
            for (int c = begin; c < end; ++c)
            {
                std::fill (cell.begin(), cell.end(), 0.0);
                const int from = static_cast<int> (static_cast<long long> (c) * frames / columns);
                const int to = std::max (from + 1, static_cast<int> (static_cast<long long> (c + 1) * frames / columns));
                for (int m = from; m < std::min (to, frames); ++m)
                {
                    const gss::dsp::half* left = a.magnitudeFrame (0, m);
                    const gss::dsp::half* right = a.magnitudeFrame (1, m);
                    for (int b = 1; b < bins; ++b)
                    {
                        const int row = rowOf[static_cast<std::size_t> (b)];
                        if (row < 0)
                            continue;
                        const double l = gss::dsp::halfToFloat (left[b]), r = gss::dsp::halfToFloat (right[b]);
                        const double e = l * l + r * r;
                        if (e <= 0.0)
                            continue;
                        const float* w = a.W.data() + static_cast<std::size_t> (b) * static_cast<std::size_t> (layers);
                        for (int k = 0; k < layers; ++k)
                        {
                            const double h = a.H[static_cast<std::size_t> (k) * static_cast<std::size_t> (frames) + static_cast<std::size_t> (m)];
                            const double v = w[k] * h;
                            cell[static_cast<std::size_t> (k) * rows + static_cast<std::size_t> (row)] += e * v * v;
                        }
                    }
                }
                for (int k = 0; k < layers; ++k)
                    for (int row = 0; row < rows; ++row)
                        sums[(static_cast<std::size_t> (k) * rows + static_cast<std::size_t> (row)) * columns + static_cast<std::size_t> (c)]
                            = cell[static_cast<std::size_t> (k) * rows + static_cast<std::size_t> (row)];
            }
        });
        layerPlaces (sums, o);
        double loudest = 1e-30;
        for (double v : sums)
            loudest = std::max (loudest, v);
        o.layerSpectrum.resize (sums.size());
        for (std::size_t i = 0; i < sums.size(); ++i)
            o.layerSpectrum[i] = static_cast<float> (std::clamp ((10.0 * std::log10 (sums[i] / loudest + 1e-12) + 60.0) / 60.0, 0.0, 1.0));
    }

    // Each layer's place in pitch from its cells' power ([layer][row][column], rows of
    // layerSpectrum): summed over time; the notes below which 10 % and 90 % of it lie (within a
    // row, in proportion) and its log-frequency centroid.
    static void layerPlaces (const std::vector<double>& sums, Overview& o)
    {
        constexpr int columns = Overview::columns, rows = Overview::spectrumRows;
        const auto layers = static_cast<std::size_t> (o.layers);
        const double span = std::log2 (static_cast<double> (Overview::spectrumHighHz) / Overview::spectrumLowHz);
        const auto noteAt = [span] (double row) {  // row 0 .. rows (edges), as a MIDI note
            return 69.0 + 12.0 * (std::log2 (Overview::spectrumLowHz / 440.0) + span * row / rows);
        };
        o.layerLowNote.assign (layers, 60.0f);
        o.layerHighNote.assign (layers, 60.0f);
        o.layerCentreNote.assign (layers, 60.0f);
        for (std::size_t k = 0; k < layers; ++k)
        {
            std::array<double, rows> power {};
            double total = 0.0, centre = 0.0;
            for (int row = 0; row < rows; ++row)
            {
                const double* cells = sums.data() + (k * rows + static_cast<std::size_t> (row)) * columns;
                for (int c = 0; c < columns; ++c)
                    power[static_cast<std::size_t> (row)] += cells[c];
                total += power[static_cast<std::size_t> (row)];
                centre += power[static_cast<std::size_t> (row)] * noteAt (row + 0.5);
            }
            if (total <= 0.0)
                continue;
            const auto below = [&] (double share) {  // the note below which `share` of the power lies
                double sum = 0.0;
                for (int row = 0; row < rows; ++row)
                {
                    const double here = power[static_cast<std::size_t> (row)];
                    if (sum + here >= share * total && here > 0.0)
                        return noteAt (row + (share * total - sum) / here);
                    sum += here;
                }
                return noteAt (rows);
            };
            o.layerLowNote[k] = static_cast<float> (below (0.1));
            o.layerHighNote[k] = static_cast<float> (below (0.9));
            o.layerCentreNote[k] = static_cast<float> (std::clamp (centre / total, static_cast<double> (o.layerLowNote[k]),
                                                                   static_cast<double> (o.layerHighNote[k])));
        }
    }

    // The whole sample's spectrum in semitone rows (S3-8): each frame's power at full level (the
    // stored magnitude x sum of W H: all layers), both channels; a peak region's power at its
    // measured pitch (split between the two nearest rows: in the bass a bin is wider than a
    // semitone, so bin by bin would leave rows empty), the rest bin by bin; summed into columns
    // of frames, in dB of the loudest cell.
    static void wholeSpectrum (const gss::SlotAsset& a, Overview& o, int threads)
    {
        constexpr int columns = Overview::columns, rows = Overview::noteRows;
        const int layers = a.numLayers, frames = a.numFrames, bins = a.numBins;
        if (layers <= 0 || frames <= 0 || bins <= 1 || a.W.size() != static_cast<std::size_t> (bins) * static_cast<std::size_t> (layers)
            || a.H.size() != static_cast<std::size_t> (layers) * static_cast<std::size_t> (frames)
            || a.magnitude.size() < 2 * static_cast<std::size_t> (frames) * static_cast<std::size_t> (bins)
            || a.regionStart.size() != static_cast<std::size_t> (frames) + 1)
            return;
        const double binHz = static_cast<double> (a.sampleRate) / a.fftSize;
        std::vector<double> sums (static_cast<std::size_t> (rows) * columns, 0.0);
        gss::parallelFor (columns, std::max (1, threads), [&] (int begin, int end, int) {
            std::vector<double> energy (static_cast<std::size_t> (bins)), cell (static_cast<std::size_t> (rows));
            const auto add = [&cell] (double hz, double e) {
                if (hz <= 0.0 || e <= 0.0)
                    return;
                const double x = 69.0 + 12.0 * std::log2 (hz / 440.0) - Overview::noteLow;
                if (x < -1.0 || x >= rows)
                    return;
                const int row = static_cast<int> (std::floor (x));
                const double up = x - row;
                if (row >= 0)
                    cell[static_cast<std::size_t> (row)] += e * (1.0 - up);
                if (row + 1 < rows)
                    cell[static_cast<std::size_t> (row + 1)] += e * up;
            };
            for (int c = begin; c < end; ++c)
            {
                std::fill (cell.begin(), cell.end(), 0.0);
                const int from = static_cast<int> (static_cast<long long> (c) * frames / columns);
                const int to = std::max (from + 1, static_cast<int> (static_cast<long long> (c + 1) * frames / columns));
                for (int m = from; m < std::min (to, frames); ++m)
                {
                    const gss::dsp::half* left = a.magnitudeFrame (0, m);
                    const gss::dsp::half* right = a.magnitudeFrame (1, m);
                    for (int b = 0; b < bins; ++b)
                    {
                        const float* w = a.W.data() + static_cast<std::size_t> (b) * static_cast<std::size_t> (layers);
                        double wh = 0.0;
                        for (int k = 0; k < layers; ++k)
                            wh += w[k] * a.H[static_cast<std::size_t> (k) * static_cast<std::size_t> (frames) + static_cast<std::size_t> (m)];
                        const double l = gss::dsp::halfToFloat (left[b]), r = gss::dsp::halfToFloat (right[b]);
                        energy[static_cast<std::size_t> (b)] = (l * l + r * r) * wh * wh;
                    }
                    const std::uint32_t first = a.regionStart[static_cast<std::size_t> (m)], last = a.regionStart[static_cast<std::size_t> (m) + 1];
                    for (std::uint32_t q = first; q < last; ++q)
                    {
                        const int lo = a.regionLo[q], hi = q + 1 < last ? a.regionLo[q + 1] : bins;
                        if (a.regionPc[q] >= 0 && a.regionHz[q] > 0.0f)
                        {
                            double e = 0.0;
                            for (int b = lo; b < hi; ++b)
                                e += energy[static_cast<std::size_t> (b)];
                            add (a.regionHz[q], e);
                        }
                        else
                            for (int b = std::max (1, lo); b < hi; ++b)
                                add (b * binHz, energy[static_cast<std::size_t> (b)]);
                    }
                }
                for (int row = 0; row < rows; ++row)
                    sums[static_cast<std::size_t> (row) * columns + static_cast<std::size_t> (c)] = cell[static_cast<std::size_t> (row)];
            }
        });
        double loudest = 1e-30;
        for (double v : sums)
            loudest = std::max (loudest, v);
        o.spectrum.resize (sums.size());
        for (std::size_t i = 0; i < sums.size(); ++i)
            o.spectrum[i] = static_cast<float> (std::clamp ((10.0 * std::log10 (sums[i] / loudest + 1e-12) + 60.0) / 60.0, 0.0, 1.0));
    }

    // (fullSeconds: the file's length if it is longer than what is read, else left as it is)
    static void read (const juce::File& file, juce::AudioBuffer<float>& audio, double& fileRate, juce::String& error, double& fullSeconds)
    {
        if (! file.existsAsFile())
        {
            error = "the file is missing (" + file.getFullPathName() + ")";
            return;
        }
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr || reader->sampleRate <= 0.0)
        {
            error = "not a readable audio file";
            return;
        }
        fileRate = reader->sampleRate;
        const auto length = static_cast<int> (std::min<juce::int64> (reader->lengthInSamples, static_cast<juce::int64> (maxSampleSeconds * fileRate)));
        if (length < reader->lengthInSamples)
            fullSeconds = static_cast<double> (reader->lengthInSamples) / fileRate;
        audio.setSize (2, std::max (0, length));
        audio.clear();
        if (length <= 0 || ! reader->read (&audio, 0, length, 0, true, reader->numChannels > 1))
        {
            error = "could not read the audio";
            return;
        }
        if (reader->numChannels == 1)
            audio.copyFrom (1, 0, audio, 0, 0, length);
    }

    GssAudioProcessor& owner;
    std::array<Built, numSlots> built;    // each slot's analysis as last built
    std::array<Want, numSlots> finished;  // ... what the last one that finished was for (the status says what a new one does)
    Handed handed;                        // what the last instrument handed over was built from
    std::array<Source, numSlots> sources;
};

void GssAudioProcessor::AnalysisThreadDeleter::operator() (AnalysisThread* thread) const noexcept
{
    delete thread;
}

void GssAudioProcessor::startAnalysis()
{
    analysis.reset (new AnalysisThread (*this));
    analysis->startThread (juce::Thread::Priority::low);
}

void GssAudioProcessor::stopAnalysis()
{
    {
        // An analysis under way stops within a few hundred milliseconds (and none starts: the
        // thread reads requests under this lock and only clears the flag while not exiting).
        const juce::ScopedLock lock (requestLock);
        analysis->signalThreadShouldExit();
        cancelBuild.store (true);
    }
    analysis->notify();
    analysis->stopThread (30000);
}

void GssAudioProcessor::wakeAnalysis()
{
    analysis->notify();
}

juce::AudioBuffer<float> GssAudioProcessor::resample (const juce::AudioBuffer<float>& in, double fromRate, double toRate)
{
    const double ratio = fromRate / toRate;  // input samples per output sample
    const int length = static_cast<int> (std::floor (in.getNumSamples() / ratio));
    // The interpolator puts out its input 100 input samples late: make that many more outputs
    // (it reads zeros past the end) and drop the first ones.
    const int skip = static_cast<int> (std::lround (juce::WindowedSincInterpolator::getBaseLatency() / ratio));
    std::vector<float> staging (static_cast<std::size_t> (length + skip));
    juce::AudioBuffer<float> out (in.getNumChannels(), length);
    for (int c = 0; c < in.getNumChannels(); ++c)
    {
        juce::WindowedSincInterpolator interpolator;
        interpolator.process (ratio, in.getReadPointer (c), staging.data(), length + skip, in.getNumSamples(), 0);
        out.copyFrom (c, 0, staging.data() + skip, length);
    }
    return out;
}

void GssAudioProcessor::newRequest (int slot, Request r)
{
    const auto s = static_cast<std::size_t> (std::clamp (slot, 0, numSlots - 1));
    {
        const juce::ScopedLock lock (requestLock);
        r.generation = request[s].generation + 1;
        request[s] = std::move (r);
        requestGeneration[s].store (request[s].generation);
        requestHasSource[s].store (request[s].hasSource());
        if (buildingSlot.load() == static_cast<int> (s))
            cancelBuild.store (true);  // the build under way is for an older request: stop it
    }
    analysis->notify();
}

// The status before the request: the analysis thread's answer to it always comes after.
void GssAudioProcessor::loadSample (const juce::File& file, int slot, bool newClip, double startSec)
{
    if (newClip)
        setClip (slot, gss::Clip { std::isfinite (startSec) ? std::max (0.0, startSec) : 0.0, -1.0, 0.0, -1.0, false });  // (at its own length)
    setStatus (slot, "Loading " + file.getFileName() + "...", true);
    newRequest (slot, Request { file, file.getLastModificationTime(), nullptr, 0.0, file.getFileName(), 0 });
}

void GssAudioProcessor::loadSampleForTests (const juce::AudioBuffer<float>& audio, double sampleRate, const juce::String& name, int slot,
                                            double startSec)
{
    setClip (slot, gss::Clip { std::max (0.0, startSec), -1.0, 0.0, -1.0, false });
    setStatus (slot, "Loading " + name + "...", true);
    newRequest (slot, Request { {}, {}, std::make_shared<juce::AudioBuffer<float>> (audio), sampleRate, name, 0 });
}

int GssAudioProcessor::freeSlot (int track) const
{
    const juce::ScopedLock lock (requestLock);
    for (int s = std::clamp (track, 0, 1); s < numSlots; s += 2)
        if (! request[static_cast<std::size_t> (s)].hasSource())
            return s;
    return -1;
}

void GssAudioProcessor::clearSample (int slot)
{
    setStatus (slot, slot == slotA ? "No sample loaded" : "", false);
    newRequest (slot, Request {});
}

void GssAudioProcessor::holdAnalysisForTests (AnalysisStop where, bool hold)
{
    const auto i = static_cast<std::size_t> (where);
    if (hold)
        analysisParked[i].store (false);  // not a wait from an earlier hold
    analysisHeld[i].store (hold);
    analysis->notify();
}

bool GssAudioProcessor::waitForAnalysisStopForTests (AnalysisStop where)
{
    const auto i = static_cast<std::size_t> (where);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds (60);
    while (! analysisParked[i].load())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }
    return true;
}

juce::File GssAudioProcessor::getSampleFile (int slot) const
{
    const juce::ScopedLock lock (requestLock);
    return request[static_cast<std::size_t> (std::clamp (slot, 0, numSlots - 1))].file;
}

bool GssAudioProcessor::hasSample (int slot) const
{
    const juce::ScopedLock lock (requestLock);
    return request[static_cast<std::size_t> (std::clamp (slot, 0, numSlots - 1))].hasSource();
}

void GssAudioProcessor::setStatus (int slot, const juce::String& text, bool busy)
{
    const juce::ScopedLock lock (statusLock);
    if (slot >= 2 && text.isEmpty() && ! busy)
        return;  // (a track's further sample gone: its line says the rest when built)
    (trackOf (slot) == slotB ? status.textB : status.text) = text;
    (trackOf (slot) == slotB ? status.busyB : status.busyA) = busy;
    (trackOf (slot) == slotB ? status.problemB : status.problem).clear();  // (the next build says what is wrong then)
    status.busy = status.busyA || status.busyB;
}

void GssAudioProcessor::setBuilt (const juce::String& textA, const juce::String& textB, bool ready, const juce::String& problemA,
                                  const juce::String& problemB)
{
    const juce::ScopedLock lock (statusLock);
    status.text = textA;
    status.textB = textB;
    status.problem = problemA;
    status.problemB = problemB;
    status.busy = status.busyA = status.busyB = false;
    status.ready = ready;
    ++status.builds;
}

GssAudioProcessor::Status GssAudioProcessor::getStatus() const
{
    const juce::ScopedLock lock (statusLock);
    return status;
}

void GssAudioProcessor::setOverview (int slot, std::shared_ptr<const Overview> next)
{
    std::shared_ptr<const Overview> previous;  // freed outside the lock
    const juce::ScopedLock lock (overviewLock);
    auto& o = overview[static_cast<std::size_t> (std::clamp (slot, 0, numSlots - 1))];
    previous = std::move (o);
    o = std::move (next);
}

std::shared_ptr<const GssAudioProcessor::Overview> GssAudioProcessor::getOverview (int slot) const
{
    const juce::ScopedLock lock (overviewLock);
    return overview[static_cast<std::size_t> (std::clamp (slot, 0, numSlots - 1))];
}

void GssAudioProcessor::restoreSample (int slot, std::shared_ptr<const juce::MemoryBlock> flac, const juce::File& file, const juce::String& savedName,
                                       float scale, const juce::String& from)
{
    const auto s = static_cast<std::size_t> (std::clamp (slot, 0, numSlots - 1));
    if (flac != nullptr)
    {
        // The sample saved with it: unless it is the one already loaded.
        {
            const juce::ScopedLock lock (embedLock);
            const juce::ScopedLock requestHeld (requestLock);
            if (embedded[s].flac != nullptr && embedded[s].generation == request[s].generation && *embedded[s].flac == *flac)
                return;
        }
        const juce::String name = savedName.isNotEmpty() ? savedName : file.getFileName();
        setStatus (slot, "Loading " + name + " (" + from + ")...", true);
        newRequest (slot, Request { file, {}, nullptr, 0.0, name, 0, std::move (flac), scale });
        return;
    }
    {
        // The same sample, unchanged (or B none, as now): nothing to analyse again.
        const juce::ScopedLock lock (requestLock);
        const Request& r = request[s];
        if (r.generation > 0 && r.audio == nullptr && r.flac == nullptr && r.file == file
            && (file == juce::File() || file.getLastModificationTime() == r.modified))
            return;
        if (slot != slotA && file == juce::File() && ! r.hasSource())
            return;
    }
    if (file == juce::File())
        clearSample (slot);
    else
        loadSample (file, slot, false);  // (where the project put it)
}

void GssAudioProcessor::setDefaultAnalysisCacheFolderForTests (const juce::File& folder)
{
    cacheFolderForTests() = folder;
}

void GssAudioProcessor::setAnalysisCache (std::unique_ptr<AnalysisCache> cache)
{
    const juce::ScopedLock lock (cacheLock);
    analysisCache = std::move (cache);
}

void GssAudioProcessor::clearAnalysisCache()
{
    const juce::ScopedLock lock (cacheLock);
    if (analysisCache != nullptr)
        analysisCache->clear();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new GssAudioProcessor();
}
