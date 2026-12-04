#include "core/engine/TimeVoice.h"

#include "core/engine/GrainShape.h"
#include "core/engine/NoiseTune.h"
#include "core/engine/RealtimeWorkers.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

namespace gss
{

TimeVoice::~TimeVoice()
{
    settle();
}

void TimeVoice::settle() const noexcept
{
    if (pendingAhead.load (std::memory_order_acquire) <= 0)
        return;
    const auto began = std::chrono::steady_clock::now();
    while (pendingAhead.load (std::memory_order_acquire) > 0)
        if (helpers == nullptr || ! helpers->runOne (RealtimeWorkers::Priority::urgent))
            std::this_thread::yield();  // (a helper finishing a frame)
    const auto took = static_cast<std::int64_t> ((std::chrono::steady_clock::now() - began).count());
    waited = std::max (waited, took);
    waitedAll.fetch_add (took, std::memory_order_relaxed);
}

namespace
{
std::int64_t ticksNow() noexcept
{
    return static_cast<std::int64_t> (std::chrono::steady_clock::now().time_since_epoch().count());
}
}

void TimeVoice::prepare (const SlotAsset& a, int ringSamples, const TimeBandLayoutTable* layoutTable, bool classic, int randomSteps,
                         const PrismCopies& copies)
{
    settle();
    randomSteps = classic ? 0 : std::clamp (randomSteps, 0, 3);
    PrismCopies perLayerCopies {};
    if (! classic)
        for (std::size_t k = 0; k < perLayerCopies.size() && static_cast<int> (k) < a.numLayers; ++k)
            perLayerCopies[k] = static_cast<std::uint8_t> (std::min (static_cast<int> (copies[k]), particle::maxPrismVoices));
    const int prismVoices = particle::mostCopies (perLayerCopies);
    const std::size_t perLayer = static_cast<std::size_t> (2 * randomSteps + 1 + prismVoices);
    // Everything that can throw first, into locals: a failed prepare leaves the voice as it was.
    std::size_t maxBands = 1;
    if (layoutTable != nullptr)
        for (int i = 0; i < layoutTable->size(); ++i)
            maxBands = std::max (maxBands, layoutTable->at (i).bands.size());
    // Classic: the whole sample, one stream per band (each sized for one band).
    std::vector<LayerStream> prepared (classic ? maxBands : static_cast<std::size_t> (a.numLayers) * perLayer);
    for (std::size_t k = 0; k < prepared.size(); ++k)
    {
        const int layer = classic ? LayerStream::wholeLayer : static_cast<int> (k % static_cast<std::size_t> (a.numLayers));
        // (a copy its layer has no room for: left empty)
        if (! classic && static_cast<int> (k / static_cast<std::size_t> (a.numLayers)) - (2 * randomSteps + 1) >= perLayerCopies[static_cast<std::size_t> (std::min (layer, 15))])
            continue;
        if (layoutTable != nullptr)
            prepared[k].prepare (a, layer, ringSamples, *layoutTable, classic);
        else
            prepared[k].prepare (a, layer, ringSamples);
    }
    std::vector<int> frames (prepared.size(), 0), handStream (prepared.size(), 0), handCount (prepared.size(), 0), handWant (prepared.size(), 0);
    std::vector<std::int64_t> askedEnds (prepared.size(), GrainSource::unknown), askedMore (prepared.size(), 0), debts (prepared.size(), 0);
    std::vector<std::uint8_t> idleStreams (prepared.size(), 0);
    std::vector<GrainSource> grainSources (classic ? maxBands : prepared.size() * maxBands, GrainSource {});
    GrainEngine grains;
    grains.prepare (a.sampleRate, static_cast<int> (grainSources.size()));
    std::vector<float> comb (static_cast<std::size_t> (std::max (1, a.numBins)), 1.0f);
    noisetune::Comb teeth;
    teeth.prepare (a.numBins, static_cast<double> (a.sampleRate) / a.fftSize);
    asset = &a;
    layouts = layoutTable;
    classicMode = classic;
    preparedSteps = randomSteps;
    preparedPrism = prismVoices;
    preparedPerLayer = perLayerCopies;
    dormant = std::move (idleStreams);
    streams = std::move (prepared);
    firstFrames = std::move (frames);
    aheadStream = std::move (handStream);
    aheadCount = std::move (handCount);
    aheadWant = std::move (handWant);
    asked =std::move (askedEnds);
    askedAhead = std::move (askedMore);
    debt = std::move (debts);
    sources = std::move (grainSources);
    engine = std::move (grains);
    bandHz.assign (2 * maxBands, 0.0f);
    tuneMask = std::move (comb);
    tuneComb = std::move (teeth);
    start (GrainSettings {}, LayerStreamSettings {}, 1);
}

bool TimeVoice::bind (const SlotAsset& a) noexcept
{
    if (asset == nullptr || &a == asset)
        return asset != nullptr;
    if (! classicMode && a.numLayers * (2 * preparedSteps + 1 + preparedPrism) != static_cast<int> (streams.size()))
        return false;  // (another layer count: another prepare)
    settle();
    const SlotAsset* was = asset;
    const auto layers = static_cast<std::size_t> (std::max (1, a.numLayers));
    for (std::size_t k = 0; k < streams.size(); ++k)
        if (! streams[k].empty() && ! (k >= layers && ! classicMode ? streams[k].bindLike (streams[k % layers]) : streams[k].bind (a)))
        {
            for (std::size_t j = 0; j < k; ++j)
                if (! streams[j].empty())
                    streams[j].bind (*was);  // (back as it was)
            return false;
        }
    asset = &a;
    return true;
}

void TimeVoice::start (const GrainSettings& grains, const LayerStreamSettings& stream, std::uint64_t seed,
                       const GrainProgram* programs, const BandCurves* curves, int randomSteps, const NoteParticles* particles) noexcept
{
    settle();
    plannedPiece = 0;
    firstPiece = true;
    // (a note's start owes nothing: its frames are filled before it sounds; the fill notes what
    // it covered, noteFill)
    std::fill (asked.begin(), asked.end(), GrainSource::unknown);
    std::fill (debt.begin(), debt.end(), std::int64_t { 0 });
    snapMoved = chordMoved = chordRound = false;
    streamSettings = stream;
    steps = std::clamp (randomSteps, 0, preparedSteps);
    randomVariants = 2 * steps + 1;
    // (stage 5d) each layer's particle stage; the copies this note uses (as many as its widest chord)
    noteSeed = particles != nullptr ? particles->seed : seed;
    noteElapsed = particles != nullptr && std::isfinite (particles->elapsedSec) ? std::max (0.0, particles->elapsedSec) : 0.0;
    prism = 0;
    for (std::size_t k = 0; k < particleOf.size(); ++k)
    {
        const int from = classicMode ? 0 : static_cast<int> (k);
        particleOf[k] = particles != nullptr && particles->layers != nullptr && from < particles->count ? particles->layers[from].used() : LayerParticle {};
        if (! classicMode && static_cast<int> (k) < asset->numLayers)
            prism = std::max (prism, particle::prismVoices (particleOf[k].prism));
    }
    prism = std::min (prism, preparedPrism);
    variants = randomVariants + prism;
    programsGiven = programs != nullptr;
    if (programsGiven)
        std::copy_n (programs, std::min<std::size_t> (programsNow.size(), static_cast<std::size_t> (std::max (0, asset->numLayers))), programsNow.begin());
    curvesNow = curves;
    placesNow.fill (GrainPlace {});
    const TimeBandLayout* wanted = layouts != nullptr ? &layouts->forShape (grains.shape) : nullptr;
    bandLayout = wanted != nullptr && wanted->bands.size() > 1 ? wanted : nullptr;
    startStreams (grains, seed, programs, curves);
    for (int k = 0; k < active; ++k)
        if (! idle (k) && streams[static_cast<std::size_t> (k)].layout() != bandLayout)  // (idle: never started, no layout)
        {
            // A layout the rings cannot hold (a table other than the one prepared with): the
            // full band for every layer.
            bandLayout = nullptr;
            startStreams (grains, seed, programs, curves);
            break;
        }
    applyTune();
}

void TimeVoice::applyTune() noexcept
{
    const bool fits = asset != nullptr && tuneComb.size() == asset->numBins && tuneMask.size() >= static_cast<std::size_t> (asset->numBins);
    bool on = false;
    if (fits && streamSettings.noiseTune > 0.0f && streamSettings.tunePcs != 0)
    {
        tuneComb.setNotes (streamSettings.tunePcs);  // (the same notes: nothing to work out)
        on = tuneComb.blend (tuneMask.data(), streamSettings.noiseTune);
    }
    for (LayerStream& s : streams)
        s.setTuneMask (on ? tuneMask.data() : nullptr);
}

void TimeVoice::setNoiseTune (float strength, std::uint16_t pcs) noexcept
{
    settle();
    strength = std::isfinite (strength) ? std::clamp (strength, 0.0f, 1.0f) : 0.0f;
    pcs = static_cast<std::uint16_t> (pcs & 0x0fffu);
    if (strength == streamSettings.noiseTune && pcs == streamSettings.tunePcs)
        return;
    const bool was = streamSettings.noiseTune > 0.0f && streamSettings.tunePcs != 0;
    const bool otherNotes = pcs != streamSettings.tunePcs;
    streamSettings.noiseTune = strength;
    streamSettings.tunePcs = pcs;
    applyTune();
    // (the frames rendered already: renderSnapAgain; other notes at once, as a new chord; another
    // strength as a new snap strength, which does not start a round over while it moves)
    if (was || (strength > 0.0f && pcs != 0))
    {
        snapMoved = true;
        chordMoved = chordMoved || otherNotes;
    }
}

GrainProgram TimeVoice::streamProgram (int stream, const GrainProgram* programs, const BandCurves* curves) const noexcept
{
    if (classicMode)
        return bandProgram (stream, curves);
    const int layers = asset->numLayers;
    GrainProgram p = programs != nullptr ? programs[stream % layers] : GrainProgram {};
    const int copy = copyOf (stream);
    if (copy < 0)
    {
        if (randomVariants > 1)
            p.keep *= 1.0f / static_cast<float> (randomVariants);  // each grain from one of the steps' streams
    }
    else
        p.keep = idle (stream) ? 0.0f : p.keep * particle::prismKeep (particleOf[static_cast<std::size_t> (stream % layers)]);
    // (stage 5d) the layer and its copies together as loud as the layer alone
    if (prism > 0)
    {
        const LayerParticle& q = particleOf[static_cast<std::size_t> (stream % layers)];
        const int copies = std::min ({ prism, particle::prismVoices (q.prism), static_cast<int> (preparedPerLayer[static_cast<std::size_t> (std::min (stream % layers, 15))]) });
        if (copies > 0)
            p.gain *= 1.0f / std::sqrt (1.0f + static_cast<float> (copies) * particle::prismKeep (q));
    }
    return p;
}

int TimeVoice::copyOf (int stream) const noexcept
{
    if (classicMode || prism <= 0)
        return -1;
    const int v = stream / std::max (1, asset->numLayers);
    return v >= randomVariants ? v - randomVariants : -1;
}

float TimeVoice::placeAlong (int stream, int b) const noexcept
{
    // (its band's middle, as the spectral motion's; the full band: none, -1)
    const int band = classicMode ? stream : b;
    if (bandLayout == nullptr || band < 0 || band >= static_cast<int> (bandLayout->bands.size()) || ! (classicMode || perStream > 1))
        return -1.0f;
    const double binHz = static_cast<double> (asset->sampleRate) / asset->fftSize;
    const TimeBand& tb = bandLayout->bands[static_cast<std::size_t> (band)];
    return particle::bandPlace (std::sqrt (std::max (1.0, tb.lo * binHz) * std::max (1.0, tb.hi * binHz)));
}

void TimeVoice::setLags() noexcept
{
    // Each source late by its band's dispersion (needs bands), a copy by 10 ms more each.
    for (int k = 0; k < active; ++k)
    {
        if (idle (k))
            continue;
        const int layer = layerOf (k), copy = copyOf (k);
        const LayerParticle& q = particleOf[static_cast<std::size_t> (std::clamp (layer, 0, 15))];
        const double copyLag = copy >= 0 ? particle::prismLagSec * (copy + 1) : 0.0;
        if (! q.disperses() && copyLag == 0.0)
            continue;
        for (int b = 0; b < perStream; ++b)
        {
            const float along = placeAlong (k, b);
            const double lag = (along >= 0.0f ? particle::disperseLag (q, along, noteSeed, layer) : 0.0) + copyLag;
            if (lag > 0.0)
                engine.setLag (k * perStream + b, lag, std::max (0.0, lag - noteElapsed));  // (a restart's: in already, as far as the note has gone)
        }
    }
}

double TimeVoice::earliestRead (int layer) const noexcept
{
    double e = engine.earliestSourceSecond (layer * perStream);
    for (int b = 1; b < perStream; ++b)
        e = std::min (e, engine.earliestSourceSecond (layer * perStream + b));
    return e;
}

double TimeVoice::latestRead (int layer, double aheadSeconds) const noexcept
{
    double l = engine.latestSourceSecond (layer * perStream, aheadSeconds);
    for (int b = 1; b < perStream; ++b)
        l = std::max (l, engine.latestSourceSecond (layer * perStream + b, aheadSeconds));
    return l;
}

int TimeVoice::displayBands (float* x, double* at, double* spray, int max) const noexcept
{
    if (! classicMode || active <= 0 || max <= 0)
        return 0;
    const int n = std::min (active, max);
    for (int i = 0; i < n; ++i)
    {
        const int q = n == active ? i : static_cast<int> (static_cast<long long> (i) * (active - 1) / std::max (1, n - 1));
        x[i] = bandLayout != nullptr && q < static_cast<int> (bandLayout->bands.size()) ? bandLayout->bands[static_cast<std::size_t> (q)].curveX
                                                                                       : fullBandX;
        at[i] = engine.playheadNow (q);
        spray[i] = engine.sprayOf (q);
    }
    return n;
}

GrainProgram TimeVoice::bandProgram (int band, const BandCurves* curves) const noexcept
{
    if (curves == nullptr)
        return {};
    const float x = bandLayout != nullptr ? bandLayout->bands[static_cast<std::size_t> (band)].curveX : fullBandX;
    return curves->at (x);
}

void TimeVoice::startStreams (const GrainSettings& grains, std::uint64_t seed, const GrainProgram* programs, const BandCurves* curves) noexcept
{
    bands = bandLayout != nullptr ? static_cast<int> (bandLayout->bands.size()) : 1;
    perStream = classicMode ? 1 : bands;
    active = classicMode ? std::min (bands, static_cast<int> (streams.size()))
                         : std::min (asset->numLayers * variants, static_cast<int> (streams.size()));
    // (stage 5d) the copies a layer's chord lacks: idle
    for (std::size_t k = 0; k < dormant.size(); ++k)
    {
        const int copy = static_cast<int> (k) < active ? copyOf (static_cast<int> (k)) : -1;
        const auto layer = static_cast<std::size_t> (std::clamp (layerOf (static_cast<int> (k)), 0, 15));
        dormant[k] = copy >= 0 && (copy >= particle::prismVoices (particleOf[layer].prism) || copy >= preparedPerLayer[layer] || streams[k].empty()) ? 1 : 0;
    }
    coarsest = 1;
    if (bandLayout != nullptr)
        for (const TimeBand& band : bandLayout->bands)
            coarsest = std::max (coarsest, asset->fftSize / band.fftSize);
    const int layers = active;
    engine.start (grains, seed, layers * perStream);
    if (particleSink != nullptr && bandLayout != nullptr && bandHz.size() >= 2 * bandLayout->bands.size())
    {
        for (std::size_t b = 0; b < bandLayout->bands.size(); ++b)
        {
            const TimeBand& band = bandLayout->bands[b];
            const double binHz = static_cast<double> (asset->sampleRate) / asset->fftSize;  // (its bins are the stream's)
            bandHz[2 * b] = static_cast<float> (band.lo * binHz);
            bandHz[2 * b + 1] = static_cast<float> (band.hi * binHz);
        }
        // (Classic: source b is band b of the whole sample, no layer of its own.)
        engine.setParticleSink (particleSink, Particle::Kind::grain, bands, bandHz.data(), classicMode ? -1 : -2, particleSlot,
                                classicMode ? 0 : asset->numLayers);
    }
    else
        engine.setParticleSink (particleSink, Particle::Kind::grain, bands, nullptr, classicMode ? -1 : -2, particleSlot, classicMode ? 0 : asset->numLayers);
    for (int k = 0; k < layers; ++k)
        for (int b = 0; b < perStream; ++b)
            engine.setProgram (k * perStream + b, streamProgram (k, programs, curves));
    setLags();  // (before the windows are worked out: a late source reads earlier)
    fitSprays();
    for (int k = 0; k < layers; ++k)
    {
        if (idle (k))
        {
            firstFrames[static_cast<std::size_t> (k)] = 0;
            continue;
        }
        startAtNeeded (k);
    }
}

LayerStreamSettings TimeVoice::ownSettings (int k) const noexcept
{
    LayerStreamSettings own = streamSettings;
    const int copy = copyOf (k);
    if (copy >= 0)
    {
        // (stage 5d) a prism copy: the pitched share alone, moved by its chord's steps (the
        // chord input's: by semitones)
        const LayerParticle& q = particleOf[static_cast<std::size_t> (layerOf (k))];
        if (q.prism == PrismChord::chord)
            own.semitones += static_cast<float> (q.chordSemis[static_cast<std::size_t> (std::clamp (copy, 0, 2))]);
        else
            own.steps += particle::prismSteps (q.prism, copy);
        own.withStatic = false;
    }
    else if (! classicMode && randomVariants > 1)
        own.steps += k / asset->numLayers - steps;  // its random steps (the layers' streams for each in turn)
    return own;
}

void TimeVoice::startAtNeeded (int k) noexcept
{
    firstFrames[static_cast<std::size_t> (k)] = neededFirstFrame (k);
    streams[static_cast<std::size_t> (k)].start (ownSettings (k), firstFrames[static_cast<std::size_t> (k)], bandLayout,
                                                 classicMode && bandLayout != nullptr ? k : -1);
}

void TimeVoice::fitSprays() noexcept
{
    // A layer whose window is wider than the rings gets a narrower spray (each second of
    // spray widens its window by 2 x spray x its spray scale); the other layers keep theirs.
    narrowed = false;
    fits = true;
    const int layers = active;
    const auto capacity = static_cast<double> (streams.empty() ? 0 : streams.front().ringLength());
    for (int k = 0; k < layers && fitSpray; ++k)
    {
        if (idle (k))
            continue;
        const double excess = neededSpan (k) - capacity;
        if (excess <= 0.0)
            continue;
        GrainProgram p = engine.program (k * perStream);
        const double perScale = 2.0 * engine.spray() * asset->sampleRate;
        const double scale = perScale > 0.0 ? std::max (0.0, p.sprayScale - excess / perScale) : 0.0;
        if (scale < p.sprayScale)
        {
            p.sprayScale = scale;
            for (int b = 0; b < perStream; ++b)
                engine.setProgram (k * perStream + b, p);
            narrowed = true;
        }
        fits = fits && neededSpan (k) <= capacity;
    }
    refreshJumpRooms();
}

void TimeVoice::refreshJumpRooms() noexcept
{
    // A jumped grain reads back no further than the rings keep beyond what the grains need (two
    // hops spare, nine tenths of it): from the settings, never the rings' timing. Layers whose
    // window does not fit (idle ones) keep none.
    if (! jumpOn || streams.empty() || asset == nullptr)
        return;
    const auto capacity = static_cast<double> (streams.front().ringLength());
    for (int k = 0; k < active; ++k)
    {
        const double room = idle (k) ? 0.0 : 0.9 * std::max (0.0, capacity - neededSpan (k) - 2.0 * asset->hop) / asset->sampleRate;
        for (int b = 0; b < perStream; ++b)
            engine.setJumpRoom (k * perStream + b, room);
    }
}

void TimeVoice::setLive (const GrainSettings& grains, const GrainProgram* programs, float snapStrength, const BandCurves* curves) noexcept
{
    settle();
    programsGiven = programs != nullptr;
    if (programsGiven && asset != nullptr)
        std::copy_n (programs, std::min<std::size_t> (programsNow.size(), static_cast<std::size_t> (std::max (0, asset->numLayers))), programsNow.begin());
    curvesNow = curves;
    engine.setLive (grains);
    engine.setSpeedKeepingPlace (grains.speed);
    for (int k = 0; k < active; ++k)
        for (int b = 0; b < perStream; ++b)
            engine.setProgramKeepingPlace (k * perStream + b, streamProgram (k, programs, curves));
    fitSprays();
    snapStrength = std::isfinite (snapStrength) ? std::clamp (snapStrength, 0.0f, 1.0f) : streamSettings.snapStrength;
    if (snapStrength != streamSettings.snapStrength)
    {
        streamSettings.snapStrength = snapStrength;
        for (LayerStream& s : streams)
            s.setSnapStrength (snapStrength);
        snapMoved = true;  // (the frames rendered already: renderSnapAgain, at the next render())
    }
}

void TimeVoice::setPlaces (const GrainPlace* places, int count) noexcept
{
    settle();
    const double before = engine.longestDelaySeconds();
    for (std::size_t k = 0; k < placesNow.size(); ++k)
        placesNow[k] = places != nullptr && static_cast<int> (k) < count ? places[k] : GrainPlace {};
    for (int k = 0; k < active; ++k)
    {
        const int layer = classicMode ? 0 : k % asset->numLayers;
        GrainPlace place = places != nullptr && layer < count ? places[layer] : GrainPlace {};
        if (const int copy = copyOf (k); copy >= 0)
            place = particle::prismPlace (place.clean(), particleOf[static_cast<std::size_t> (layer)], copy);  // (stage 5d: its copy's cloud)
        for (int b = 0; b < perStream; ++b)
            engine.setPlace (k * perStream + b, place, true);
    }
    engine.setPlace (-1, {});  // (the longest lateness, once)
    // Late grains read their source that much longer: their window may no longer fit the rings.
    if (engine.longestDelaySeconds() != before)
        fitSprays();
}

void TimeVoice::setMotions (const GrainMotion* motions, int count) noexcept
{
    settle();
    const int layers = std::max (1, asset->numLayers);
    const double binHz = static_cast<double> (asset->sampleRate) / asset->fftSize;
    for (int k = 0; k < active; ++k)
    {
        const int layer = classicMode ? 0 : k % layers;
        const GrainMotion motion = motions != nullptr && layer < count ? motions[layer] : GrainMotion {};
        for (int b = 0; b < perStream; ++b)
        {
            float place = classicMode ? 0.5f : (layers > 1 ? static_cast<float> (layer) / static_cast<float> (layers - 1) : 0.5f);
            const int band = classicMode ? k : b;
            if (bandLayout != nullptr && band < static_cast<int> (bandLayout->bands.size()) && (classicMode || perStream > 1))
            {
                const TimeBand& tb = bandLayout->bands[static_cast<std::size_t> (band)];
                const double hz = std::sqrt (std::max (1.0, tb.lo * binHz) * std::max (1.0, tb.hi * binHz));
                place = placement::spectralPlace (hz, asset->spectrumLowHz, asset->spectrumHighHz);  // (2026-11-25: its own range)
            }
            engine.setMotion (k * perStream + b, motion, place);
        }
    }
    // (stage 5d) Doppler grains read up to the room's delay either way of their course: at a note's
    // start (nothing rendered yet) its streams start that much earlier; later their sprays are fitted.
    bool doppler = false;
    for (int k = 0; k < active && ! doppler; ++k)
        doppler = engine.motionOf (k * perStream).doppler;
    if (! doppler)
        return;
    fitSprays();
    if (engine.outputPosition() == 0)
        for (int k = 0; k < active; ++k)
            if (! idle (k) && streams[static_cast<std::size_t> (k)].nextFrame() == firstFrames[static_cast<std::size_t> (k)]
                && streams[static_cast<std::size_t> (k)].framesAgain() == 0 && neededFirstFrame (k) < firstFrames[static_cast<std::size_t> (k)])
                startAtNeeded (k);
}

void TimeVoice::setGlitches (const GrainGlitch* glitches, int count) noexcept
{
    settle();
    const int layers = std::max (1, asset->numLayers);
    const auto reaches = [] (const GrainGlitch& g) { return g.ratchet > 0.0f || g.zip > 0.0f; };
    bool before = false, after = false;
    jumpOn = false;
    for (int k = 0; k < active; ++k)
    {
        const int layer = classicMode ? 0 : k % layers;
        const GrainGlitch glitch = glitches != nullptr && layer < count ? glitches[layer].used() : GrainGlitch {};
        before = before || reaches (engine.glitchOf (k * perStream));
        after = after || reaches (glitch);
        for (int b = 0; b < perStream; ++b)
            engine.setGlitch (k * perStream + b, glitch);
        jumpOn = jumpOn || glitch.jump > 0.0f;
    }
    refreshJumpRooms();
    if (! before && ! after)
        return;
    fitSprays();
    if (after && engine.outputPosition() == 0)  // (a note's start: nothing rendered yet)
        for (int k = 0; k < active; ++k)
            if (! idle (k) && streams[static_cast<std::size_t> (k)].nextFrame() == firstFrames[static_cast<std::size_t> (k)]
                && streams[static_cast<std::size_t> (k)].framesAgain() == 0 && neededFirstFrame (k) < firstFrames[static_cast<std::size_t> (k)])
                startAtNeeded (k);
}

void TimeVoice::setBalance (float pitchedGain, float staticGain) noexcept
{
    settle();
    streamSettings.pitchedGain = std::isfinite (pitchedGain) ? std::clamp (pitchedGain, 0.0f, 4.0f) : 1.0f;
    streamSettings.staticGain = std::isfinite (staticGain) ? std::clamp (staticGain, 0.0f, 4.0f) : 1.0f;
    for (LayerStream& s : streams)
        s.setBalance (streamSettings.pitchedGain, streamSettings.staticGain);
}

void TimeVoice::setMaterials (const LayerMaterial* materials, int count) noexcept
{
    settle();
    const int layers = std::max (1, asset != nullptr ? asset->numLayers : 1);
    for (int k = 0; k < active && k < static_cast<int> (streams.size()); ++k)
    {
        const int layer = classicMode ? 0 : k % layers;  // (a layer's random steps: its streams after the layers')
        streams[static_cast<std::size_t> (k)].setMaterial (materials != nullptr && layer < count ? materials[layer] : LayerMaterial {});
    }
}

void TimeVoice::setParticles (const LayerParticle* particles, int count) noexcept
{
    settle();
    if (asset == nullptr)
        return;
    bool changed = false;
    for (std::size_t k = 0; k < particleOf.size(); ++k)
    {
        const int from = classicMode ? 0 : static_cast<int> (k);
        const LayerParticle next = particles != nullptr && from < count ? particles[from].used() : LayerParticle {};
        LayerParticle& q = particleOf[k];
        // (the chords and the dispersion are the note's: only how wide and how dense)
        if (next.prism == q.prism && (next.prismWidth != q.prismWidth || next.prismAmount != q.prismAmount))
        {
            q.prismWidth = next.prismWidth;
            q.prismAmount = next.prismAmount;
            changed = true;
        }
    }
    if (! changed || prism <= 0)
        return;
    for (int k = 0; k < active; ++k)
        for (int b = 0; b < perStream; ++b)
            engine.setProgramKeepingPlace (k * perStream + b, streamProgram (k, programsGiven ? programsNow.data() : nullptr, curvesNow));
    const auto places = placesNow;
    setPlaces (places.data(), static_cast<int> (places.size()));
}

void TimeVoice::setChordMap (std::uint16_t pcs) noexcept
{
    settle();
    pcs = static_cast<std::uint16_t> (pcs & 0x0fffu);
    if (pcs == streamSettings.chordPcs)
        return;
    streamSettings.chordPcs = pcs;
    for (LayerStream& s : streams)
        s.setChordMap (pcs);
    if (streamSettings.snapStrength > 0.0f)
        snapMoved = chordMoved = true;  // (the frames rendered already: renderSnapAgain, at the next render(), every stream; at snap 0 nothing moves)
}

void TimeVoice::setBend (int extraSteps, float semitones) noexcept
{
    settle();
    for (LayerStream& s : streams)
        s.setBend (extraSteps, semitones);
}

void TimeVoice::setNoiseMove (float ratio, float snap) noexcept
{
    settle();
    streamSettings.noiseRatio = ratio;
    streamSettings.noiseSnap = snap;
    for (LayerStream& s : streams)
        s.setNoiseMove (ratio, snap);
}

double TimeVoice::neededSpan (int layer) const noexcept
{
    // From the earliest read to the latest the first piece needs, plus the stream's lead over
    // them (a frame of rounding up, a frame ahead), the guard grains keep from the ring's oldest
    // sample, rounding.
    const int source = layer * perStream;
    const double sr = asset->sampleRate;
    const double reads = (latestRead (layer, maxPiece / sr) - earliestRead (layer)) * sr;
    const double speed = std::abs (engine.sourceSpeed (source));
    return reads + 2.0 * asset->hop + guardFrames * asset->hop
         + speed * ((engine.longestLifeSeconds (source) + engine.longestDelaySeconds()) * sr + maxPiece) + 4.0 * coarsest + 4.0;
}

int TimeVoice::ringSamplesFor (int sampleRate, int fftSize, int hop, double maxSpraySec) noexcept
{
    // The widest default window: grain shape 0.6 (the longest grains the time engine plays),
    // length x1 with its jitter, speed 1, pre-roll.
    float durationMs, semitones;
    shapeDims (0.6f, durationMs, semitones);
    const GrainSettings defaults;
    const double longest = durationMs / 1000.0 * (1.0 + defaults.lengthJitter) * sampleRate;
    const double span = 2.0 * maxSpraySec * sampleRate + 3.0 * longest + maxPiece + 2.0 * hop + guardFrames * hop + maxPiece
                      + 4.0 * (fftSize / 32) + 4.0 + placement::maxDelaySec * sampleRate  // (placed grains, heard late)
                      + (particle::maxDisperseSec + particle::maxPrismVoices * particle::prismLagSec + 2.0 * placement::maxDelaySec) * sampleRate;  // (stage 5d: late sources, Doppler)
    int ring = 1;
    while (ring < span)
        ring *= 2;
    return ring;
}

std::size_t TimeVoice::bytes() const noexcept
{
    settle();
    std::size_t total = sources.size() * sizeof (GrainSource) + firstFrames.size() * sizeof (int);
    for (const LayerStream& s : streams)
        total += s.bytes();
    return total;  // plus the grain engine's pool (see GrainEngine)
}

int TimeVoice::neededFirstFrame (int layer) const noexcept
{
    // Grains keep above validFrom + 1 ring sample (GrainEngine spawn; the guard only counts
    // once the ring is full, which a ring large enough for the window never is at the start):
    // in source samples one band sample at the coarsest decimation, one more for rounding. The
    // stream's valid range starts at (first - 1) x hop + n / 2.
    const double sr = asset->sampleRate;
    const double margin = coarsest + 1.0;
    const double earliest = earliestRead (layer) * sr - margin - asset->fftSize / 2;
    return static_cast<int> (std::floor (earliest / asset->hop)) + 1;
}

std::int64_t TimeVoice::neededEnd (int layer, int aheadSamples) const noexcept
{
    // Grains end 3 ring samples before readyEnd (interpolation taps): in source samples three
    // band samples at the coarsest decimation; one more for rounding.
    const double latest = latestRead (layer, aheadSamples / static_cast<double> (asset->sampleRate)) * asset->sampleRate;
    return static_cast<std::int64_t> (std::ceil (latest)) + 3 * coarsest + 1;
}

int TimeVoice::framesShort (int layer, int blockSamples, std::int64_t heldBack) const noexcept
{
    if (idle (layer))
        return 0;
    // readyEnd = frame x hop - n / 2 must reach the target: frame = ceil (target / hop).
    // (A stream rendering again goes back to where it was at least, also where that is further
    // than its grains read now: a playhead that moved and stopped, a range made narrower. Its
    // round ends there, and the frames to it are among those it owes.)
    const std::int64_t hop = asset->hop;
    const LayerStream& stream = streams[static_cast<std::size_t> (layer)];
    std::int64_t reach = neededEnd (layer, blockSamples) + asset->fftSize / 2;
    if (stream.framesAgain() > 0)
        reach = std::max (reach, static_cast<std::int64_t> (stream.headFrame()) * hop);
    const std::int64_t target = reach - heldBack;
    const std::int64_t frame = target >= 0 ? (target + hop - 1) / hop : -((-target) / hop);
    return static_cast<int> (std::max<std::int64_t> (0, frame - streams[static_cast<std::size_t> (layer)].nextFrame()));
}

int TimeVoice::framesToFill (int layer, int blockSamples) const noexcept
{
    settle();
    return framesShort (layer, blockSamples, 0);
}

int TimeVoice::framesDue (int layer, int blockSamples) const noexcept
{
    const auto k = static_cast<std::size_t> (layer);
    return framesShort (layer, blockSamples, k < debt.size() ? debt[k] : 0);
}

void TimeVoice::noteJumps (int piece) noexcept
{
    const auto n = static_cast<std::size_t> (active);
    if (asset == nullptr || debt.size() < n)
        return;  // (not prepared)
    const std::int64_t hop = asset->hop;
    for (int k = 0; k < active; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        if (idle (k) || asked[i] == GrainSource::unknown)
            continue;
        // Nothing set since the last render(): the same to the sample (the engine has not moved).
        if (neededEnd (k, 0) == asked[i])
            continue;
        // What this piece needs against what it would have needed: the jump is owed.
        const std::int64_t needs = neededEnd (k, piece);
        const std::int64_t was = asked[i] + askedAhead[i] * piece / maxPiece;
        // (A stream rendering again: a range that shrank takes nothing off. The frames back to
        // where it was stay owed, framesShort, and would all come due at once.)
        const std::int64_t jump = streams[i].framesAgain() > 0 ? std::max<std::int64_t> (0, needs - was) : needs - was;
        debt[i] = std::max<std::int64_t> (0, debt[i] + jump);
        if (debt[i] <= 0)
            continue;
        // Never held further back than is really missing (a range that shrank and grew again, a
        // stream that ran ahead). Missing: short of what renderAhead keeps it at, a frame ahead
        // when it moves (wantAhead), not only of what this piece's grains read. A stream that
        // had run ahead and lost it (the range down for a while, then up) has all its grains
        // read, but is no longer ahead, and neither are the others: left owing nothing, they
        // would all come due in the same piece a little later. Whole frames only come off:
        // each stream keeps its place within a frame, for the same reason.
        const double speed = engine.sourceSpeed (k * perStream);
        const int lead = speed > 0.0 ? static_cast<int> (std::min (4.0 * asset->hop, asset->hop / speed)) : 0;
        // (rendering again: short of where it was, too; framesShort)
        std::int64_t reach = (lead > 0 ? neededEnd (k, piece + lead) : needs) + asset->fftSize / 2;
        if (streams[i].framesAgain() > 0)
            reach = std::max (reach, static_cast<std::int64_t> (streams[i].headFrame()) * hop);
        const std::int64_t missing = reach - static_cast<std::int64_t> (streams[i].nextFrame()) * hop;
        if (missing <= 0)
            debt[i] = 0;
        else if (debt[i] - missing >= hop)
            debt[i] = missing + (debt[i] - missing) % hop;
    }
}

int TimeVoice::catchUpFrames (int piece) const noexcept
{
    const auto n = static_cast<std::size_t> (active);
    if (debt.size() < n)
        return 0;
    int owing = 0, again = 0;
    for (std::size_t i = 0; i < n; ++i)
        if (debt[i] > 0)
            ++(streams[i].framesAgain() > 0 ? again : owing);
    // As many frames a piece as the streams that owe would need playing at catchUpRate (those
    // rendering again for a new snap strength: at snapAgainRate).
    // (a chord's round faster only where the helpers take the frames: with none they are rendered
    // on the audio thread, and 8 x every stream copy in one block would be too much there)
    const bool helped = aheadOnHelpers && helpers != nullptr && helpers->numThreads() > 0;
    const double rate = catchUpRate * owing + (chordRound && helped ? chordAgainRate : snapAgainRate) * again;
    return owing + again > 0 ? std::max (1, static_cast<int> (std::ceil (rate * piece / static_cast<double> (asset->hop)))) : 0;
}

void TimeVoice::renderSnapAgain() noexcept
{
    const auto n = static_cast<std::size_t> (active);
    if (! snapMoved || asset == nullptr || debt.size() < n)
        return;
    if (! snapAgain)  // (tests: as it was)
    {
        snapMoved = chordMoved = false;
        return;
    }
    // The frames of the change before first: then from the earliest read again, with the
    // strength as it is by then (they have been rendering with each new one meanwhile). A new
    // chord (2026-11-25) does not wait: a round in progress starts over from the earliest read.
    const bool chord = chordMoved;
    if (! chord)
        for (int k = 0; k < active; ++k)
            if (! idle (k) && streams[static_cast<std::size_t> (k)].framesAgain() > 0)
                return;
    snapMoved = chordMoved = false;
    chordRound = chord;
    const double sr = asset->sampleRate;
    for (int k = 0; k < active; ++k)
    {
        if (idle (k))
            continue;
        // Where the grains would be long in reading their way to the frames rendered next (what
        // they read now, at the playhead's speed); and where it costs no grain anything: while
        // the stream renders again (what they read, at snapAgainRate) the playhead moves on by
        // no more than the frame the stream is kept ahead by.
        const double speed = std::abs (engine.sourceSpeed (k * perStream));
        const double reads = static_cast<double> (neededEnd (k, 0)) - earliestRead (k) * sr;
        const bool late = speed * snapAgainAfter * sr < reads;
        const bool noneHeld = speed * reads <= snapAgainRate * asset->hop;
        if (! chord && ! late && ! noneHeld)
            continue;  // (a new chord: every stream, whatever the playhead's speed; heard on the beat)
        const auto i = static_cast<std::size_t> (k);
        const std::int64_t before = streams[i].framesAgain();  // (a round started over: its frames still owed are among the new ones)
        const int frames = streams[i].renderAgainFrom (neededFirstFrame (k));
        if (frames > 0)
            debt[i] = std::max<std::int64_t> (0, debt[i] - before * asset->hop) + static_cast<std::int64_t> (frames) * asset->hop;  // (owed: a few a piece, payDebts)
        work.againFrames += frames;
    }
}

void TimeVoice::payDebts (int piece) noexcept
{
    const int frames = catchUpFrames (piece);
    if (frames == 0)
        return;
    // A frame's worth at a time to the stream that owes most (the first of equals).
    const auto n = static_cast<std::size_t> (active);
    const std::int64_t hop = asset->hop;
    for (int f = 0; f < frames; ++f)
    {
        std::size_t best = n;
        std::int64_t most = 0;
        for (std::size_t i = 0; i < n; ++i)
            if (debt[i] > most)
            {
                most = debt[i];
                best = i;
            }
        if (best == n)
            break;
        debt[best] = std::max<std::int64_t> (0, most - hop);
    }
}

void TimeVoice::noteAsked() noexcept
{
    const auto n = static_cast<std::size_t> (active);
    if (asked.size() < n)
        return;
    for (int k = 0; k < active; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        if (idle (k))
        {
            asked[i] = GrainSource::unknown;
            continue;
        }
        asked[i] = neededEnd (k, 0);
        askedAhead[i] = neededEnd (k, maxPiece) - asked[i];
    }
}

void TimeVoice::noteFill (int layer) noexcept
{
    // The stream's own two numbers (a helper may fill each stream: no other touches them, and
    // render() reads them only once the fills are done).
    const auto i = static_cast<std::size_t> (layer);
    if (i >= asked.size() || i >= askedAhead.size() || asked[i] != GrainSource::unknown || idle (layer))
        return;
    asked[i] = neededEnd (layer, 0);
    askedAhead[i] = neededEnd (layer, maxPiece) - asked[i];
}

void TimeVoice::fill (int layer, int blockSamples) noexcept
{
    settle();
    noteFill (layer);
    LayerStream& s = streams[static_cast<std::size_t> (layer)];
    for (int i = framesToFill (layer, blockSamples); i > 0; --i)
        s.renderFrame();
}

void TimeVoice::fillNeeded (int layer, int piece) noexcept
{
    const int frames = framesDue (layer, piece);  // (render() has settled)
    if (frames <= 0)
        return;
    const std::int64_t began = ticksNow();
    LayerStream& s = streams[static_cast<std::size_t> (layer)];
    for (int i = frames; i > 0; --i)
        s.renderFrame();
    work.fillFrames += frames;
    work.fillTicks += ticksNow() - began;
}

int TimeVoice::fillSome (int layer, int blockSamples, int maxFrames) noexcept
{
    settle();
    noteFill (layer);
    LayerStream& s = streams[static_cast<std::size_t> (layer)];
    int left = framesToFill (layer, blockSamples);
    for (; left > 0 && maxFrames > 0; --left, --maxFrames)
        s.renderFrame();
    return left;
}

bool TimeVoice::startFrom (int layer, const StartWindow& window, const StartWindow* staticPart) noexcept
{
    settle();
    if (layer < 0 || layer >= active || variants > 1)
        return false;
    const float strength = std::isfinite (streamSettings.snapStrength) ? std::clamp (streamSettings.snapStrength, 0.0f, 1.0f) : 0.0f;
    const StartWindow* addStatic = streamSettings.withStatic ? staticPart : nullptr;
    // The window must start no later than this note needs and reach at least its first frame
    // (a window far behind the note would leave more to render than a fresh start).
    const int first = firstFrames[static_cast<std::size_t> (layer)];
    if (classicMode || window.layout != bandLayout || window.settings.steps != streamSettings.steps || window.settings.snapStrength != strength
        || window.settings.chordPcs != streamSettings.chordPcs || window.settings.semitones != streamSettings.semitones  // (2026-11-25)
        || (streamSettings.noiseTune > 0.0f && streamSettings.tunePcs != 0)  // (2026-11-26: the cached unpitched share is not tuned)
        || window.settings.withStatic || ! window.settings.withPitched || ! streamSettings.withPitched
        || (streamSettings.withStatic && staticPart == nullptr) || window.firstFrame > first || window.frame < first)
        return false;
    LayerStream& s = streams[static_cast<std::size_t> (layer)];
    // Must still hold what this note reads from: a window rendered so far ahead that its ring
    // has moved past the start is no use.
    const std::int64_t neededFrom = static_cast<std::int64_t> (firstFrames[static_cast<std::size_t> (layer)] - 1) * asset->hop + asset->fftSize / 2;
    if (s.restore (window, addStatic) && s.validFrom() <= neededFrom)
    {
        // ... and its ring must not have wrapped so far that the guard reaches the note's start.
        const double speed = std::abs (engine.sourceSpeed (layer * perStream));
        const double reach = speed * ((engine.longestLifeSeconds (layer * perStream) + engine.longestDelaySeconds()) * asset->sampleRate + maxPiece);
        bool clear = true;
        for (int b = 0; b < perStream && clear; ++b)
        {
            const GrainSource g = s.grainSource (b);
            const double guard = static_cast<double> (g.guard * guardFrames) + std::ceil (speed * maxPiece * g.rate);
            clear = static_cast<double> (g.wrapFrom) + 1.0 + guard + reach * g.rate <= static_cast<double> (neededFrom) * g.rate;
        }
        if (clear)
            return true;
    }
    s.start (streamSettings, firstFrames[static_cast<std::size_t> (layer)], bandLayout);
    return false;
}

void TimeVoice::renderAhead (int piece) noexcept
{
    // A frame at a time for the stream furthest from being a frame ahead of the next piece: the
    // streams' frame boundaries coincide, and without this every stream would render its next
    // frame in the same block. As many frames per piece as the streams need on average over a
    // hop (one for a few streams; several for many: Classic's bands, random steps' streams), so
    // the work is spread evenly instead of all landing in one block.
    double perPiece = 0.0;
    for (int k = 0; k < active; ++k)
    {
        const double speed = engine.sourceSpeed (k * perStream);
        if (speed > 0.0)
            perPiece += std::min (4.0, speed) * piece / asset->hop;
    }
    const int budget = std::max (1, static_cast<int> (std::ceil (perPiece))) + catchUpFrames (piece);  // (catching up: see the header)
    if (aheadWant.size() < static_cast<std::size_t> (active))
        return;  // (not prepared for these streams)
    wantAhead (piece);
    for (int done = 0; done < budget; ++done)
    {
        int best = -1, most = 0;
        for (int k = 0; k < active; ++k)
            if (aheadWant[static_cast<std::size_t> (k)] > most)
            {
                most = aheadWant[static_cast<std::size_t> (k)];
                best = k;
            }
        if (best < 0)
            break;
        streams[static_cast<std::size_t> (best)].renderFrame();
        --aheadWant[static_cast<std::size_t> (best)];  // (a frame rendered: one fewer short, framesShort)
        ++work.aheadFrames;
    }
}

void TimeVoice::wantAhead (int piece) noexcept
{
    // Worked out once a piece, not once for every frame of the budget: each asks every band of
    // the stream how far its grains read (many streams, a budget grown by catching up: the
    // audio thread's time).
    for (int k = 0; k < active; ++k)
    {
        const double speed = engine.sourceSpeed (k * perStream);
        int want = 0;
        if (speed > 0.0)  // (frozen: nothing new to read)
        {
            const double lead = std::min (4.0 * asset->hop, asset->hop / speed);
            want = framesDue (k, piece + static_cast<int> (lead));
        }
        aheadWant[static_cast<std::size_t> (k)] = want;
    }
}

void TimeVoice::planAhead (int piece) noexcept
{
    // What the next piece (as long as this one) will render first: the frames its grains need
    // (fill), then the frame-ahead budget, a frame at a time to the stream furthest from being a
    // frame ahead (renderAhead): the same frames, in the same streams, worked out the same way.
    const auto n = static_cast<std::size_t> (active);
    if (aheadCount.size() < n || aheadWant.size() < n)
        return;  // (not prepared for these streams)
    plannedPiece = piece;
    std::fill_n (aheadCount.begin(), n, 0);
    for (int k = 0; k < active; ++k)
        aheadCount[static_cast<std::size_t> (k)] = framesDue (k, piece);
    double perPiece = 0.0;
    for (int k = 0; k < active; ++k)
    {
        const double speed = engine.sourceSpeed (k * perStream);
        if (speed > 0.0)
            perPiece += std::min (4.0, speed) * piece / asset->hop;
    }
    const int budget = std::max (1, static_cast<int> (std::ceil (perPiece))) + catchUpFrames (piece);  // (catching up: see the header)
    wantAhead (piece);
    for (int done = 0; done < budget; ++done)
    {
        int best = -1, most = 0;
        for (int k = 0; k < active; ++k)
        {
            const int missing = aheadWant[static_cast<std::size_t> (k)] - aheadCount[static_cast<std::size_t> (k)];
            if (missing > most)
            {
                most = missing;
                best = k;
            }
        }
        if (best < 0)
            break;
        ++aheadCount[static_cast<std::size_t> (best)];
    }
    int jobs = 0;
    for (int k = 0; k < active; ++k)
        if (aheadCount[static_cast<std::size_t> (k)] > 0)
        {
            aheadStream[static_cast<std::size_t> (jobs)] = k;
            aheadCount[static_cast<std::size_t> (jobs)] = aheadCount[static_cast<std::size_t> (k)];
            ++jobs;
        }
    if (jobs == 0)
        return;
    // (the count first: a helper may take a job the moment it is queued)
    pendingAhead.store (jobs, std::memory_order_release);
    if (aheadOnHelpers && helpers != nullptr && helpers->numThreads() > 0
        && helpers->push (&TimeVoice::aheadJob, this, jobs, RealtimeWorkers::Priority::urgent))
        return;
    pendingAhead.store (0, std::memory_order_release);
    const std::int64_t began = ticksNow();
    for (int j = 0; j < jobs; ++j)
    {
        for (int i = 0; i < aheadCount[static_cast<std::size_t> (j)]; ++i)
            streams[static_cast<std::size_t> (aheadStream[static_cast<std::size_t> (j)])].renderFrame();
        work.aheadFrames += aheadCount[static_cast<std::size_t> (j)];
    }
    work.aheadTicks += ticksNow() - began;
}

void TimeVoice::aheadJob (void* voice, int index) noexcept
{
    auto* v = static_cast<TimeVoice*> (voice);
    const auto j = static_cast<std::size_t> (index);
    LayerStream& s = v->streams[static_cast<std::size_t> (v->aheadStream[j])];
    for (int i = 0; i < v->aheadCount[j]; ++i)
        s.renderFrame();
    v->pendingAhead.fetch_sub (1, std::memory_order_release);
}

void TimeVoice::render (float* left, float* right, int count) noexcept
{
    settle();
    const int layers = active;
    int lastPiece = 0;
    if (count > 0)
    {
        renderSnapAgain();                       // (a new snap strength: the frames rendered already)
        noteJumps (std::min (maxPiece, count));  // (catching up: what the setters since the last render() added)
    }

    for (int done = 0; done < count;)
    {
        const int piece = std::min (maxPiece, count - done);
        for (int k = 0; k < layers; ++k)
            fillNeeded (k, piece);
        // The frame ahead: rendered with the plan when this piece is the one planned for (the
        // same frames as here; not a second budget on top), else here as it was. A voice's
        // first piece has no plan yet and renders none here either (2026-11-13): its grains
        // read what its fill rendered, and its frames ahead come with the plan at this
        // render()'s end like every later piece's: on the helpers where there are any, not on
        // the audio thread in the one block that also starts the voice (a dozen frames in a
        // block, in a host's test log: every heavy block there was such a one).
        const bool planned = done == 0 && piece == plannedPiece;
        const bool first = done == 0 && firstPiece;
        firstPiece = false;
        if (renderAheadEnabled && ! planned && ! first)
        {
            const std::int64_t began = ticksNow();
            renderAhead (piece);
            work.aheadTicks += ticksNow() - began;
        }
        for (int k = 0; k < layers; ++k)
        {
            // The guard: a stream may run one frame further ahead than it must, and the frames
            // rendered before a grain's last piece reach that piece's end (up to speed x piece).
            const double speed = std::abs (engine.sourceSpeed (k * perStream));
            // (catching up: the source samples this piece's grains reach that are not rendered yet)
            std::int64_t shortBy = 0;
            // (short of what the stream offers: while it renders again, what it had reached)
            if (static_cast<std::size_t> (k) < debt.size() && debt[static_cast<std::size_t> (k)] > 0 && ! idle (k))
                shortBy = std::max<std::int64_t> (0, neededEnd (k, piece) - streams[static_cast<std::size_t> (k)].readyEnd());
            for (int b = 0; b < perStream; ++b)
            {
                GrainSource& source = sources[static_cast<std::size_t> (k * perStream + b)];
                if (idle (k))
                {
                    source = GrainSource {};  // (no grains)
                    continue;
                }
                source = streams[static_cast<std::size_t> (k)].grainSource (b);
                source.guard = source.guard * guardFrames + static_cast<std::int64_t> (std::ceil (speed * maxPiece * source.rate));
                source.behind = shortBy > 0 ? static_cast<std::int64_t> (std::ceil (static_cast<double> (shortBy) * source.rate)) : 0;
            }
        }
        float* sends[2 * room::numSends];
        for (int k = 0; k < 2 * room::numSends; ++k)
            sends[k] = sendOuts[k] != nullptr ? sendOuts[k] + done : nullptr;
        engine.setSendOutputs (sends);
        const GrainEngine::Work before = engine.work();
        const std::int64_t began = ticksNow();
        engine.render (sources.data(), left + done, right + done, piece);
        work.grainTicks += ticksNow() - began;
        const GrainEngine::Work& after = engine.work();
        work.grains.samples += after.samples - before.samples;
        work.grains.crushed += after.crushed - before.crushed;
        work.grains.matrix += after.matrix - before.matrix;
        work.grains.stepped += after.stepped - before.stepped;
        work.grains.bent += after.bent - before.bent;
        work.grains.thinned += after.thinned - before.thinned;
        work.grains.gated += after.gated - before.gated;
        work.keep = engine.keepChance();
        work.grainsNow = engine.activeGrains();
        payDebts (piece);
        done += piece;
        lastPiece = piece;
    }
    plannedPiece = 0;
    if (lastPiece > 0)
        noteAsked();
    if (renderAheadEnabled && lastPiece > 0)
        planAhead (lastPiece);
}

} // namespace gss
