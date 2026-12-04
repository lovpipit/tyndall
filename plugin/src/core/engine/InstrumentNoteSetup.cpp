// Instrument: setting up a voice and its parts for a new note (B derived from A, the curves, the layers'
// places, motions, particles, materials and glitches, the attacks' place, the parts' powers), split from
// Instrument.cpp 2026-11-09.

#include "core/engine/InstrumentInternal.h"

namespace gss
{
// B's part from A's (S3-4): its playheads A's by percentage (positions, speeds and offsets in
// its seconds), each layer kept with its chance p, A's with 1 - p.
void Instrument::deriveB (Voice& v, const InstrumentSettings& s) noexcept
{
    Part& a = v.part[0];
    Part& b = v.part[1];
    const SlotAsset* const sampleB = assetB != nullptr ? b.asset : nullptr;  // (B's sample this voice reads)
    bool wanted = false;
    for (int k = 0; k < InstrumentSettings::maxLayers; ++k)
        wanted = wanted || (k < std::max (asset->numLayers, sampleB != nullptr ? sampleB->numLayers : 0) && mixOf (s, k) > 0.0f);
    const bool classic = classicFor (s);
    // (2026-11-23: on the hits, B from its own hit; 0 otherwise)
    const double shiftB = s.positionOnHits && std::isfinite (s.hitShiftB) ? s.hitShiftB : 0.0;
    if (classic && assetB != nullptr)
        wanted = largestMixB (s.curves, s.mixB) > 0.0f;  // (some band takes B)
    b.on = assetB != nullptr && wanted;
    if (classic)
    {
        // The bands' chances come with their curves (bandCurvesOf); B's playheads through its clip
        // as below.
        if (b.on)
        {
            const double r = b.ratio;
            b.grains = a.grains;
            b.grains.startSec = b.origin + (s.grains.startSec + shiftB) * r;
            b.grains.speed = s.grains.speed * r;
            b.mainOffset = a.mainOffset / a.ratio * r;
            b.layered = false;
            b.programs = {};
        }
        bandCurvesOf (v, s);
        return;
    }
    if (! b.on)
        return;
    for (int k = 0; k < asset->numLayers; ++k)
    {
        GrainProgram& p = a.programs[static_cast<std::size_t> (k)];
        p.keep = 1.0f - mixOf (s, k);
        a.layered = a.layered || p.keep != 1.0f;
    }
    // (from the timeline: A's offsets back from its seconds, into B's)
    const double r = b.ratio;
    b.grains = a.grains;
    b.grains.startSec = b.origin + (s.grains.startSec + shiftB) * r;
    b.grains.speed = s.grains.speed * r;
    b.mainOffset = a.mainOffset / a.ratio * r;
    b.layered = false;
    for (int k = 0; k < InstrumentSettings::maxLayers; ++k)
    {
        GrainProgram q = k < asset->numLayers ? a.programs[static_cast<std::size_t> (k)] : GrainProgram {};
        q.offsetSec = q.offsetSec / a.ratio * r;
        q.keep = k < sampleB->numLayers ? mixOf (s, k) : 0.0f;
        b.programs[static_cast<std::size_t> (k)] = q;
        if (k < sampleB->numLayers)
            b.layered = b.layered || q.offsetSec != 0.0 || q.speedScale != 1.0 || q.sprayScale != 1.0 || q.gain != 1.0f || q.keep != 1.0f;
    }
}

void Instrument::bandCurvesOf (Voice& v, const InstrumentSettings& s) noexcept
{
    Part& a = v.part[0];
    Part& b = v.part[1];
    const float mix = b.on ? std::clamp (std::isfinite (s.mixB) ? s.mixB : 0.0f, 0.0f, 1.0f) : 0.0f;
    for (int i = 0; i < 2; ++i)
    {
        Part& p = v.part[i];
        BandCurves& c = p.curves;
        c.curves = &v.settings.curves;  // (the voice's own copy: it follows the controls live)
        c.keep = i == 0 ? 1.0f - mix : mix;
        c.mixSign = b.on ? (i == 0 ? -1.0f : 1.0f) : 0.0f;
        // (its own speed: the timeline's through its clip, at the start and live alike)
        c.speed = (std::isfinite (s.grains.speed) ? std::max (0.0, s.grains.speed) : 1.0) * p.ratio;
        c.spraySec = std::isfinite (a.grains.spraySec) ? std::max (0.0, a.grains.spraySec) : 0.0;
        c.maxSpeed = maxSpeed;
        c.maxSpraySec = maxSpraySec;
    }
    (void) b;
}

// A voice set up for a note, its programs, layered flag and main offset given: the engines
// started, its fills on their way. Real-time safe.
void Instrument::setupVoice (Voice& voice, int key, int steps, float velocity, const InstrumentSettings& s) noexcept
{
    Voice* const v = &voice;
    v->settings = s;
    v->stage = Voice::Stage::waiting;
    v->key = key;
    v->steps = steps;
    v->prismChord = prismCopies (key, steps, s.chordHeld);
    v->snapChord = snapChordOf (steps, s);
    v->noiseTune = std::isfinite (s.noiseTune) ? std::clamp (s.noiseTune, 0.0f, 1.0f) : 0.0f;
    v->tunePcs = tunePcsOf (v->snapChord);
    v->velocity = std::isfinite (velocity) ? std::clamp (velocity, 0.0f, 1.0f) : 1.0f;
    const float depth = std::isfinite (s.velocityDepth) ? std::clamp (s.velocityDepth, 0.0f, 1.0f) : 1.0f;
    v->level = depth >= 1.0f ? v->velocity : 1.0f - depth * (1.0f - v->velocity);  // (depth 1: exactly the velocity)
    v->env = 0.0;
    v->age = 0;
    v->envClock = 0;
    v->xfade = 1.0;
    v->xfadeStep = 0.0;
    v->stale = false;
    v->envFollows = false;
    v->frozen = false;
    v->startOffset = s.curves.offset;
    v->startOffsetRange = s.curves.offsetRangeSec;
    setupFilter (*v, s);
    for (int ch = 0; ch < 2; ++ch)
        v->ic1[ch] = v->ic2[ch] = 0.0f;
    for (int k = 0; k < room::numSends; ++k)
        for (int ch = 0; ch < 2; ++ch)
            v->sic1[k][ch] = v->sic2[k][ch] = 0.0f;
    crossfadeGains (s.grains.shape, v->gainTime, v->gainTiles, s.quality);
    Part& a = v->part[0];
    v->fadeDir = 0;
    bindPart (*v, 0);
    if (assetB != nullptr)
        bindPart (*v, 1);
    a.grains = s.grains;
    a.on = true;
    for (Part& p : v->part)
        p.curves = BandCurves {};
    placeParts (*v, s);
    deriveB (*v, s);
    a.gain = partGain (0, v->piece[0], s);
    setupPart (*v, a, s, steps, v->grainSeed);
    if (v->part[1].on)
    {
        v->part[1].gain = partGain (1, v->piece[1], s);
        setupPart (*v, v->part[1], s, steps, v->grainSeed ^ seedOfB);
    }
    // The fills: A's layers, then B's.
    v->fillLayers[0] = a.useTime ? a.time.numStreams() : 0;
    v->fillLayers[1] = v->part[1].on && v->part[1].useTime ? v->part[1].time.numStreams() : 0;
    const int jobs = v->fillLayers[0] + v->fillLayers[1];
    v->fillAsked = 0;
    if (jobs > 0)
    {
        v->pendingFills.store (jobs, std::memory_order_release);
        v->fillWork.store (0, std::memory_order_relaxed);
        v->fillDone.store (0, std::memory_order_relaxed);
        v->fillAsked = ticksNow();
        if (workers == nullptr || workers->numThreads() == 0 || ! workers->push (&Instrument::fillJob, v, jobs))
        {
            v->fillAsked = 0;
            ++counters.fillsHere;
            for (int k = 0; k < v->fillLayers[0]; ++k)
                a.time.fill (k, fillAhead);
            for (int k = 0; k < v->fillLayers[1]; ++k)
                v->part[1].time.fill (k, fillAhead);
            v->pendingFills.store (0, std::memory_order_release);
        }
    }
}

// One part's engines started for the note (its grains and programs set). Real-time safe.
void Instrument::setupPart (Voice& v, Part& p, const InstrumentSettings& s, int steps, std::uint64_t seed) noexcept
{
    const SlotAsset& asset_ = *p.asset;
    GrainSettings attacks = p.grains;  // the attacks' grains: read faster or slower as they follow the key
    attacks.pitchRatio = static_cast<float> (followRatio (steps, s.transientFollow));
    const auto noiseRatio = static_cast<float> (followRatio (steps, s.noiseFollow));
    const float noiseSnap = std::isfinite (s.noiseSnap) ? std::clamp (s.noiseSnap, 0.0f, 1.0f) : 0.0f;
    p.useTime = v.gainTime > 0.0f;
    p.useTiles = v.gainTiles > 0.0f;
    p.attackTune.reset();  // (2026-11-26: no ring from the voice's last note, nor its strength)
    p.attackTune.set (v.noiseTune, v.tunePcs);
    p.attackTune.snap();
    p.timeStarted = false;
    p.timeFade = 1.0;
    for (int k = 0; k < asset_.numLayers; ++k)
    {
        const GrainProgram& q = p.programs[static_cast<std::size_t> (k)];
        int first = k;
        for (int j = 0; j < k; ++j)
        {
            const GrainProgram& o = p.programs[static_cast<std::size_t> (j)];
            if (o.offsetSec == q.offsetSec && o.speedScale == q.speedScale && o.sprayScale == q.sprayScale)
            {
                first = j;
                break;
            }
        }
        p.groupOf[static_cast<std::size_t> (k)] = static_cast<std::int8_t> (first);
    }
    const bool classic = p.curves.on();
    p.grouped = p.layered && ! classic;
    if (classic)
    {
        // Classic: the attacks at their place along the curves (B's offsets in its seconds).
        GrainProgram attack = p.curves.at (p.transientX);
        attack.offsetSec *= p.ratio;
        p.transients.start (attacks, s.transientProtect, asset_.numLayers, seed, &attack, attack.keep);
    }
    else if (p.grouped)
    {
        // The attacks are shared out by the layers' gains: a thinned layer's share is scaled to
        // its power (sqrt keep) rather than its grains thinned (a group's stream serves several).
        std::array<GrainProgram, InstrumentSettings::maxLayers> attackPrograms = p.programs;
        for (auto& q : attackPrograms)
            if (q.keep < 1.0f)
            {
                q.gain *= std::sqrt (std::max (0.0f, q.keep));
                q.keep = 1.0f;
            }
        applyAttackGlitch (p, s, asset_.numLayers);  // (kept by the groups for their start)
        p.transientGroups.start (attacks, s.transientProtect, asset_.numLayers, seed, attackPrograms.data(), p.groupOf.data());
    }
    else
        p.transients.start (attacks, s.transientProtect, asset_.numLayers, seed, nullptr, p.programs[0].keep);
    placeAttacks (v, p, s);
    applyAttackGlitch (p, s, asset_.numLayers);
    const auto places = layerPlaces (p, s);
    if (classic)
        p.curves.offsetScale = p.ratio;
    // A frame its last note asked for may still be on a helper, or part done here; whatever it
    // holds goes.
    dropTileFrame (p);
    if (p.tileParticles != nullptr)
        p.tileParticles->passOn (nullptr);
    p.tileShown = 0;
    if (p.useTiles)
    {
        TileSettings t;
        t.shape = p.grains.shape;
        t.startSec = p.grains.startSec;
        t.speed = p.grains.speed;
        t.spraySec = p.grains.spraySec;
        t.overlap = s.quality == InstrumentSettings::Quality::eco ? std::min (s.tileOverlap, 1.5f)
                  : s.quality == InstrumentSettings::Quality::high ? std::max (s.tileOverlap, 3.0f) : s.tileOverlap;
        t.tileJitter = s.tileJitter;
        t.steps = steps;
        t.snapStrength = s.snapStrength;
        t.numLayers = asset_.numLayers;
        t.withStatic = true;  // mono: every note owns its unpitched share
        t.pitchedGain = s.pitchedGain;
        t.staticGain = s.noiseGain;
        t.noiseRatio = noiseRatio;
        t.noiseSnap = noiseSnap;
        t.randomSteps = std::clamp (s.randomSteps, 0, 3);
        t.layers = p.programs;
        if (classic)
            t.curves = p.curves;
        t.places = places;
        t.motions = layerMotions (v, p, s);
        t.materials = layerMaterials (p, s);
        t.particles = layerParticles (p, s);
        withChord (v, s, &t.particles, &t.materials);
        t.chordPcs = v.snapChord;
        t.noiseTune = v.noiseTune;
        t.tunePcs = v.tunePcs;
        t.particleSeed = v.seed;  // (the grains' too: one dispersion for both, the same through restarts)
        t.particleElapsedSec = v.motionClock;
        t.well = s.well.used();
        t.room = s.room.used();
        for (int k = 0; k < static_cast<int> (t.prismCopies.size()); ++k)  // (as many as the grains have)
            t.prismCopies[static_cast<std::size_t> (k)] = static_cast<std::uint8_t> (classic ? particle::maxPrismVoices : p.time.preparedCopies (k));
        p.tiles.start (t, seed ^ 0x7111e5u);
        if (bendSteps != 0 || bendSemitones != 0.0f)
            p.tiles.setBend (bendSteps, bendSemitones);
        p.tileRead = asset_.hop;
    }
    if (p.useTime)
    {
        LayerStreamSettings stream;
        stream.steps = steps;
        stream.snapStrength = s.snapStrength;
        stream.chordPcs = v.snapChord;
        stream.noiseTune = v.noiseTune;
        stream.tunePcs = v.tunePcs;
        stream.withStatic = true;
        stream.pitchedGain = std::isfinite (s.pitchedGain) ? std::clamp (s.pitchedGain, 0.0f, 4.0f) : 1.0f;
        stream.staticGain = std::isfinite (s.noiseGain) ? std::clamp (s.noiseGain, 0.0f, 4.0f) : 1.0f;
        stream.noiseRatio = noiseRatio;
        stream.noiseSnap = noiseSnap;
        auto particles = layerParticles (p, s);
        withChord (v, s, &particles, nullptr);
        const NoteParticles note { particles.data(), static_cast<int> (particles.size()), v.seed, v.motionClock };
        p.time.start (p.grains, stream, seed, p.layered ? p.programs.data() : nullptr, classic ? &p.curves : nullptr, s.randomSteps, &note);
        p.time.setPlaces (places.data(), static_cast<int> (places.size()));
        if (const auto motions = layerMotions (v, p, s); motions != decltype (motions) {})
            p.time.setMotions (motions.data(), static_cast<int> (motions.size()));
        // (the glitches may start the streams earlier, as Doppler's motions: before the materials,
        // which a stream's start turns off)
        p.time.setBeat (s.beatSec);
        {
            // (2026-11-09) the well's fall: this note's scale steps down
            std::array<float, placement::fallMostSteps + 1> fall {}, rise {};
            for (int j = 0; j <= placement::fallMostSteps; ++j)
            {
                fall[static_cast<std::size_t> (j)] = static_cast<float> (degreeOffset (steps - j, asset_.key) - degreeOffset (steps, asset_.key));
                rise[static_cast<std::size_t> (j)] = static_cast<float> (degreeOffset (steps + j, asset_.key) - degreeOffset (steps, asset_.key));
            }
            p.time.setFallSteps (fall.data());
            // (and the glitches in key: the scale's steps up, the note's pitch as it sounds)
            p.time.setRiseSteps (rise.data(), 440.0 * std::exp2 ((snapMidi (static_cast<double> (v.key), asset_.key) - 69.0) / 12.0));
            chordTones (v, p, s);  // (2026-11-23: in chord, the chord's)
        }
        if (const auto glitches = layerGlitches (p, s); glitches != decltype (glitches) {})
            p.time.setGlitches (glitches.data(), static_cast<int> (glitches.size()));
        if (auto materials = layerMaterials (p, s); materials != decltype (materials) {})
        {
            withChord (v, s, nullptr, &materials);
            p.time.setMaterials (materials.data(), static_cast<int> (materials.size()));
        }
        if (s.well.on())
            p.time.setWell (s.well);
        if (s.room.on())
            p.time.setRoom (s.room);
        if (bendSteps != 0 || bendSemitones != 0.0f)
            p.time.setBend (bendSteps, bendSemitones);
        p.timeBendSteps = bendSteps;
        p.timeBendSemitones = bendSemitones;
        computePowers (p);
    }
}

std::array<LayerMaterial, InstrumentSettings::maxLayers> Instrument::layerMaterials (const Part& p, const InstrumentSettings& s) noexcept
{
    std::array<LayerMaterial, InstrumentSettings::maxLayers> out {};
    for (std::size_t k = 0; k < out.size(); ++k)
        out[k] = (p.curves.on() ? s.wholeMaterial : s.materials[k]).used();
    return out;
}

std::array<LayerParticle, InstrumentSettings::maxLayers> Instrument::layerParticles (const Part& p, const InstrumentSettings& s) noexcept
{
    std::array<LayerParticle, InstrumentSettings::maxLayers> out {};
    for (std::size_t k = 0; k < out.size(); ++k)
        out[k] = (p.curves.on() ? s.wholeParticle : s.particles[k]).used();
    return out;
}

std::array<GrainGlitch, InstrumentSettings::maxLayers> Instrument::layerGlitches (const Part& p, const InstrumentSettings& s) noexcept
{
    std::array<GrainGlitch, InstrumentSettings::maxLayers> out {};
    for (std::size_t k = 0; k < out.size(); ++k)
        out[k] = (p.curves.on() ? s.wholeGlitch : s.glitches[k]).used();
    return out;
}

void Instrument::applyAttackGlitch (Part& p, const InstrumentSettings& s, int layers) noexcept
{
    // (2026-11-09) The attacks' glitches: the layers' mean chances (Classic: the whole sample's), if on.
    GrainGlitch g {};
    if (s.glitchAttacks)
    {
        if (p.curves.on())
            g = s.wholeGlitch.used();
        else
        {
            const int n = std::clamp (layers, 1, InstrumentSettings::maxLayers);
            for (int k = 0; k < n; ++k)
            {
                const GrainGlitch l = s.glitches[static_cast<std::size_t> (k)].used();
                g.ratchet += l.ratchet / static_cast<float> (n);
                g.crush += l.crush / static_cast<float> (n);
                g.zip += l.zip / static_cast<float> (n);
            }
        }
    }
    if (p.grouped)
        p.transientGroups.setGlitch (g, s.beatSec);
    else
    {
        p.transients.grains().setGlitchAll (g);
        p.transients.grains().setBeat (s.beatSec);
    }
}

std::array<GrainPlace, InstrumentSettings::maxLayers> Instrument::layerPlaces (const Part& p, const InstrumentSettings& s) noexcept
{
    std::array<GrainPlace, InstrumentSettings::maxLayers> out = s.places;
    if (p.curves.on())
        out.fill (s.wholePlace);
    return out;
}

std::array<GrainMotion, InstrumentSettings::maxLayers> Instrument::layerMotions (const Voice& v, const Part& p, const InstrumentSettings& s) noexcept
{
    std::array<GrainMotion, InstrumentSettings::maxLayers> out = s.motions;
    const bool whole = p.curves.on();
    if (whole)
        out.fill (s.wholeMotion);
    for (std::size_t k = 0; k < out.size(); ++k)
    {
        GrainMotion& m = out[k];
        if (const float bar = whole ? v.wholeBar : v.motionBars[k]; bar > 0.0f && std::isfinite (bar))
            m.barSec = bar;
        m.clock = whole ? v.wholeClock : v.motionClocks[k];
        // (free: from the song's time; breathing from its bar, in the note's bar lengths, so it
        // stays on the bars whatever the tempo did before)
        const double song = m.kind == Motion::breathe ? v.songBar * std::max (0.25, static_cast<double> (m.barSec)) : v.songAt;
        m.clockSec = v.motionClock + (m.runsFree() ? song : 0.0);
        m = m.used();
    }
    return out;
}

void Instrument::placeAttacks (const Voice& v, Part& p, const InstrumentSettings& s) noexcept
{
    const auto places = layerPlaces (p, s);
    const auto motions = layerMotions (v, p, s);  // (stage 5b: the attacks moving with the clouds they are in)
    if (s.attackOwnPlace || p.curves.on())
    {
        // In one cloud: their own (still), or (Classic, following) the whole sample's.
        const GrainPlace one = s.attackOwnPlace ? s.attackPlace : s.wholePlace;
        const GrainMotion moves = s.attackOwnPlace ? GrainMotion {} : motions[0];  // (Classic: every layer's the whole's)
        if (p.grouped)
        {
            std::array<GrainPlace, InstrumentSettings::maxLayers> all;
            all.fill (one);
            std::array<GrainMotion, InstrumentSettings::maxLayers> allMoves;
            allMoves.fill (moves);
            p.transientGroups.setPlaces (all.data(), nullptr, allMoves.data());
        }
        else
            p.transients.setPlaces (&one, nullptr, 1, &moves);
        return;
    }
    // Following the layers: each attack grain in one layer's cloud, by the layer's share of the
    // sample's energy at its volume and its share of the part's grains (A/B).
    const int part = &p == &v.part[0] ? 0 : 1;
    const int layers = std::min (p.asset->numLayers, InstrumentSettings::maxLayers);
    std::array<float, InstrumentSettings::maxLayers> weights {};
    for (int k = 0; k < layers; ++k)
    {
        const GrainProgram& q = p.programs[static_cast<std::size_t> (k)];
        weights[static_cast<std::size_t> (k)] = layerEnergy[static_cast<std::size_t> (part)][static_cast<std::size_t> (std::clamp (p.piece, 0, maxPieces - 1))]
                                                           [static_cast<std::size_t> (k)]
                                              * q.gain * q.gain * std::clamp (q.keep, 0.0f, 1.0f);
    }
    if (p.grouped)
        p.transientGroups.setPlaces (places.data(), weights.data(), motions.data());
    else
        p.transients.setPlaces (places.data(), weights.data(), layers, motions.data());
}

// The time-domain grains' expected power (K9), per layer when the layers are apart. Real-time
// safe.
void Instrument::computePowers (Part& p) noexcept
{
    const SlotAsset& a = *p.asset;
    const int layers = p.time.numLayers();
    // The grains' expected power: the layers' sprays may have been narrowed (TimeVoice);
    // overlapping sub-bands add up in amplitude where their grains read alike.
    const GrainEngine& grains = p.time.grains();
    const double spray = grains.spray();
    const TimeBandLayout* layout = p.time.layout();
    if (layout != nullptr && layout != p.excessLayout)
    {
        std::fill (p.excessBins.begin(), p.excessBins.end(), 0.0f);
        for (const TimeBand& band : layout->bands)
            for (int b = band.lo; b < band.hi; ++b)
                p.excessBins[static_cast<std::size_t> (b)] += layout->weights[band.weightOffset + static_cast<std::size_t> (b - band.lo)];
        const int bins = static_cast<int> (p.excess.size()), ratio = a.fftSize / SlotAsset::transientSpectrumSize;
        std::fill (p.excess.begin(), p.excess.end(), 0.0f);
        std::vector<float>::size_type b = 0;
        for (int k = 0; k < bins; ++k)  // the bins the rest spectrum folded together (SlotAsset)
        {
            float sum = 0.0f;
            int count = 0;
            for (; b < p.excessBins.size() && std::min (bins - 1, static_cast<int> ((b + static_cast<std::size_t> (ratio / 2)) / static_cast<std::size_t> (ratio))) == k; ++b, ++count)
                sum += p.excessBins[b] * p.excessBins[b];
            p.excess[static_cast<std::size_t> (k)] = count > 0 ? sum / count : 1.0f;
        }
        p.excessLayout = layout;
    }
    p.timePower = {};
    GrainPower power;
    if (p.time.classic())
    {
        // The whole sample in bands: as one layer on the main playhead (the bands' own sprays and
        // places along the curves aside: within the curves' +-4 dB, S3-5).
        p.timePower = grainPower (grains, a.restSpectrum.data(), static_cast<int> (a.restSpectrum.size()),
                                  static_cast<double> (a.sampleRate) / SlotAsset::transientSpectrumSize, 1.0,
                                  layout != nullptr ? p.excess.data() : nullptr);
        return;
    }
    double scaleOfP = -1.0;
    for (int k = 0; k < layers; ++k)
    {
        const double scale = spray > 0.0 ? p.time.layerSpray (k) / spray : 1.0;
        if (scale != scaleOfP)  // the same for every layer unless some were narrowed
        {
            power = grainPower (grains, a.restSpectrum.data(), static_cast<int> (a.restSpectrum.size()),
                                static_cast<double> (a.sampleRate) / SlotAsset::transientSpectrumSize, scale,
                                layout != nullptr ? p.excess.data() : nullptr);
            scaleOfP = scale;
        }
        p.timePower.apart = power.apart;
        p.timePower.alike += power.alike / layers;
    }
    if (p.layered)
    {
        double sprayOfP = -1.0, speedOfP = -1.0;
        for (int k = 0; k < layers; ++k)
        {
            const double scale = spray > 0.0 ? p.time.layerSpray (k) / spray : 1.0;
            const double speedScale = p.programs[static_cast<std::size_t> (k)].speedScale;
            if (scale != sprayOfP || speedScale != speedOfP)
            {
                power = grainPower (grains, a.restSpectrum.data(), static_cast<int> (a.restSpectrum.size()),
                                    static_cast<double> (a.sampleRate) / SlotAsset::transientSpectrumSize, scale,
                                    layout != nullptr ? p.excess.data() : nullptr, speedScale);
                sprayOfP = scale;
                speedOfP = speedScale;
            }
            p.layerPower[static_cast<std::size_t> (k)] = power;
        }
    }
}
} // namespace gss
