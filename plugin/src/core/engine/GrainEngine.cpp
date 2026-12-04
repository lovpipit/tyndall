#include "core/engine/GrainEngine.h"

#include "core/dsp/FastMath.h"  // GSS_HAVE_AVX2
#include "core/dsp/Simd4.h"     // GSS_HAVE_SIMD4_OPS
#include "core/engine/GrainShape.h"

#include <algorithm>
#include <cmath>

namespace gss
{
namespace
{
constexpr double pi = 3.14159265358979323846;
constexpr int maxGrainsPerSource = 64;
constexpr int motionStep = 64;  // a moving grain's point worked out at every multiple of this (samples; stage 5b), its gains interpolated between
constexpr int spawnStep = 512;  // grains are started block by block of at most this (pool: overlap 16 x (1 + 512 / shortest grain) < 64)
// An engine of few sources (the attacks: one) holds at least this many: placed grains are heard up
// to 25 ms late (1200 samples at 48 kHz), so at overlap 16 (the most) and the shortest grains
// (7.5 ms on average, lengths +-90 %) about 140 can be alive at once. The pool is shared by the
// sources: an engine of many (the layer streams' sub-bands) has 64 per source it was prepared for,
// and runs many sources only at grain shapes whose grains are long (0.5: 39 ms at the least,
// 31 alive per source at overlap 16 and 25 ms late); at short grains few sources run (no bands).
constexpr int minPool = 256;

} // namespace

bool GrainEngine::foursCompiled() noexcept
{
    return GSS_HAVE_SIMD4_OPS != 0;
}

namespace
{
// Cubic (Catmull-Rom) interpolation between b and c.
inline float cubic (float a, float b, float c, float d, float t) noexcept
{
    return b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
}

// Envelope shapes over u in [0, 1]; the symmetric ones peak at 0.5.
double envelopeValue (GrainEnvelope shape, double u) noexcept
{
    switch (shape)
    {
        case GrainEnvelope::gaussian:
        {
            const double edge = std::exp (-0.5 * (0.5 / 0.15) * (0.5 / 0.15));
            return std::max (0.0, (std::exp (-0.5 * ((u - 0.5) / 0.15) * ((u - 0.5) / 0.15)) - edge) / (1.0 - edge));
        }
        case GrainEnvelope::trapezoid:
            return std::clamp (std::min (u, 1.0 - u) / 0.25, 0.0, 1.0);
        case GrainEnvelope::percussive:
        case GrainEnvelope::reversed:
        {
            const double v = shape == GrainEnvelope::percussive ? u : 1.0 - u;
            const double attack = 0.1, k = 5.0;
            if (v < attack)
                return std::sin (0.5 * pi * v / attack) * std::sin (0.5 * pi * v / attack);
            const double tail = std::exp (-k * (1.0 - attack));
            return std::max (0.0, (std::exp (-k * (v - attack)) - tail) / (1.0 - tail));
        }
        case GrainEnvelope::smooth:
        default:
            return 0.5 - 0.5 * std::cos (2.0 * pi * u);
    }
}

// The tables: the settings' shapes, then the glitches' (GrainEngine::ratchetEnvelope, zipEnvelope).
double tableValue (std::size_t shape, double u) noexcept
{
    if (shape == static_cast<std::size_t> (GrainEngine::ratchetEnvelope))
        return glitch::tukey (u, 0.05, 0.05);
    if (shape == static_cast<std::size_t> (GrainEngine::zipEnvelope))
        return glitch::tukey (u, 0.08, 0.2);
    if (shape == static_cast<std::size_t> (GrainEngine::holeEnvelope))
        return glitch::tukey (u, 0.06, 0.12);
    if (shape == static_cast<std::size_t> (GrainEngine::fallEnvelope))
        return glitch::tukey (u, 0.06, 0.15);
    return envelopeValue (static_cast<GrainEnvelope> (shape), u);
}
} // namespace

void GrainEngine::prepare (int rate, int sources)
{
    sampleRate = std::max (1, rate);
    maxSources = std::max (1, sources);
    streams.assign (static_cast<std::size_t> (maxSources), Stream {});
    grains.assign (std::max (static_cast<std::size_t> (minPool), static_cast<std::size_t> (maxSources) * maxGrainsPerSource), Grain {});
    numActive = 0;
    for (auto& path : darkPath)
        path.assign (static_cast<std::size_t> (spawnStep), 0.0f);
    for (auto& send : sendPath)
        for (auto& path : send)
            path.assign (static_cast<std::size_t> (spawnStep), 0.0f);
    darkFilter.prepare (sampleRate);
    double hannPower = 0.0;
    for (std::size_t s = 0; s < envelopes.size(); ++s)
    {
        auto& table = envelopes[s];
        table.resize (envelopePoints + 1);
        double power = 0.0, first = 0.0, second = 0.0;
        for (int i = 0; i <= envelopePoints; ++i)
        {
            table[static_cast<std::size_t> (i)] = static_cast<float> (tableValue (s, static_cast<double> (i) / envelopePoints));
            const double p = static_cast<double> (table[static_cast<std::size_t> (i)]) * table[static_cast<std::size_t> (i)];
            power += p;
            (2 * i <= envelopePoints ? first : second) += p;
        }
        firstHalfPower[s] = static_cast<float> (first / (envelopePoints / 2 + 1));
        secondHalfPower[s] = static_cast<float> (second / (envelopePoints - envelopePoints / 2));
        power /= envelopePoints + 1;
        if (s == 0)
            hannPower = power;
        envelopeGains[s] = static_cast<float> (std::sqrt (hannPower / power));
        envelopePower[s] = static_cast<float> (power);
    }
    referencePower = static_cast<float> (hannPower);
    beatSamples = glitch::defaultBeatSec * sampleRate;
    start (GrainSettings {}, 1, 0);
}

std::uint64_t GrainEngine::nextRandom (std::uint64_t& state) noexcept
{
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

double GrainEngine::uniform (std::uint64_t& state, double lo, double hi) noexcept
{
    return lo + (hi - lo) * static_cast<double> (nextRandom (state) >> 11) * (1.0 / 9007199254740992.0);
}

void GrainEngine::applyPerGrain (const GrainSettings& s) noexcept
{
    auto finite = [] (double v, double fallback) { return std::isfinite (v) ? v : fallback; };
    settings.lengthScale = static_cast<float> (std::clamp (finite (s.lengthScale, 1.0), 0.25, 4.0));
    settings.lengthJitter = static_cast<float> (std::clamp (finite (s.lengthJitter, 0.0), 0.0, 0.9));
    settings.overlap = static_cast<float> (std::clamp (finite (s.overlap, 2.0), 0.1, 16.0));
    settings.onsetJitter = static_cast<float> (std::clamp (finite (s.onsetJitter, 1.0), 0.0, 1.0));
    settings.pitchRatio = static_cast<float> (std::clamp (finite (s.pitchRatio, 1.0), 0.25, 4.0));
    settings.spraySec = std::max (0.0, finite (s.spraySec, 0.0));
    settings.skew = static_cast<float> (std::clamp (finite (s.skew, 0.0), -1.0, 1.0));
    settings.skewRandom = static_cast<float> (std::clamp (finite (s.skewRandom, 0.0), 0.0, 2.0));
    settings.volumeRandomDb = static_cast<float> (std::clamp (finite (s.volumeRandomDb, 0.0), 0.0, 48.0));
    settings.balanceRandom = static_cast<float> (std::clamp (finite (s.balanceRandom, 0.0), 0.0, 1.0));
    settings.reverseProbability = static_cast<float> (std::clamp (finite (s.reverseProbability, 0.0), 0.0, 1.0));
    settings.octaveProbability = static_cast<float> (std::clamp (finite (s.octaveProbability, 0.0), 0.0, 1.0));
    settings.envelope = static_cast<int> (s.envelope) > static_cast<int> (GrainEnvelope::reversed) ? GrainEnvelope::smooth : s.envelope;
    float durationMs, bandSemitones;
    shapeDims (settings.shape, durationMs, bandSemitones);
    lengthSeconds = durationMs / 1000.0 * settings.lengthScale;
    // Poisson onsets with overlap grains sounding at any time on average.
    gapSamples = lengthSeconds * sampleRate / settings.overlap;
    baseGain = static_cast<float> (1.0 / std::sqrt (std::max (1.0, static_cast<double> (settings.overlap))));
}

void GrainEngine::start (const GrainSettings& s, std::uint64_t seed, int sources) noexcept
{
    auto finite = [] (double v, double fallback) { return std::isfinite (v) ? v : fallback; };
    settings = s;
    settings.shape = static_cast<float> (std::clamp (finite (s.shape, 0.0), 0.0, 1.0));
    settings.speed = std::max (0.0, finite (s.speed, 1.0));
    settings.startSec = finite (s.startSec, 0.0);
    applyPerGrain (s);
    numSources = std::clamp (sources, 0, maxSources);
    now = 0;
    numActive = 0;
    displaced = 0;
    dropped = 0;
    stretchedCount = 0;
    heldCount = 0;
    worked = {};
    keepNow = 1.0;
    workNow = 0.0;
    gateWork = 0.0;
    chunkEnd = 0;
    // Pre-roll: onsets from one longest grain before the note, so it starts with the cloud full.
    prerollSamples = settings.preroll ? lengthSeconds * (1.0 + settings.lengthJitter) * sampleRate : 0.0;
    for (int i = 0; i < maxSources; ++i)
    {
        Stream& stream = streams[static_cast<std::size_t> (i)];
        stream.program = GrainProgram {};
        stream.place = GrainPlace {};
        stream.motion = GrainMotion {};
        stream.bandPlace = 0.5f;
        stream.lag = 0.0;
        stream.entry = 0.0;
        stream.glitch = GrainGlitch {};
        stream.jumpRoom = 0.0;
        stream.begin = 0.0;
        std::uint64_t mix = seed + 0x632be59bd9b4e019ull * static_cast<std::uint64_t> (i + 1);
        stream.rng = nextRandom (mix);  // a sequence of its own per source
        stream.thinRng = stream.rng ^ 0x9e3779b97f4a7c15ull;  // (the work ceiling's: apart from it)
        stream.nextOnset = -prerollSamples + nextGap (stream.rng);
    }
    numChoices = 0;
    longestDelay = 0.0;
    beginKnown = false;
    darkOn = false;
    darkFilter.reset();
    gravity = {};  // (stage 5e: a note's own, set after the start)
    room = {};
    roomOn = false;
}

void GrainEngine::setPlace (int source, const GrainPlace& place, bool more) noexcept
{
    if (source >= 0 && source < maxSources)
        streams[static_cast<std::size_t> (source)].place = place.clean();
    if (! more)
        updateDelay();
}

void GrainEngine::setMotion (int source, const GrainMotion& motion, float bandPlace) noexcept
{
    if (source < 0 || source >= maxSources)
        return;
    Stream& stream = streams[static_cast<std::size_t> (source)];
    stream.motion = motion.used();
    stream.bandPlace = std::isfinite (bandPlace) ? std::clamp (bandPlace, 0.0f, 1.0f) : 0.5f;
}

void GrainEngine::setLag (int source, double seconds, double entrySeconds) noexcept
{
    if (source < 0 || source >= maxSources)
        return;
    Stream& stream = streams[static_cast<std::size_t> (source)];
    const double lag = std::round (std::clamp (std::isfinite (seconds) ? seconds : 0.0, 0.0, 1.0) * sampleRate);
    const double entry = entrySeconds < 0.0 || ! std::isfinite (entrySeconds) ? lag : std::min (lag, std::round (std::min (entrySeconds, 1.0) * sampleRate));
    if (now == 0)
        stream.nextOnset += entry - stream.entry;  // (a note's start: its first grains that much later)
    stream.lag = lag;
    stream.entry = entry;
}

void GrainEngine::setGlitch (int source, const GrainGlitch& glitch) noexcept
{
    if (source >= 0 && source < maxSources)
        streams[static_cast<std::size_t> (source)].glitch = glitch.used();
}

void GrainEngine::setBeat (double seconds) noexcept
{
    const double beat = std::isfinite (seconds) && seconds > 0.0 ? seconds : glitch::defaultBeatSec;
    beatSamples = std::clamp (beat, glitch::shortestBeatSec, glitch::longestBeatSec) * sampleRate;
}

double GrainEngine::wantedWork() const noexcept
{
    // What the settings ask for, in work units sounding at a time: per source, its grains a sample
    // (its onsets, the share kept for A / B) x what one costs: its length, a ratchet's pieces or a
    // zipped grain's life, by the way it is rendered. Means only (lengths at their middle, a
    // ratchet's repeats over its seven counts); a pulled grain's longer life is thinned by as much
    // (spawn), so the well counts as steps only.
    const double length = std::max (2.0, lengthSeconds * sampleRate);
    double wanted = 0.0;
    for (int s = 0; s < numSources; ++s)
    {
        const Stream& stream = streams[static_cast<std::size_t> (s)];
        const GrainGlitch& glitch = stream.glitch;
        const bool moving = stream.motion.on() || gravity.on();
        const bool placed = moving || ! stream.place.centred() || roomOn;
        // (their reads bent: moving with the Doppler shift; pulled by the well, taken by its cloud's centre)
        const bool readBent = (stream.motion.on() && stream.motion.doppler) || placement::wellPull (gravity, stream.place.x, stream.place.z) > 0.0f;
        const double crush = glitch.crush * crushedWork;
        const double plain = 1.0 + (placed ? matrixWork : 0.0) + (moving ? steppedWork : 0.0) + (readBent ? bentWork : 0.0) + crush;
        const double bent = 1.0 + matrixWork + steppedWork + bentWork + crush;
        double ratchet = 0.0;  // a ratcheted grain's samples
        if (glitch.ratchet > 0.0f)
            for (const double note : { 0.125, 0.0625 })
            {
                const double hop = std::max (2.0, std::round (note * beatSamples));
                const double piece = std::max (2.0, std::min ({ length, std::round (glitch::ratchetPieceSec * sampleRate), std::floor (0.9 * hop) }));
                const int most = std::max (glitch::ratchetFewest, 1 + static_cast<int> ((glitch::ratchetLongestSec * sampleRate - piece) / hop));
                double repeats = 0.0;
                for (int r = glitch::ratchetFewest; r <= glitch::ratchetMost; ++r)
                    repeats += std::min (r, most);
                repeats /= glitch::ratchetMost - glitch::ratchetFewest + 1;
                ratchet += (note == 0.125 ? 0.6 : 0.4) * repeats * piece;
            }
        const double zipLife = std::clamp (length, std::round (glitch::zipShortestSec * sampleRate), std::round (glitch::zipLongestSec * sampleRate));
        const double ratcheted = glitch.ratchet, zipped = (1.0 - ratcheted) * glitch.zip;
        const double each = (1.0 - ratcheted - zipped) * length * plain + ratcheted * ratchet * plain + zipped * zipLife * bent;
        wanted += std::clamp (static_cast<double> (stream.program.keep), 0.0, 1.0) / gapSamples * each;
    }
    return wanted;
}

double GrainEngine::longestLifeSeconds (int source) const noexcept
{
    const GrainGlitch& g = streams[static_cast<std::size_t> (std::clamp (source, 0, maxSources - 1))].glitch;
    double life = longestGrainSeconds();
    if (g.ratchet > 0.0f)
        life = std::max (life, glitch::ratchetLongestSec);
    if (g.zip > 0.0f)
        life = std::max (life, glitch::zipLongestSec);
    if (gravity.on() && gravity.mode != WellMode::sink)  // (2026-11-09: the black hole's and the fall's longer lives)
        life = std::max (life, gravity.mode == WellMode::fall ? placement::fallLongestSec : placement::holeLongestSec);
    return life;
}

double GrainEngine::lagSeconds (int source) const noexcept
{
    return source >= 0 && source < maxSources ? streams[static_cast<std::size_t> (source)].lag / sampleRate : 0.0;
}

void GrainEngine::setPlaces (const GrainPlace* places, const float* weights, int count, const GrainMotion* motions) noexcept
{
    numChoices = 0;
    count = places != nullptr ? std::clamp (count, 0, maxChoices) : 0;
    const auto weightOf = [weights] (int i) {
        return weights != nullptr ? (std::isfinite (weights[i]) ? std::max (0.0, static_cast<double> (weights[i])) : 0.0) : 1.0;
    };
    // (a cloud's own movement only: orbit, swing, drift, breathing, swarm)
    const auto cloudMotion = [motions] (int i) {
        GrainMotion m = motions != nullptr ? motions[i] : GrainMotion {};
        if (! m.movesCloud())
            m.kind = Motion::none;
        m.flow = Flow::none;
        m.doppler = false;  // (the attacks as they are)
        return m.used();  // (off: the default exactly, so still clouds stay alike)
    };
    bool any = false;
    double total = 0.0;
    for (int i = 0; i < count; ++i)
    {
        any = any || ! places[i].clean().centred() || cloudMotion (i).on();
        total += weightOf (i);
    }
    if (any)
    {
        double sum = 0.0, depth = 0.0;
        for (int i = 0; i < count; ++i)
        {
            const double share = total > 0.0 ? weightOf (i) / total : 1.0 / count;  // (all weights 0: alike)
            sum += share;
            choices[static_cast<std::size_t> (i)] = places[i].clean();
            choiceMotions[static_cast<std::size_t> (i)] = cloudMotion (i);
            choiceUpTo[static_cast<std::size_t> (i)] = sum;
            depth += share * choices[static_cast<std::size_t> (i)].z;
        }
        choiceDepth = static_cast<float> (std::clamp (depth, 0.0, 1.0));
        choiceUpTo[static_cast<std::size_t> (count - 1)] = 2.0;  // (rounding: the last takes the rest)
        // Alike clouds are one (no draw to pick among them).
        bool alike = true;
        for (int i = 1; i < count && alike; ++i)
            alike = choices[static_cast<std::size_t> (i)] == choices[0] && choiceMotions[static_cast<std::size_t> (i)] == choiceMotions[0];
        numChoices = alike ? 1 : count;
    }
    updateDelay();
}

void GrainEngine::updateDelay() noexcept
{
    // The latest any grain is heard: its cloud's centre's depth (or the clouds' mean depth).
    double furthest = 0.0;
    if (numChoices > 0)
        furthest = choiceDepth;
    else
        for (int i = 0; i < numSources; ++i)
            furthest = std::max (furthest, static_cast<double> (streams[static_cast<std::size_t> (i)].place.z));
    longestDelay = std::ceil (placement::delaySeconds (static_cast<float> (furthest)) * sampleRate);
}

double GrainEngine::nextGap (std::uint64_t& rng) noexcept
{
    // At random: exponential gaps (Poisson onsets); evenly spaced the further onsetJitter goes
    // down (the mean gap the same).
    const double random = -std::log (1.0 - uniform (rng, 0.0, 1.0));
    if (settings.onsetJitter >= 1.0f)
        return gapSamples * random;
    const double j = settings.onsetJitter;
    return gapSamples * ((1.0 - j) + j * random);
}

void GrainEngine::setProgram (int source, const GrainProgram& program) noexcept
{
    if (source < 0 || source >= maxSources)
        return;
    GrainProgram p = program;
    if (! std::isfinite (p.offsetSec))
        p.offsetSec = 0.0;
    p.speedScale = std::isfinite (p.speedScale) ? std::max (0.0, p.speedScale) : 1.0;
    p.sprayScale = std::isfinite (p.sprayScale) ? std::max (0.0, p.sprayScale) : 1.0;
    p.gain = std::isfinite (p.gain) ? std::max (0.0f, p.gain) : 1.0f;
    p.keep = std::isfinite (p.keep) ? std::clamp (p.keep, 0.0f, 1.0f) : 1.0f;
    streams[static_cast<std::size_t> (source)].program = p;
}

void GrainEngine::setLive (const GrainSettings& s) noexcept
{
    applyPerGrain (s);
}

void GrainEngine::setSpeedKeepingPlace (double speed) noexcept
{
    speed = std::isfinite (speed) ? std::max (0.0, speed) : settings.speed;
    if (speed == settings.speed)
        return;
    const double t = static_cast<double> (now) / sampleRate;
    for (int i = 0; i < numSources; ++i)
    {
        Stream& stream = streams[static_cast<std::size_t> (i)];
        GrainProgram& p = stream.program;
        p.offsetSec += (settings.speed - speed) * p.speedScale * (stream.lag != 0.0 ? t - stream.lag / sampleRate : t);  // where it reads now stays
    }
    settings.speed = speed;
}

void GrainEngine::setProgramKeepingPlace (int source, const GrainProgram& next) noexcept
{
    if (source < 0 || source >= maxSources)
        return;
    const GrainProgram& old = streams[static_cast<std::size_t> (source)].program;
    const double lag = streams[static_cast<std::size_t> (source)].lag;
    const double t = static_cast<double> (now) / sampleRate - (lag != 0.0 ? lag / sampleRate : 0.0);
    const double scale = std::isfinite (next.speedScale) ? std::max (0.0, next.speedScale) : old.speedScale;
    GrainProgram p = next;
    p.offsetSec = old.offsetSec + settings.speed * (old.speedScale - scale) * t;  // where it reads now stays
    setProgram (source, p);
}

double GrainEngine::playheadSecond (int source, double outputSecond) const noexcept
{
    const Stream& stream = streams[static_cast<std::size_t> (source)];
    const GrainProgram& p = stream.program;
    const double t = stream.lag != 0.0 ? outputSecond - stream.lag / sampleRate : outputSecond;  // (stage 5d: a late source)
    return settings.startSec + p.offsetSec + settings.speed * p.speedScale * t;
}

double GrainEngine::playheadNow (int source) const noexcept
{
    if (numSources <= 0)
        return settings.startSec;
    return playheadSecond (std::clamp (source, 0, numSources - 1), static_cast<double> (now) / sampleRate);
}

double GrainEngine::sprayOf (int source) const noexcept
{
    if (numSources <= 0)
        return 0.0;
    return std::max (0.0, settings.spraySec) * streams[static_cast<std::size_t> (std::clamp (source, 0, numSources - 1))].program.sprayScale;
}

double GrainEngine::sourceSpeed (int source) const noexcept
{
    source = std::clamp (source, 0, maxSources - 1);
    return settings.speed * streams[static_cast<std::size_t> (source)].program.speedScale;
}

double GrainEngine::latestSourceSecond (int source, double aheadSeconds) const noexcept
{
    source = std::clamp (source, 0, maxSources - 1);
    const GrainProgram& p = streams[static_cast<std::size_t> (source)].program;
    const double speed = settings.speed * p.speedScale;
    const double t = static_cast<double> (now) / sampleRate;
    const double playhead = std::max (playheadSecond (source, t + aheadSeconds), playheadSecond (source, t - prerollSamples / sampleRate));
    const double longest = lengthSeconds * (1.0 + settings.lengthJitter);
    // A grain at read ratio r starts (r - speed) x length / 2 before the playhead and reads r x
    // its length.
    double reach = longest - (1.0 - speed) * lengthSeconds / 2.0;
    if (settings.octaveProbability > 0.0f)
        reach = std::max ({ reach, 2.0 * longest - (2.0 - speed) * lengthSeconds / 2.0, 0.5 * longest - (0.5 - speed) * lengthSeconds / 2.0 });
    if (streams[static_cast<std::size_t> (source)].motion.doppler)
        reach += dopplerReachSeconds();
    return playhead + settings.spraySec * p.sprayScale + reach;
}

double GrainEngine::earliestSourceSecond (int source) const noexcept
{
    source = std::clamp (source, 0, maxSources - 1);
    const GrainProgram& p = streams[static_cast<std::size_t> (source)].program;
    const double speed = settings.speed * p.speedScale;
    const double t = static_cast<double> (now) / sampleRate;
    const double playhead = std::min (playheadSecond (source, t), playheadSecond (source, t - prerollSamples / sampleRate));
    const double ratio = settings.octaveProbability > 0.0f ? 2.0 : 1.0;
    const double doppler = streams[static_cast<std::size_t> (source)].motion.doppler ? dopplerReachSeconds() : 0.0;
    // (2026-11-09: a zipped grain reads back into what its source has played since; not counted here,
    // so a note's streams start where they did and its first moments' zips, swept up, play unswept)
    return playhead - std::max (0.0, ratio - speed) * lengthSeconds / 2.0 - settings.spraySec * p.sprayScale - doppler;
}

float GrainEngine::envelopeAt (GrainEnvelope shape, float u, float peak) noexcept
{
    // (as the renders warp the table: `peak` of the grain spent on its first half)
    const float p = std::clamp (std::isfinite (peak) ? peak : 0.5f, 0.05f, 0.95f), x = std::clamp (std::isfinite (u) ? u : 0.0f, 0.0f, 1.0f);
    const float w = x < p ? x * 0.5f / p : 0.5f + (x - p) * 0.5f / (1.0f - p);
    const auto s = static_cast<int> (shape) > static_cast<int> (GrainEnvelope::reversed) ? GrainEnvelope::smooth : shape;
    return static_cast<float> (envelopeValue (s, static_cast<double> (w)));
}

float GrainEngine::skewedGain (float peak) const noexcept
{
    // The warp spends `peak` of the grain on the table's first half: its mean power is
    // peak x P1 + (1 - peak) x P2; give it the smooth shape's.
    const auto s = static_cast<std::size_t> (settings.envelope);
    const float power = peak * firstHalfPower[s] + (1.0f - peak) * secondHalfPower[s];
    return std::sqrt (referencePower / std::max (power, 1e-12f));
}

void GrainEngine::spawn (int source, const GrainSource& src, std::int64_t onset) noexcept
{
    // Draw everything first, so a skipped grain does not change the ones after it.
    std::uint64_t& rng = streams[static_cast<std::size_t> (source)].rng;
    double length = std::max (2.0, std::round (lengthSeconds * sampleRate * (1.0 + uniform (rng, -settings.lengthJitter, settings.lengthJitter))));
    const bool octave = uniform (rng, 0.0, 1.0) < settings.octaveProbability;
    const double octaveRatio = octave ? (uniform (rng, 0.0, 1.0) < 0.5 ? 2.0 : 0.5) : 1.0;
    const double ratio = settings.pitchRatio == 1.0f ? octaveRatio : octaveRatio * settings.pitchRatio;
    const bool backwards = uniform (rng, 0.0, 1.0) < settings.reverseProbability;
    const double spray = uniform (rng, -1.0, 1.0);
    const double volumeDb = uniform (rng, -settings.volumeRandomDb, settings.volumeRandomDb);
    const double balance = uniform (rng, -settings.balanceRandom, settings.balanceRandom);
    const double skew = std::clamp (settings.skew + uniform (rng, -settings.skewRandom, settings.skewRandom), -1.0, 1.0);
    const GrainProgram& program = streams[static_cast<std::size_t> (source)].program;
    const bool kept = program.keep >= 1.0f || uniform (rng, 0.0, 1.0) < program.keep;  // (no draw at 1)
    // Its place: draws only to pick among clouds and for a cloud that spreads.
    const GrainPlace* place = &streams[static_cast<std::size_t> (source)].place;
    int cloud = -1;
    if (numChoices > 0)
    {
        int c = 0;
        if (numChoices > 1)
        {
            const double u = uniform (rng, 0.0, 1.0);
            while (c + 1 < numChoices && u >= choiceUpTo[static_cast<std::size_t> (c)])
                ++c;
        }
        place = &choices[static_cast<std::size_t> (c)];
        cloud = c;
    }
    float px = place->x, pz = place->z;
    if (place->spread > 0.0f)
    {
        const double u = uniform (rng, 0.0, 1.0), v = uniform (rng, 0.0, 1.0);
        placement::point (*place, u, v, px, pz);
    }
    // (2026-11-09) Its glitches (Glitch.h): three draws for each that is on, none otherwise.
    const GrainGlitch& glitch = streams[static_cast<std::size_t> (source)].glitch;
    bool ratcheted = false, crushed = false, zipped = false;
    int repeats = 1;
    double repeatHop = 0.0, hold = 0.0, levels = 0.0, sweep = 0.0;
    if (glitch.ratchet > 0.0f)
    {
        const double u = uniform (rng, 0.0, 1.0), n = uniform (rng, 0.0, 1.0), note = uniform (rng, 0.0, 1.0);
        ratcheted = u < glitch.ratchet;
        constexpr int more = glitch::ratchetMost - glitch::ratchetFewest;
        repeats = glitch::ratchetFewest + std::min (static_cast<int> (n * (more + 1)), more);
        repeatHop = std::max (2.0, std::round ((note < 0.6 ? 0.125 : 0.0625) * beatSamples));  // (1/32 or 1/64 notes)
    }
    if (glitch.crush > 0.0f)
    {
        const double u = uniform (rng, 0.0, 1.0), h = uniform (rng, 0.0, 1.0), b = uniform (rng, 0.0, 1.0);
        crushed = u < glitch.crush;
        const double fewest = std::log (glitch::crushFewestSamples), most = std::log (glitch::crushMostSamples);
        hold = std::exp (fewest + h * (most - fewest)) * sampleRate / 44100.0;  // (the prototype's, at 44.1 kHz)
        levels = std::exp2 (glitch::crushFewestBits + b * (glitch::crushMostBits - glitch::crushFewestBits) - 1.0);
        if (glitch.crushInKey)
        {
            // (2026-11-23: in chord, the period one of the chord's notes, as it falls)
            double hz = noteHz;
            if (glitch.crushInChord && chordCount > 0)
                hz *= chordRatios[static_cast<std::size_t> (std::min (static_cast<int> (uniform (rng, 0.0, 1.0) * chordCount), chordCount - 1))];
            const double period = sampleRate / hz;
            hold = period / std::max (1.0, std::round (period / hold));
            levels = std::exp2 (6.0 + 4.0 * b - 1.0);
        }
    }
    bool jumped = false;
    double jumpShare = 0.0, jumpPan = 0.0;
    if (glitch.jump > 0.0f)
    {
        const double u = uniform (rng, 0.0, 1.0), back = uniform (rng, 0.0, 1.0), pan = uniform (rng, -1.0, 1.0);
        jumped = u < glitch.jump && src.linearLength <= 0;  // (not the attacks' plain buffers)
        jumpShare = back;
        jumpPan = pan;
    }
    if (glitch.zip > 0.0f)
    {
        const double u = uniform (rng, 0.0, 1.0), d = uniform (rng, 0.0, 1.0), a = uniform (rng, 0.0, 1.0);
        zipped = u < glitch.zip && ! ratcheted && src.linearLength <= 0;  // (not the attacks' plain buffers yet)
        sweep = (d < 0.5 ? 1.0 : -1.0) * (glitch::zipLeastSemitones + a * (glitch::zipMostSemitones - glitch::zipLeastSemitones));
        if (glitch.zipInKey)  // (a run of scale steps: how many; the sign its way)
            sweep = (d < 0.5 ? 1.0 : -1.0)
                  * (glitch::runFewestSteps + std::min (static_cast<int> (a * (glitch::runMostSteps - glitch::runFewestSteps + 1)), glitch::runMostSteps - glitch::runFewestSteps));
    }
    if ((ratcheted || zipped) && numActive * 4 >= grains.size() * 3)
        ratcheted = zipped = false;  // (the pool nearly full: their long lives would fill it)
    // How long it sounds: a ratchet's piece (no longer than the grain, 60 ms, 90 % of the step) and
    // its repeats (within 0.6 s); a zipped grain 0.12 .. 0.3 s.
    double sounds = length, life = length;
    if (ratcheted)
    {
        sounds = std::max (2.0, std::min ({ length, std::round (glitch::ratchetPieceSec * sampleRate), std::floor (0.9 * repeatHop) }));
        const double longest = glitch::ratchetLongestSec * sampleRate;
        repeats = std::max (glitch::ratchetFewest, std::min (repeats, 1 + static_cast<int> ((longest - sounds) / repeatHop)));
        life = (repeats - 1) * repeatHop + sounds;
    }
    else if (zipped)
        life = sounds = std::clamp (length, std::round (glitch::zipShortestSec * sampleRate), std::round (glitch::zipLongestSec * sampleRate));
    // (stage 5b: a moving cloud's grains are placed even in the centre)
    const GrainMotion& motion = cloud >= 0 ? choiceMotions[static_cast<std::size_t> (cloud)] : streams[static_cast<std::size_t> (source)].motion;
    // (stage 5e) the well's pull by where it is born: a pulled grain moves as it sounds
    const float pull = src.linearLength <= 0 ? placement::wellPull (gravity, px, pz) : 0.0f;
    // (stage 5e) its shares for the room's objects where it is born (a moving one's follow it)
    float sendNow[room::numSends] {};
    float dryNow = 1.0f;
    const unsigned sendMask = roomOn && src.linearLength <= 0 ? room::sendsAt (room, px, pz, sendNow, dryNow) : 0u;
    // (2026-11-09) The black hole and the fall: a pulled grain lives longer (not a ratchet's nor a
    // zipped one), its own window, as much energy as the grain it was; its read ends where an
    // untouched one's would (it reads slower: from further back).
    const bool deep = pull > 0.0f && gravity.mode != WellMode::sink && ! ratcheted && ! zipped;
    const bool falling = deep && gravity.mode == WellMode::fall;
    const double thinning = pull > 0.0f && gravity.mode != WellMode::sink ? uniform (rng, 0.0, 1.0) : 0.0;  // (a stretched grain kept once in as many times as it is longer; drawn for every pulled grain)
    bool stretched = false;
    if (deep)
    {
        const double longest = (falling ? placement::fallLongestSec : placement::holeLongestSec) * sampleRate;
        const double longer = std::min (longest, std::round (length * (1.0 + (falling ? 3.5 : 3.0) * pull)));
        if (longer > length)
        {
            sounds = life = longer;
            stretched = true;
        }
    }
    const bool moving = motion.on() || pull > 0.0f;
    const bool placed = ! place->centred() || moving || sendMask != 0u;
    // Heard this much later (by its cloud's centre, or the clouds' mean depth), reading what it
    // would have on time.
    const float lateDepth = numChoices > 0 ? choiceDepth : place->z;
    const double late = lateDepth > 0.0f ? std::round (placement::delaySeconds (lateDepth) * sampleRate) : 0.0;
    if (kept && numActive >= grains.size() && (src.ring[0] != nullptr || src.ring16[0] != nullptr))
        ++dropped;  // (2026-11-09: no room in the pool)
    if (! kept || numActive >= grains.size() || (src.ring[0] == nullptr && src.ring16[0] == nullptr))
        return;
    // (2026-11-18) The work ceiling: kept by the settings' chance (a draw of its source's own, only
    // while there is one), louder by as much in power; none past the hard limit.
    double thinGain = 1.0;
    if (keepNow < 1.0)
    {
        if (uniform (streams[static_cast<std::size_t> (source)].thinRng, 0.0, 1.0) >= keepNow)
        {
            ++worked.thinned;
            return;
        }
        thinGain = 1.0 / std::sqrt (keepNow);
    }
    if (ceiling > 0.0 && gateWork >= limit)
    {
        ++worked.gated;
        return;
    }

    const double speed = settings.speed * program.speedScale;
    // The grain reads [start, start + length x ratio] while it sounds over [onset, onset +
    // length]: start (ratio - speed) x half a grain before the playhead so the playhead marks
    // its content centre (prototype _scan_range, there with ratio 1).
    // In samples, the part that moves with the onset kept apart: whole-sample grains at speed 1
    // then all read in line (through seconds, or one sum of the parts, rounding put a share of
    // them a sample early, and grains reading the same source no longer added up coherently).
    // (stage 5d: a late source reads where its playhead was its lag ago)
    const double lag = streams[static_cast<std::size_t> (source)].lag;
    const double unjumped = ((settings.startSec + program.offsetSec) * sampleRate - (lag != 0.0 ? speed * lag : 0.0) - (ratio - speed) * lengthSeconds * sampleRate / 2.0
                              + spray * settings.spraySec * program.sprayScale * sampleRate) * src.rate + src.origin;
    const double movingPart = speed * static_cast<double> (onset) * src.rate;
    // (2026-11-09) A jumped grain reads up to 1.5 s back: within what the note has played (from where
    // its grains read as it began) and what its rings keep more.
    double jumpBack = 0.0;
    if (jumped)
    {
        const double readsFrom = (unjumped + movingPart - src.origin) / src.rate / sampleRate;
        const double most = std::min ({ glitch::jumpMostSec, readsFrom - streams[static_cast<std::size_t> (source)].begin, streams[static_cast<std::size_t> (source)].jumpRoom });
        jumpBack = std::floor (std::max (0.0, most) * jumpShare * sampleRate) * src.rate;
        jumped = jumpBack > 0.0;  // (nowhere to go: as it was, its balance too)
    }
    const double fixedPart = jumped ? unjumped - jumpBack : unjumped;
    const double step = ratio * src.rate;
    double span = (length - 1.0) * step;
    double position = fixedPart + movingPart;
    bool moved = false;
    double lowestRead = -1e300;  // (2026-11-09: a zipped grain reads back no further than this)
    double lowestLong = -1e300;  // (... and a stretched one, for its longer life)
    // (stage 5d: a Doppler grain may read up to the room's delay either way of its course)
    const bool doppler = moving && motion.doppler;
    const double reach = doppler ? std::ceil (placement::maxDelaySec * sampleRate * std::abs (step)) + 1.0 : 0.0;
    if (src.linearLength <= 0)
    {
        // Inside the valid range, with one sample before and two after for the interpolation,
        // and clear of where the valid range's start will be by the time the grain ends.
        const std::int64_t wrap = src.wrapFrom == GrainSource::unknown ? src.validFrom : src.wrapFrom;
        double lowest = std::max (static_cast<double> (src.validFrom) + 1.0,
                                  static_cast<double> (wrap) + 1.0 + static_cast<double> (src.guard)
                                      + std::abs (speed) * (std::max (stretched ? length : life, length) + late) * src.rate);
        lowestLong = static_cast<double> (wrap) + 1.0 + static_cast<double> (src.guard) + std::abs (speed) * (life + late) * src.rate;
        double highest = static_cast<double> (src.readyEnd) - 3.0 - span;
        if (doppler)
        {
            lowest += reach;
            highest -= reach;
        }
        // (2026-11-12) Its source still catching up with a range that grew (src.behind): a grain that
        // would fit once it is all there is not left out, nor counted as displaced.
        const auto behind = static_cast<double> (std::max<std::int64_t> (0, src.behind));
        bool cut = false;
        if (highest < lowest)
        {
            // Cut to what the source holds so far: a plain grain (no glitch's, no well's longer
            // life), as long as fits between where it may read from and the source's end.
            double fitting = 0.0;
            if (behind > 0.0 && highest + behind >= lowest)
            {
                const double end = static_cast<double> (src.readyEnd) - 3.0 - reach;
                const double fromStart = 1.0 + (end - (static_cast<double> (src.validFrom) + 1.0 + reach)) / step;
                const double fromWrap = (end + step - (static_cast<double> (wrap) + 1.0 + static_cast<double> (src.guard) + std::abs (speed) * late * src.rate + reach))
                                      / (step + std::abs (speed) * src.rate);
                fitting = std::floor (std::min ({ length, fromStart, fromWrap }));
            }
            if (! (fitting >= shortestHeld))
            {
                ++displaced;
                return;
            }
            ++heldCount;
            cut = true;
            ratcheted = zipped = stretched = false;
            length = sounds = life = fitting;
            span = (length - 1.0) * step;
            lowest = std::max (static_cast<double> (src.validFrom) + 1.0,
                               static_cast<double> (wrap) + 1.0 + static_cast<double> (src.guard) + std::abs (speed) * (length + late) * src.rate)
                   + reach;
            lowestLong = static_cast<double> (wrap) + 1.0 + static_cast<double> (src.guard) + std::abs (speed) * (life + late) * src.rate;
            highest = std::max (lowest, static_cast<double> (src.readyEnd) - 3.0 - span - reach);  // (max: rounding)
        }
        if (position < lowest || position > highest)
        {
            if (! cut)  // (a cut one is counted already)
            {
                if (behind > 0.0 && position > highest && position <= highest + behind)
                    ++heldCount;
                else
                    ++displaced;
            }
            position = std::clamp (position, lowest, highest);
            moved = true;
        }
        lowestRead = lowest;
    }
    else if (! std::isfinite (position) || std::abs (position) > 1e15)
        return;  // far outside any buffer: silent
    if (step == 1.0)
    {
        // Whole samples (no interpolation needed): rounded down part by part.
        const double whole = std::floor (movingPart);
        position = moved ? std::floor (position) : std::floor (fixedPart + (movingPart - whole)) + whole;
    }
    // (2026-11-09) A zipped grain reads sounds x its sweep's integral, ending where it would have:
    // from further back (or, swept down, from later on); not where its source has nothing yet.
    double zipSpan = 0.0, zipStart = position;
    if (zipped)
    {
        const bool chordRun = glitch.zipInChord && chordCount > 0;
        const double* runRates = sweep > 0.0 ? (chordRun ? chordRiseRates.data() : riseRates.data()) : (chordRun ? chordFallRates.data() : fallRates.data());
        zipSpan = sounds * (glitch.zipInKey ? glitch::runRead (1.0, static_cast<int> (std::abs (sweep)), runRates)
                                            : glitch::zipIntegral (sweep, 1.0))
                * step;
        zipStart = position + span - zipSpan - 16.0 * step;
        if (zipStart < lowestRead)
        {
            zipped = false;
            sounds = life = length;
        }
    }
    // ... and a stretched grain in the well: from further back (or as long as it was, if not there yet)
    const double loop = placement::holeLoopSec * sampleRate;
    double deepStart = position;
    if (stretched)
    {
        const double deepReach = falling ? placement::fallRead (pull, sounds, sounds, fallRates.data()) : placement::holeReach (pull, sounds, loop);
        deepStart = position + span - deepReach * step - 16.0 * step;
        if (deepStart < std::max (lowestRead, lowestLong))
        {
            sounds = life = length;
            stretched = false;
            deepStart = position;
        }
    }
    // (as many grains sounding at once as before, as much energy: the CPU's, the texture's)
    if (stretched && thinning * sounds > length)
        return;
    const bool reverse = backwards && ! zipped && ! deep;  // (a zipped grain, a deep one, read forwards)
    // Crush keeps to its levels of the grain's own peak: probed over what it reads.
    float crushPeak = 0.0f;
    if (crushed)
    {
        const double width = zipped ? zipSpan : (sounds - 1.0) * step;
        const double from = zipped ? zipStart : deep ? deepStart : reverse ? position + span - width : position;
        constexpr int probes = 64;
        for (int i = 0; i <= probes; ++i)
        {
            const auto at = static_cast<std::int64_t> (std::floor (from + width * i / probes));
            if (src.linearLength > 0 && (at < 2 || at > src.linearLength - 12))
                continue;
            const auto k = static_cast<std::size_t> (at) & src.mask;
            for (int c = 0; c < 2; ++c)
            {
                const float v = src.ring16[c] != nullptr ? dsp::halfToFloat (src.ring16[c][k]) : src.ring[c] != nullptr ? src.ring[c][k] : 0.0f;
                crushPeak = std::max (crushPeak, std::abs (v));
            }
        }
    }

    Grain& g = grains[numActive++];
    g.onset = onset + static_cast<std::int64_t> (late);
    g.length = static_cast<int> (sounds);
    g.source = source;
    g.position = zipped ? zipStart : deep ? deepStart : reverse ? position + span : position;
    g.step = reverse ? -step : step;
    // (2026-11-09) its glitches; a ratchet's piece and a zipped grain with their own windows, not
    // skewed (a zipped one as much energy as the grain it was: its own length's under Hann)
    g.life = static_cast<int> (life);
    g.repeats = static_cast<std::uint8_t> (ratcheted ? repeats : 1);
    g.repeatHop = ratcheted ? static_cast<int> (repeatHop) : 0;
    g.envelope = ratcheted ? static_cast<std::uint8_t> (ratchetEnvelope)
               : zipped    ? static_cast<std::uint8_t> (zipEnvelope)
               : deep      ? static_cast<std::uint8_t> (falling ? fallEnvelope : holeEnvelope)
                           : Grain::noEnvelope;
    g.wellMode = static_cast<std::uint8_t> (pull > 0.0f ? gravity.mode : WellMode::sink);
    stretchedCount += stretched ? 1 : 0;
    g.crushHold = crushed ? static_cast<float> (hold) : 0.0f;
    g.crushScale = crushed ? static_cast<float> (levels / std::max (static_cast<double> (crushPeak), 1e-9)) : 0.0f;
    g.zip = zipped ? static_cast<float> (sweep) : 0.0f;
    g.runSteps = static_cast<std::uint8_t> (zipped && glitch.zipInKey ? std::abs (sweep) : 0.0);
    g.runChord = g.runSteps > 0 && glitch.zipInChord && chordCount > 0;
    g.crushInKey = crushed && glitch.crushInKey;
    const bool ownEnvelope = g.envelope != Grain::noEnvelope;
    g.peak = ownEnvelope ? 0.5f : static_cast<float> (0.5 + 0.4 * skew);
    // (2026-11-25) a receding grain loudest early, an approaching one late: its going heard
    if (const float lean = motion.envelopePeak(); lean > 0.0f && ! ownEnvelope)
        g.peak = lean;
    double gain;
    if (! ownEnvelope)
        gain = baseGain * program.gain * skewedGain (g.peak) * std::pow (10.0, volumeDb / 20.0);
    else
    {
        gain = baseGain * program.gain * std::pow (10.0, volumeDb / 20.0);
        if (zipped)
            gain *= std::sqrt (static_cast<double> (referencePower) * length / (static_cast<double> (envelopePower[zipEnvelope]) * sounds));
        if (deep)  // (its energy the grain's; kept once in sounds / length: as much again times that)
            gain *= std::sqrt (static_cast<double> (referencePower) * length
                               / (static_cast<double> (envelopePower[falling ? fallEnvelope : holeEnvelope]) * sounds
                                  * (falling ? placement::fallPower (pull) : placement::holePower (pull))))
                  * (stretched ? std::sqrt (sounds / length) : 1.0);
    }
    gain *= thinGain;
    // (its work a sample of its life: by the way it is rendered; a ratchet's pieces over its life)
    const bool inSteps = moving || zipped, readBent = zipped || pull > 0.0f || (doppler && src.linearLength <= 0);
    g.work = static_cast<float> ((1.0 + (placed || inSteps ? matrixWork : 0.0) + (inSteps ? steppedWork : 0.0) + (readBent ? bentWork : 0.0)
                                  + (crushed ? crushedWork : 0.0))
                                 * (ratcheted ? repeats * sounds / std::max (1.0, life) : 1.0));
    workNow += g.work;
    if (const std::int64_t a = std::max (g.onset, now), b = std::min (g.onset + static_cast<std::int64_t> (g.life), chunkEnd); b > a && chunkEnd > now)
        gateWork += g.work * static_cast<double> (b - a) / static_cast<double> (chunkEnd - now);
    const double angle = ((jumped ? jumpPan : balance) + 1.0) * pi / 4.0;
    g.gainLeft = static_cast<float> (gain * std::cos (angle) * std::sqrt (2.0));
    g.gainRight = static_cast<float> (gain * std::sin (angle) * std::sqrt (2.0));
    g.placeX = placed ? static_cast<std::int16_t> (std::lround (px * 32767.0f)) : static_cast<std::int16_t> (0);
    g.placeZ = placed ? static_cast<std::int16_t> (std::lround (pz * 32767.0f)) : static_cast<std::int16_t> (-1);
    g.moving = moving;
    g.doppler = doppler && src.linearLength <= 0;
    g.well = pull;
    g.sends = static_cast<std::uint8_t> (sendMask);
    for (int k = 0; k < room::numSends; ++k)
        g.send[k] = sendNow[k];
    g.dry = dryNow;
    g.cloud = static_cast<std::int8_t> (cloud);
    if (moving)
    {
        g.offU = px - place->x;
        g.offW = pz - place->z;
        g.seed = placement::seedOf (static_cast<std::uint64_t> (source) + 1u, static_cast<std::uint64_t> (onset + (1ll << 40)));
    }
    darkOn = darkOn || (placed && (pz > 0.0f || moving));
    if (particleSink != nullptr)
    {
        Particle p;
        p.kind = particleKind;
        p.slot = particleSlot;
        p.layer = static_cast<std::int8_t> (particleLayer >= -1 ? particleLayer
                                            : particleLayers > 0 ? (source / particleBands) % particleLayers : source / particleBands);
        if (particleHz != nullptr)
        {
            const int band = source % particleBands;
            p.loHz = particleHz[2 * band];
            p.hiHz = particleHz[2 * band + 1];
        }
        p.sourceSec = static_cast<float> (((zipped ? zipStart : deep ? deepStart : position) - src.origin) / src.rate / sampleRate);  // its earliest read, backwards too
        p.spanSec = static_cast<float> ((zipped ? zipSpan : span) / src.rate / sampleRate);
        p.lengthSec = static_cast<float> (sounds / sampleRate);
        p.gain = static_cast<float> (gain);
        p.backwards = reverse;
        p.x = px;
        p.z = pz;
        particleSink->add (p);
    }
}

namespace
{
// Ring readers for the grains: float rings (hand-made sources) and half-precision ones (the
// layer streams). at: one sample; load8: eight in a row; gather8: eight anywhere.
struct FloatRing
{
    const float* data;
    float at (std::size_t i) const noexcept { return data[i]; }
#if GSS_HAVE_AVX2
    __m256 load8 (std::size_t i) const noexcept { return _mm256_loadu_ps (data + i); }
    __m256 gather8 (__m256i index) const noexcept { return _mm256_i32gather_ps (data, index, 4); }
    // The cubic interpolation's taps at a, b, c, d (masked positions).
    void taps (__m256i ia, __m256i ib, __m256i ic, __m256i id, __m256& a, __m256& b, __m256& c, __m256& d) const noexcept
    {
        a = gather8 (ia);
        b = gather8 (ib);
        c = gather8 (ic);
        d = gather8 (id);
    }
#endif
#if GSS_HAVE_SIMD4_OPS
    // (the same reads for the loop of two fours)
    dsp::simd4::f8 load8w (std::size_t i) const noexcept { return dsp::simd4::load8 (data + i); }
    dsp::simd4::f8 gather8w (dsp::simd4::i8 index) const noexcept { return dsp::simd4::gather (data, index); }
    void tapsw (dsp::simd4::i8 ia, dsp::simd4::i8 ib, dsp::simd4::i8 ic, dsp::simd4::i8 id, dsp::simd4::f8& a, dsp::simd4::f8& b, dsp::simd4::f8& c,
                dsp::simd4::f8& d) const noexcept
    {
        a = gather8w (ia);
        b = gather8w (ib);
        c = gather8w (ic);
        d = gather8w (id);
    }
#endif
};

struct HalfRing
{
    const dsp::half* data;
    float at (std::size_t i) const noexcept { return dsp::halfToFloat (data[i]); }
#if GSS_HAVE_AVX2
    __m256 load8 (std::size_t i) const noexcept { return _mm256_cvtph_ps (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (data + i))); }
    __m256 gather8 (__m256i index) const noexcept
    {
        // 32-bit gathers at two-byte steps: each lane gets its sample in the low half (and the
        // next sample, the ring's padding at its end, in the high half, dropped here).
        const __m256i words = _mm256_and_si256 (_mm256_i32gather_epi32 (reinterpret_cast<const int*> (data), index, 2),
                                                _mm256_set1_epi32 (0xffff));
        const __m256i packed = _mm256_packus_epi32 (words, words);  // per 128 bits: h0 h1 h2 h3 h0 h1 h2 h3
        return _mm256_cvtph_ps (_mm256_castsi256_si128 (_mm256_permute4x64_epi64 (packed, 0x08)));
    }
    // The samples at `index` and the next ones (the ring's end continues into its copy of the
    // start), from one 32-bit gather.
    void pair (__m256i index, __m256& first, __m256& second) const noexcept
    {
        const __m256i words = _mm256_i32gather_epi32 (reinterpret_cast<const int*> (data), index, 2);
        const __m256i low = _mm256_and_si256 (words, _mm256_set1_epi32 (0xffff)), high = _mm256_srli_epi32 (words, 16);
        // per 128 bits: l0 l1 l2 l3 h0 h1 h2 h3, then the 64-bit quarters ordered l(0..3) l(4..7) h(0..3) h(4..7)
        const __m256i ordered = _mm256_permute4x64_epi64 (_mm256_packus_epi32 (low, high), 0xd8);
        first = _mm256_cvtph_ps (_mm256_castsi256_si128 (ordered));
        second = _mm256_cvtph_ps (_mm256_extracti128_si256 (ordered, 1));
    }
    void taps (__m256i ia, __m256i, __m256i ic, __m256i, __m256& a, __m256& b, __m256& c, __m256& d) const noexcept
    {
        pair (ia, a, b);  // b follows a, d follows c
        pair (ic, c, d);
    }
#endif
#if GSS_HAVE_SIMD4_OPS
    dsp::simd4::f8 load8w (std::size_t i) const noexcept { return dsp::simd4::loadHalves8 (data + i); }
    dsp::simd4::f8 gather8w (dsp::simd4::i8 index) const noexcept { return dsp::simd4::gatherHalves (data, index); }
    void tapsw (dsp::simd4::i8 ia, dsp::simd4::i8, dsp::simd4::i8 ic, dsp::simd4::i8, dsp::simd4::f8& a, dsp::simd4::f8& b, dsp::simd4::f8& c,
                dsp::simd4::f8& d) const noexcept
    {
        dsp::simd4::gatherHalfPairs (data, ia, a, b);  // b follows a, d follows c (past the ring's end: its copy of the start)
        dsp::simd4::gatherHalfPairs (data, ic, c, d);
    }
#endif
};
} // namespace

void GrainEngine::renderGrain (const Grain& g, const GrainSource& src, float* outLeft, float* outRight,
                               std::int64_t from, std::int64_t to) noexcept
{
    if (src.linearLength > 0)
    {
        // A plain buffer: only the output samples whose reads lie in positions [2, length - 12]
        // (taps one before and two after, eight-wide reads seven after); the rest is silence.
        // (2026-11-09: a crushed grain reads up to its hold behind where it is: that much further in, either way)
        const double held = g.crushHold > 0.0f ? (std::ceil (static_cast<double> (g.crushHold)) + 1.0) * std::abs (g.step) : 0.0;
        const double lo = 2.0 + held, hi = static_cast<double> (src.linearLength) - 12.0 - held;  // (2: a sample to spare for rounding)
        if (hi < lo)
            return;
        const double a = (lo - g.position) / g.step, b = (hi - g.position) / g.step;  // output offsets at lo and hi
        const double first = std::ceil (std::min (a, b)), last = std::floor (std::max (a, b));
        from = std::max (from, g.onset + static_cast<std::int64_t> (std::max (first, -1e15)));
        to = std::min (to, g.onset + static_cast<std::int64_t> (std::min (last, 1e15)) + 1);
        if (from >= to)
            return;
    }
    // (stage 5d) A late source comes in at its lag, over entryFade samples: nothing before it (its
    // pre-roll's grains sound from there on, as every source's from a note's start).
    const auto entry = static_cast<std::int64_t> (streams[static_cast<std::size_t> (g.source)].entry);
    const auto entryFade = static_cast<std::int64_t> (std::max (1, sampleRate / 100));
    if (entry > 0)
    {
        from = std::max (from, entry);
        if (from >= to)
            return;
    }
    const auto fadeAt = [entry, entryFade] (std::int64_t t) {
        return entry > 0 ? static_cast<float> (std::clamp (static_cast<double> (t - entry) / static_cast<double> (entryFade), 0.0, 1.0)) : 1.0f;
    };
    const auto scaled = [] (PlacedGains p, float f) {
        p.ll *= f;
        p.lr *= f;
        p.rl *= f;
        p.rr *= f;
        p.dll *= f;
        p.dlr *= f;
        p.drl *= f;
        p.drr *= f;
        return p;
    };
    if (g.placeZ < 0 && g.zip == 0.0f)
    {
        if (entry > 0 && from < entry + entryFade)
        {
            // Its entry: the same gains as a matrix (left to left, right to right), faded in.
            const std::int64_t until = std::min (to, entry + entryFade);
            const PlacedGains same { g.gainLeft, 0.0f, 0.0f, g.gainRight, 0.0f, 0.0f, 0.0f, 0.0f, false };
            const PlacedGains a = scaled (same, fadeAt (from)), b = scaled (same, fadeAt (until));
            if (src.ring16[0] != nullptr)
                renderGrainFrom<true> (g, HalfRing { src.ring16[0] }, HalfRing { src.ring16[1] }, src.mask, outLeft, outRight, from, until, &a, &b);
            else
                renderGrainFrom<true> (g, FloatRing { src.ring[0] }, FloatRing { src.ring[1] }, src.mask, outLeft, outRight, from, until, &a, &b);
            from = until;
            if (from >= to)
                return;
        }
        if (src.ring16[0] != nullptr)
            renderGrainFrom<false> (g, HalfRing { src.ring16[0] }, HalfRing { src.ring16[1] }, src.mask, outLeft, outRight, from, to, nullptr);
        else
            renderGrainFrom<false> (g, FloatRing { src.ring[0] }, FloatRing { src.ring[1] }, src.mask, outLeft, outRight, from, to, nullptr);
        return;
    }
    // Placed: its point's matrix after its own balance (each output channel's gain), split
    // between the output and the dark path.
    const auto gainsOf = [&g] (const placement::Mix& m, float dry) {
        const float bright = (1.0f - m.dark) * dry, darkShare = m.dark * dry;  // (stage 5e: the glass's share taken out)
        PlacedGains gains;
        gains.ll = g.gainLeft * m.ll * bright;
        gains.lr = g.gainLeft * m.lr * bright;
        gains.rl = g.gainRight * m.rl * bright;
        gains.rr = g.gainRight * m.rr * bright;
        gains.dll = g.gainLeft * m.ll * darkShare;
        gains.dlr = g.gainLeft * m.lr * darkShare;
        gains.drl = g.gainRight * m.rl * darkShare;
        gains.drr = g.gainRight * m.rr * darkShare;
        gains.dark = m.dark > 0.0f;
        gains.sendMask = g.sends;  // (a moving grain's: where it is now, below)
        for (int k = 0; k < room::numSends; ++k)
            gains.send[k] = g.send[k];
        return gains;
    };
    const auto renderWithGrain = [&] (const Grain& grain, const PlacedGains& gains, std::int64_t a, std::int64_t b, const PlacedGains* rampTo = nullptr) {
        if (src.ring16[0] != nullptr)
            renderGrainFrom<true> (grain, HalfRing { src.ring16[0] }, HalfRing { src.ring16[1] }, src.mask, outLeft, outRight, a, b, &gains, rampTo);
        else
            renderGrainFrom<true> (grain, FloatRing { src.ring[0] }, FloatRing { src.ring[1] }, src.mask, outLeft, outRight, a, b, &gains, rampTo);
    };
    const auto renderWith = [&] (const PlacedGains& gains, std::int64_t a, std::int64_t b, const PlacedGains* rampTo = nullptr) {
        renderWithGrain (g, gains, a, b, rampTo);
    };
    if (! g.moving && g.zip == 0.0f)
    {
        const PlacedGains gains = gainsOf (placement::mixAt (static_cast<float> (g.placeX) / 32767.0f, static_cast<float> (g.placeZ) / 32767.0f), g.dry);
        if (entry > 0 && from < entry + entryFade)
        {
            const std::int64_t until = std::min (to, entry + entryFade);
            const PlacedGains b = scaled (gains, fadeAt (until));
            renderWith (scaled (gains, fadeAt (from)), from, until, &b);
            from = until;
            if (from >= to)
                return;
        }
        renderWith (gains, from, to);
        return;
    }
    // Moving (stage 5b): its point at every multiple of motionStep samples (whatever the block
    // size), its gains interpolated between them.
    const Stream& stream = streams[static_cast<std::size_t> (g.source)];
    const bool own = g.cloud < 0 || g.cloud >= numChoices;  // (its cloud: picked among several, or its source's)
    const GrainPlace& centre = own ? stream.place : choices[static_cast<std::size_t> (g.cloud)];
    const GrainMotion& motion = own ? stream.motion : choiceMotions[static_cast<std::size_t> (g.cloud)];
    const double sr = static_cast<double> (sampleRate), life = static_cast<double> (g.length) / sr;
    double depthAt = 0.0;  // (the depth's delay at the last gainsAt)
    // (2026-11-09) A zipped grain that does not move keeps its gains: as it was (unplaced), or its point's.
    PlacedGains still {};
    if (! g.moving)
        still = g.placeZ < 0 ? PlacedGains { g.gainLeft, 0.0f, 0.0f, g.gainRight, 0.0f, 0.0f, 0.0f, 0.0f, false }
                             : gainsOf (placement::mixAt (static_cast<float> (g.placeX) / 32767.0f, static_cast<float> (g.placeZ) / 32767.0f), g.dry);
    const auto gainsAt = [&] (std::int64_t at) {
        if (! g.moving)
            return still;
        float x = 0.0f, z = 0.0f, darken = 0.0f;
        placement::moveAt (centre, motion, static_cast<double> (at) / sr, static_cast<double> (at - g.onset) / sr, life, g.offU, g.offW, stream.bandPlace,
                           g.seed, x, z, darken);
        float fade = 1.0f;
        if (g.well > 0.0f)
        {
            // (stage 5e: pulled towards the well, fading; 2026-11-09: the black hole's fade and
            // flutter, the fall's fade)
            const double f = static_cast<double> (at - g.onset) / std::max (1, g.length);
            placement::wellPoint (gravity, g.well, f, x, z);
            const auto mode = static_cast<WellMode> (g.wellMode);
            fade = mode == WellMode::sink ? placement::wellFade (g.well, f)
                 : mode == WellMode::fall ? placement::fallFade (g.well, f)
                                          : placement::holeFade (g.well, f)
                                                * placement::holeFlutter (g.well, static_cast<double> (at - g.onset), g.length, placement::holeLoopSec * sr);
        }
        depthAt = placement::delaySeconds (z);
        placement::Mix m = placement::movedMix (x, z, darken);
        if (fade != 1.0f)
        {
            m.ll *= fade;
            m.lr *= fade;
            m.rl *= fade;
            m.rr *= fade;
        }
        // (stage 5e: its sends where it is now, and the glass's share out of it)
        float send[room::numSends] {};
        float dry = 1.0f;
        const unsigned mask = roomOn ? room::sendsAt (room, x, z, send, dry) : 0u;
        PlacedGains gains = gainsOf (m, dry);
        if (roomOn)
        {
            gains.sendMask = mask;
            for (int k = 0; k < room::numSends; ++k)
                gains.send[k] = send[k];
        }
        return gains;
    };
    // The Doppler shift (stage 5d): its read moved by -(delay now - delay at its birth), in ring
    // samples along its own course (its step), at the same points as its gains, straight between.
    double bornDelay = 0.0;
    if (g.doppler)
    {
        gainsAt (g.onset);
        bornDelay = depthAt;
    }
    const auto shiftAt = [&] (std::int64_t at) {
        double shift = g.doppler ? -placement::dopplerLag (depthAt, bornDelay, static_cast<double> (at - g.onset) / sr) * sr * g.step : 0.0;
        if (g.well > 0.0f && g.wellMode == static_cast<std::uint8_t> (WellMode::sink))  // (stage 5e: slowing as it is pulled in)
            shift -= placement::wellLag (g.well, static_cast<double> (at - g.onset) / std::max (1, g.length), g.length) * g.step;
        else if (g.well > 0.0f)  // (2026-11-09: diving, sticking; falling by steps)
        {
            const auto k = static_cast<double> (at - g.onset);
            const double read = g.wellMode == static_cast<std::uint8_t> (WellMode::fall)
                                  ? placement::fallRead (g.well, k, g.length, fallRates.data())
                                  : placement::holeRead (g.well, k, g.length, placement::holeLoopSec * sr);
            shift += (read - k) * g.step;
        }
        if (g.zip != 0.0f && g.runSteps == 0)  // (2026-11-09: sweeping)
            shift += glitch::zipExtra (g.zip, static_cast<double> (at - g.onset) / std::max (1, g.length), g.length) * g.step;
        else if (g.zip != 0.0f)  // (... running up or down the scale)
        {
            const double f = static_cast<double> (at - g.onset) / std::max (1, g.length);
            const double* rates = g.zip > 0.0f ? (g.runChord ? chordRiseRates.data() : riseRates.data()) : (g.runChord ? chordFallRates.data() : fallRates.data());
            shift += (glitch::runRead (f, g.runSteps, rates) - std::clamp (f, 0.0, 1.0)) * g.length * g.step;
        }
        return shift;
    };
    const auto lerp = [] (const PlacedGains& p, const PlacedGains& q, float u) {
        PlacedGains r;
        r.ll = p.ll + (q.ll - p.ll) * u;
        r.lr = p.lr + (q.lr - p.lr) * u;
        r.rl = p.rl + (q.rl - p.rl) * u;
        r.rr = p.rr + (q.rr - p.rr) * u;
        r.dll = p.dll + (q.dll - p.dll) * u;
        r.dlr = p.dlr + (q.dlr - p.dlr) * u;
        r.drl = p.drl + (q.drl - p.drl) * u;
        r.drr = p.drr + (q.drr - p.drr) * u;
        r.dark = p.dark || q.dark;
        r.sendMask = p.sendMask | q.sendMask;  // (stage 5e: its sends between its points too)
        for (int k = 0; k < room::numSends; ++k)
            r.send[k] = p.send[k] + (q.send[k] - p.send[k]) * u;
        return r;
    };
    std::int64_t s0 = (from / motionStep) * motionStep;
    PlacedGains at0 = gainsAt (s0);
    double shift0 = shiftAt (s0);
    for (std::int64_t a = from; a < to;)
    {
        const std::int64_t s1 = s0 + motionStep, b = std::min (to, s1);
        const PlacedGains at1 = gainsAt (s1);
        const double shift1 = shiftAt (s1);
        PlacedGains ga = lerp (at0, at1, static_cast<float> (a - s0) / motionStep), gb = lerp (at0, at1, static_cast<float> (b - s0) / motionStep);
        if (entry > 0 && a < entry + entryFade)
        {
            ga = scaled (ga, fadeAt (a));
            gb = scaled (gb, fadeAt (b));
        }
        worked.stepped += b - a;
        if (g.doppler || g.well > 0.0f || g.zip != 0.0f)
        {
            worked.bent += b - a;
            // Its read over [s0, s1) moved by shift0 .. shift1: the same grain a little faster or
            // slower there (position at output t = position + (t - onset) x step + the shift).
            Grain bent = g;
            const double delta = (shift1 - shift0) / motionStep;
            bent.step = g.step + delta;
            bent.position = g.position + shift0 - static_cast<double> (s0 - g.onset) * delta;
            renderWithGrain (bent, ga, a, b, &gb);
        }
        else
            renderWith (ga, a, b, &gb);
        a = b;
        s0 = s1;
        at0 = at1;
        shift0 = shift1;
    }
}

template <bool placed, typename Ring>
void GrainEngine::renderGrainFrom (const Grain& g, const Ring& ringL, const Ring& ringR, std::size_t mask, float* outLeft,
                                   float* outRight, std::int64_t from, std::int64_t to, const PlacedGains* gains, const PlacedGains* rampTo) noexcept
{
    // (rampTo: the gains going from `gains` at `from` to these at `to`, eight samples at a time)
    const float rampScale = rampTo != nullptr && to > from ? 1.0f / static_cast<float> (to - from) : 0.0f;
    float* const darkLeft = darkPath[0].data();
    float* const darkRight = darkPath[1].data();
    // (stage 5e) the sends: their mask over the span, their gains ramped as the place's
    const unsigned sends = placed ? (gains->sendMask | (rampTo != nullptr ? rampTo->sendMask : 0u)) : 0u;
    const float* table = envelopes[static_cast<std::size_t> (g.envelope != Grain::noEnvelope ? g.envelope : static_cast<std::uint8_t> (settings.envelope))].data();
    const bool crushed = g.crushHold > 0.0f;  // (2026-11-09: held and kept to levels; 2026-11-18: eight at a time, its reads one by one)
    if (to > from)  // (2026-11-18: the work, counted)
    {
        worked.samples += to - from;
        worked.crushed += crushed ? to - from : 0;
        worked.matrix += placed ? to - from : 0;
    }
    const float invLast = 1.0f / static_cast<float> (g.length - 1);
    const float peak = g.peak, toFirst = 0.5f / peak, toSecond = 0.5f / (1.0f - peak);
    const bool whole = std::abs (g.step) == 1.0 && g.position == std::floor (g.position) && ! g.crushInKey;
    std::int64_t t = from;
    // (2026-11-18, ARCHITECTURE 13.36) A crushed grain eight at a time too: its samples read one by one
    // as the per-sample loop below reads them (the same read, at the same held instant, kept to
    // the same levels), but only once a hold; its envelope and its gains as any grain's.
    // crushedRead: the sample held at output offset k. crushedEight: those of k0 .. k0 + 7, a read
    // where the hold changes (the offset it changes at next worked out from the same divisions).
    [[maybe_unused]] const auto crushedRead = [&] (std::int64_t k, float& l, float& r) {
        const double hold = g.crushHold;
        const double held = g.crushInKey ? std::floor (static_cast<double> (k) / hold) * hold : std::floor (std::floor (static_cast<double> (k) / hold) * hold);
        const double position = g.position + held * g.step;
        if (whole)
        {
            const auto at = static_cast<std::size_t> (static_cast<std::int64_t> (position)) & mask;
            l = ringL.at (at);
            r = ringR.at (at);
        }
        else
        {
            const double base = std::floor (position);
            const auto frac = static_cast<float> (position - base);
            const auto i0 = static_cast<std::int64_t> (base);
            const std::size_t a = static_cast<std::size_t> (i0 - 1) & mask, b = static_cast<std::size_t> (i0) & mask;
            const std::size_t c = static_cast<std::size_t> (i0 + 1) & mask, d = static_cast<std::size_t> (i0 + 2) & mask;
            l = cubic (ringL.at (a), ringL.at (b), ringL.at (c), ringL.at (d), frac);
            r = cubic (ringR.at (a), ringR.at (b), ringR.at (c), ringR.at (d), frac);
        }
        l = std::round (l * g.crushScale) / g.crushScale;
        r = std::round (r * g.crushScale) / g.crushScale;
    };
    std::int64_t crushNext = INT64_MIN;  // (the output offset the hold changes at next)
    float crushL = 0.0f, crushR = 0.0f;
    [[maybe_unused]] const auto crushedEight = [&] (std::int64_t k0, float* l8, float* r8) {
        const double hold = g.crushHold;
        for (int j = 0; j < 8; ++j)
        {
            const std::int64_t k = k0 + j;
            if (k >= crushNext)
            {
                crushedRead (k, crushL, crushR);
                const double m = std::floor (static_cast<double> (k) / hold);
                std::int64_t next = std::max (k + 1, static_cast<std::int64_t> (std::ceil ((m + 1.0) * hold)));
                while (std::floor (static_cast<double> (next) / hold) <= m)
                    ++next;
                while (next - 1 > k && std::floor (static_cast<double> (next - 1) / hold) > m)
                    --next;
                crushNext = next;
            }
            l8[j] = crushL;
            r8[j] = crushR;
        }
    };
#if GSS_HAVE_AVX2
    // Eight output samples at a time: the envelope from the table (gathered), the source by
    // contiguous loads (whole samples, forwards, not across the ring's end) or gathered taps
    // for the cubic interpolation. (Tests can switch to the per-sample loop below only.)
    if (! scalarOnly && ! foursOnly)
    {
        const __m256 lane = _mm256_setr_ps (0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f);
        const __m256 invLast8 = _mm256_set1_ps (invLast), peak8 = _mm256_set1_ps (peak);
        const __m256 toFirst8 = _mm256_set1_ps (toFirst), toSecond8 = _mm256_set1_ps (toSecond);
        const __m256 half8 = _mm256_set1_ps (0.5f), one8 = _mm256_set1_ps (1.0f), points8 = _mm256_set1_ps (static_cast<float> (envelopePoints));
        const __m256i lastIndex = _mm256_set1_epi32 (envelopePoints - 1), mask8 = _mm256_set1_epi32 (static_cast<int> (mask));
        const __m256 gainL = _mm256_set1_ps (g.gainLeft), gainR = _mm256_set1_ps (g.gainRight);
        const __m256 stepLanes = _mm256_mul_ps (lane, _mm256_set1_ps (static_cast<float> (g.step)));
        const __m256 two = _mm256_set1_ps (2.0f), three = _mm256_set1_ps (3.0f), four = _mm256_set1_ps (4.0f), five = _mm256_set1_ps (5.0f);
        __m256 ll8 = _mm256_set1_ps (placed ? gains->ll : 0.0f), lr8 = _mm256_set1_ps (placed ? gains->lr : 0.0f);
        __m256 rl8 = _mm256_set1_ps (placed ? gains->rl : 0.0f), rr8 = _mm256_set1_ps (placed ? gains->rr : 0.0f);
        __m256 dll8 = _mm256_set1_ps (placed ? gains->dll : 0.0f), dlr8 = _mm256_set1_ps (placed ? gains->dlr : 0.0f);
        __m256 drl8 = _mm256_set1_ps (placed ? gains->drl : 0.0f), drr8 = _mm256_set1_ps (placed ? gains->drr : 0.0f);
        const bool toDark = placed && (gains->dark || (rampTo != nullptr && rampTo->dark));
        for (; t + 8 <= to; t += 8)
        {
            if constexpr (placed)
                if (rampTo != nullptr)
                {
                    const float u = (static_cast<float> (t - from) + 3.5f) * rampScale;
                    ll8 = _mm256_set1_ps (gains->ll + (rampTo->ll - gains->ll) * u);
                    lr8 = _mm256_set1_ps (gains->lr + (rampTo->lr - gains->lr) * u);
                    rl8 = _mm256_set1_ps (gains->rl + (rampTo->rl - gains->rl) * u);
                    rr8 = _mm256_set1_ps (gains->rr + (rampTo->rr - gains->rr) * u);
                    dll8 = _mm256_set1_ps (gains->dll + (rampTo->dll - gains->dll) * u);
                    dlr8 = _mm256_set1_ps (gains->dlr + (rampTo->dlr - gains->dlr) * u);
                    drl8 = _mm256_set1_ps (gains->drl + (rampTo->drl - gains->drl) * u);
                    drr8 = _mm256_set1_ps (gains->drr + (rampTo->drr - gains->drr) * u);
                }
            const std::int64_t k0 = t - g.onset;
            const __m256 u = _mm256_mul_ps (_mm256_add_ps (_mm256_set1_ps (static_cast<float> (k0)), lane), invLast8);
            const __m256 w = _mm256_blendv_ps (_mm256_add_ps (half8, _mm256_mul_ps (_mm256_sub_ps (u, peak8), toSecond8)),
                                               _mm256_mul_ps (u, toFirst8), _mm256_cmp_ps (u, peak8, _CMP_LT_OQ));
            const __m256 x = _mm256_mul_ps (_mm256_min_ps (w, one8), points8);
            const __m256i i = _mm256_min_epi32 (_mm256_cvttps_epi32 (x), lastIndex);
            const __m256 e0 = _mm256_i32gather_ps (table, i, 4), e1 = _mm256_i32gather_ps (table, _mm256_add_epi32 (i, _mm256_set1_epi32 (1)), 4);
            const __m256 env = _mm256_fmadd_ps (_mm256_sub_ps (x, _mm256_cvtepi32_ps (i)), _mm256_sub_ps (e1, e0), e0);
            __m256 l, r;
            if (crushed)
            {
                float l8[8], r8[8];
                crushedEight (k0, l8, r8);
                l = _mm256_loadu_ps (l8);
                r = _mm256_loadu_ps (r8);
            }
            else if (whole)
            {
                const auto p0 = static_cast<std::int64_t> (g.position) + k0 * static_cast<std::int64_t> (g.step);
                const auto start = static_cast<std::size_t> (p0) & mask;
                if (g.step > 0.0 && start + 8 <= mask + 1)
                {
                    l = ringL.load8 (start);
                    r = ringR.load8 (start);
                }
                else
                {
                    const __m256i at = _mm256_and_si256 (_mm256_add_epi32 (_mm256_set1_epi32 (static_cast<int> (start)), _mm256_cvtps_epi32 (stepLanes)), mask8);
                    l = ringL.gather8 (at);
                    r = ringR.gather8 (at);
                }
            }
            else
            {
                const double position = g.position + static_cast<double> (k0) * g.step;
                const double base = std::floor (position);
                const __m256 offset = _mm256_add_ps (_mm256_set1_ps (static_cast<float> (position - base)), stepLanes);
                const __m256 floorOffset = _mm256_floor_ps (offset);
                const __m256 frac = _mm256_sub_ps (offset, floorOffset);
                const __m256i b = _mm256_add_epi32 (_mm256_set1_epi32 (static_cast<int> (static_cast<std::size_t> (static_cast<std::int64_t> (base)) & mask)),
                                                    _mm256_cvtps_epi32 (floorOffset));
                const __m256i ia = _mm256_and_si256 (_mm256_sub_epi32 (b, _mm256_set1_epi32 (1)), mask8);
                const __m256i ib = _mm256_and_si256 (b, mask8);
                const __m256i ic = _mm256_and_si256 (_mm256_add_epi32 (b, _mm256_set1_epi32 (1)), mask8);
                const __m256i id = _mm256_and_si256 (_mm256_add_epi32 (b, _mm256_set1_epi32 (2)), mask8);
                // Catmull-Rom: b + t/2 (c - a + t (2a - 5b + 4c - d + t (3 (b - c) + d - a)))
                auto interpolate = [&] (const Ring& ring) {
                    __m256 a, bb, c, d;
                    ring.taps (ia, ib, ic, id, a, bb, c, d);
                    __m256 v = _mm256_add_ps (_mm256_mul_ps (three, _mm256_sub_ps (bb, c)), _mm256_sub_ps (d, a));
                    v = _mm256_fmadd_ps (frac, v, _mm256_sub_ps (_mm256_add_ps (_mm256_fmsub_ps (two, a, _mm256_mul_ps (five, bb)), _mm256_mul_ps (four, c)), d));
                    v = _mm256_fmadd_ps (frac, v, _mm256_sub_ps (c, a));
                    return _mm256_fmadd_ps (_mm256_mul_ps (half8, frac), v, bb);
                };
                l = interpolate (ringL);
                r = interpolate (ringR);
            }
            const auto o = static_cast<std::size_t> (t - now);
            if constexpr (! placed)
            {
                _mm256_storeu_ps (outLeft + o, _mm256_fmadd_ps (l, _mm256_mul_ps (env, gainL), _mm256_loadu_ps (outLeft + o)));
                _mm256_storeu_ps (outRight + o, _mm256_fmadd_ps (r, _mm256_mul_ps (env, gainR), _mm256_loadu_ps (outRight + o)));
            }
            else
            {
                const __m256 el = _mm256_mul_ps (env, l), er = _mm256_mul_ps (env, r);
                _mm256_storeu_ps (outLeft + o, _mm256_fmadd_ps (er, lr8, _mm256_fmadd_ps (el, ll8, _mm256_loadu_ps (outLeft + o))));
                _mm256_storeu_ps (outRight + o, _mm256_fmadd_ps (er, rr8, _mm256_fmadd_ps (el, rl8, _mm256_loadu_ps (outRight + o))));
                if (toDark)
                {
                    _mm256_storeu_ps (darkLeft + o, _mm256_fmadd_ps (er, dlr8, _mm256_fmadd_ps (el, dll8, _mm256_loadu_ps (darkLeft + o))));
                    _mm256_storeu_ps (darkRight + o, _mm256_fmadd_ps (er, drr8, _mm256_fmadd_ps (el, drl8, _mm256_loadu_ps (darkRight + o))));
                }
                if (sends != 0u)
                {
                    const __m256 cl = _mm256_fmadd_ps (er, _mm256_add_ps (lr8, dlr8), _mm256_mul_ps (el, _mm256_add_ps (ll8, dll8)));
                    const __m256 cr = _mm256_fmadd_ps (er, _mm256_add_ps (rr8, drr8), _mm256_mul_ps (el, _mm256_add_ps (rl8, drl8)));
                    const float u = rampTo != nullptr ? (static_cast<float> (t - from) + 3.5f) * rampScale : 0.0f;
                    for (int k = 0; k < room::numSends; ++k)
                        if ((sends >> k) & 1u)
                        {
                            const __m256 s8 = _mm256_set1_ps (rampTo != nullptr ? gains->send[k] + (rampTo->send[k] - gains->send[k]) * u : gains->send[k]);
                            float* sl = sendPath[k][0].data() + o;
                            float* sr = sendPath[k][1].data() + o;
                            _mm256_storeu_ps (sl, _mm256_fmadd_ps (cl, s8, _mm256_loadu_ps (sl)));
                            _mm256_storeu_ps (sr, _mm256_fmadd_ps (cr, s8, _mm256_loadu_ps (sr)));
                        }
                }
            }
        }
    }
#endif
#if GSS_HAVE_SIMD4_OPS
    // The same eight at a time as two fours (dsp/Simd4.h): what arm64 runs (it has no AVX2), and
    // on x86 what the tests hold against the loop above, bit for bit. Line for line the loop
    // above; change the two together.
    if (! scalarOnly && (foursOnly || ! GSS_HAVE_AVX2))
    {
        namespace s4 = dsp::simd4;
        using s4::f8;
        using s4::i8;
        const f8 lane = s4::lanes8();
        const f8 invLast8 = s4::set1x8 (invLast), peak8 = s4::set1x8 (peak);
        const f8 toFirst8 = s4::set1x8 (toFirst), toSecond8 = s4::set1x8 (toSecond);
        const f8 half8 = s4::set1x8 (0.5f), one8 = s4::set1x8 (1.0f), points8 = s4::set1x8 (static_cast<float> (envelopePoints));
        const i8 lastIndex = s4::iset1x8 (envelopePoints - 1), mask8 = s4::iset1x8 (static_cast<int> (mask));
        const f8 gainL = s4::set1x8 (g.gainLeft), gainR = s4::set1x8 (g.gainRight);
        const f8 stepLanes = s4::mul (lane, s4::set1x8 (static_cast<float> (g.step)));
        const f8 two = s4::set1x8 (2.0f), three = s4::set1x8 (3.0f), four = s4::set1x8 (4.0f), five = s4::set1x8 (5.0f);
        f8 ll8 = s4::set1x8 (placed ? gains->ll : 0.0f), lr8 = s4::set1x8 (placed ? gains->lr : 0.0f);
        f8 rl8 = s4::set1x8 (placed ? gains->rl : 0.0f), rr8 = s4::set1x8 (placed ? gains->rr : 0.0f);
        f8 dll8 = s4::set1x8 (placed ? gains->dll : 0.0f), dlr8 = s4::set1x8 (placed ? gains->dlr : 0.0f);
        f8 drl8 = s4::set1x8 (placed ? gains->drl : 0.0f), drr8 = s4::set1x8 (placed ? gains->drr : 0.0f);
        const bool toDark = placed && (gains->dark || (rampTo != nullptr && rampTo->dark));
        for (; t + 8 <= to; t += 8)
        {
            if constexpr (placed)
                if (rampTo != nullptr)
                {
                    const float u = (static_cast<float> (t - from) + 3.5f) * rampScale;
                    ll8 = s4::set1x8 (gains->ll + (rampTo->ll - gains->ll) * u);
                    lr8 = s4::set1x8 (gains->lr + (rampTo->lr - gains->lr) * u);
                    rl8 = s4::set1x8 (gains->rl + (rampTo->rl - gains->rl) * u);
                    rr8 = s4::set1x8 (gains->rr + (rampTo->rr - gains->rr) * u);
                    dll8 = s4::set1x8 (gains->dll + (rampTo->dll - gains->dll) * u);
                    dlr8 = s4::set1x8 (gains->dlr + (rampTo->dlr - gains->dlr) * u);
                    drl8 = s4::set1x8 (gains->drl + (rampTo->drl - gains->drl) * u);
                    drr8 = s4::set1x8 (gains->drr + (rampTo->drr - gains->drr) * u);
                }
            const std::int64_t k0 = t - g.onset;
            const f8 u = s4::mul (s4::add (s4::set1x8 (static_cast<float> (k0)), lane), invLast8);
            const f8 w = s4::select (s4::less (u, peak8), s4::mul (u, toFirst8), s4::add (half8, s4::mul (s4::sub (u, peak8), toSecond8)));
            const f8 x = s4::mul (s4::min (w, one8), points8);
            const i8 i = s4::imin (s4::truncated (x), lastIndex);
            const f8 e0 = s4::gather (table, i), e1 = s4::gather (table, s4::iadd (i, s4::iset1x8 (1)));
            const f8 env = s4::madd (s4::sub (x, s4::toFloat (i)), s4::sub (e1, e0), e0);
            f8 l, r;
            if (crushed)
            {
                float l8[8], r8[8];
                crushedEight (k0, l8, r8);
                l = s4::load8 (l8);
                r = s4::load8 (r8);
            }
            else if (whole)
            {
                const auto p0 = static_cast<std::int64_t> (g.position) + k0 * static_cast<std::int64_t> (g.step);
                const auto start = static_cast<std::size_t> (p0) & mask;
                if (g.step > 0.0 && start + 8 <= mask + 1)
                {
                    l = ringL.load8w (start);
                    r = ringR.load8w (start);
                }
                else
                {
                    const i8 at = s4::iand (s4::iadd (s4::iset1x8 (static_cast<int> (start)), s4::rounded (stepLanes)), mask8);
                    l = ringL.gather8w (at);
                    r = ringR.gather8w (at);
                }
            }
            else
            {
                const double position = g.position + static_cast<double> (k0) * g.step;
                const double base = std::floor (position);
                const f8 offset = s4::add (s4::set1x8 (static_cast<float> (position - base)), stepLanes);
                const f8 floorOffset = s4::floor (offset);
                const f8 frac = s4::sub (offset, floorOffset);
                const i8 b = s4::iadd (s4::iset1x8 (static_cast<int> (static_cast<std::size_t> (static_cast<std::int64_t> (base)) & mask)),
                                       s4::rounded (floorOffset));
                const i8 ia = s4::iand (s4::isub (b, s4::iset1x8 (1)), mask8);
                const i8 ib = s4::iand (b, mask8);
                const i8 ic = s4::iand (s4::iadd (b, s4::iset1x8 (1)), mask8);
                const i8 id = s4::iand (s4::iadd (b, s4::iset1x8 (2)), mask8);
                // Catmull-Rom: b + t/2 (c - a + t (2a - 5b + 4c - d + t (3 (b - c) + d - a)))
                auto interpolate = [&] (const Ring& ring) {
                    f8 a, bb, c, d;
                    ring.tapsw (ia, ib, ic, id, a, bb, c, d);
                    f8 v = s4::add (s4::mul (three, s4::sub (bb, c)), s4::sub (d, a));
                    v = s4::madd (frac, v, s4::sub (s4::add (s4::msub (two, a, s4::mul (five, bb)), s4::mul (four, c)), d));
                    v = s4::madd (frac, v, s4::sub (c, a));
                    return s4::madd (s4::mul (half8, frac), v, bb);
                };
                l = interpolate (ringL);
                r = interpolate (ringR);
            }
            const auto o = static_cast<std::size_t> (t - now);
            if constexpr (! placed)
            {
                s4::store8 (outLeft + o, s4::madd (l, s4::mul (env, gainL), s4::load8 (outLeft + o)));
                s4::store8 (outRight + o, s4::madd (r, s4::mul (env, gainR), s4::load8 (outRight + o)));
            }
            else
            {
                const f8 el = s4::mul (env, l), er = s4::mul (env, r);
                s4::store8 (outLeft + o, s4::madd (er, lr8, s4::madd (el, ll8, s4::load8 (outLeft + o))));
                s4::store8 (outRight + o, s4::madd (er, rr8, s4::madd (el, rl8, s4::load8 (outRight + o))));
                if (toDark)
                {
                    s4::store8 (darkLeft + o, s4::madd (er, dlr8, s4::madd (el, dll8, s4::load8 (darkLeft + o))));
                    s4::store8 (darkRight + o, s4::madd (er, drr8, s4::madd (el, drl8, s4::load8 (darkRight + o))));
                }
                if (sends != 0u)
                {
                    const f8 cl = s4::madd (er, s4::add (lr8, dlr8), s4::mul (el, s4::add (ll8, dll8)));
                    const f8 cr = s4::madd (er, s4::add (rr8, drr8), s4::mul (el, s4::add (rl8, drl8)));
                    const float u = rampTo != nullptr ? (static_cast<float> (t - from) + 3.5f) * rampScale : 0.0f;
                    for (int k = 0; k < room::numSends; ++k)
                        if ((sends >> k) & 1u)
                        {
                            const f8 s8 = s4::set1x8 (rampTo != nullptr ? gains->send[k] + (rampTo->send[k] - gains->send[k]) * u : gains->send[k]);
                            float* sl = sendPath[k][0].data() + o;
                            float* sr = sendPath[k][1].data() + o;
                            s4::store8 (sl, s4::madd (cl, s8, s4::load8 (sl)));
                            s4::store8 (sr, s4::madd (cr, s8, s4::load8 (sr)));
                        }
                }
            }
        }
    }
#endif
    double heldAt = -1.0;  // (crush: the hold read last, its samples kept to their levels)
    float heldL = 0.0f, heldR = 0.0f;
    for (; t < to; ++t)
    {
        const auto k = static_cast<float> (t - g.onset);
        // Skew: the envelope's middle moves to `peak`.
        const float u = k * invLast;
        const float w = u < peak ? u * toFirst : 0.5f + (u - peak) * toSecond;
        const float x = std::min (w, 1.0f) * static_cast<float> (envelopePoints);
        const int i = std::min (static_cast<int> (x), envelopePoints - 1);
        const float env = table[i] + (x - static_cast<float> (i)) * (table[i + 1] - table[i]);
        double position = g.position + static_cast<double> (t - g.onset) * g.step;
        float l = 0.0f, r = 0.0f;
        bool fresh = true;
        if (crushed)  // (the read held at every hold samples' start: read then, kept until the next)
        {
            const double hold = g.crushHold;  // (in key: a fraction of samples, read at its exact instant)
            const double held = g.crushInKey ? std::floor (static_cast<double> (t - g.onset) / hold) * hold
                                             : std::floor (std::floor (static_cast<double> (t - g.onset) / hold) * hold);
            if (held == heldAt)
            {
                l = heldL;
                r = heldR;
                fresh = false;
            }
            else
            {
                heldAt = held;
                position = g.position + held * g.step;
            }
        }
        if (fresh && whole)
        {
            const auto at = static_cast<std::size_t> (static_cast<std::int64_t> (position)) & mask;
            l = ringL.at (at);
            r = ringR.at (at);
        }
        else if (fresh)
        {
            const double base = std::floor (position);
            const auto frac = static_cast<float> (position - base);
            const auto i0 = static_cast<std::int64_t> (base);
            const std::size_t a = static_cast<std::size_t> (i0 - 1) & mask, b = static_cast<std::size_t> (i0) & mask;
            const std::size_t c = static_cast<std::size_t> (i0 + 1) & mask, d = static_cast<std::size_t> (i0 + 2) & mask;
            l = cubic (ringL.at (a), ringL.at (b), ringL.at (c), ringL.at (d), frac);
            r = cubic (ringR.at (a), ringR.at (b), ringR.at (c), ringR.at (d), frac);
        }
        if (crushed && fresh)
        {
            l = heldL = std::round (l * g.crushScale) / g.crushScale;
            r = heldR = std::round (r * g.crushScale) / g.crushScale;
        }
        const auto o = static_cast<std::size_t> (t - now);
        if constexpr (! placed)
        {
            outLeft[o] += l * env * g.gainLeft;
            outRight[o] += r * env * g.gainRight;
        }
        else
        {
            const float el = env * l, er = env * r;
            PlacedGains now = *gains;
            if (rampTo != nullptr)
            {
                const float u = static_cast<float> (t - from) * rampScale;
                now.ll += (rampTo->ll - gains->ll) * u;
                now.lr += (rampTo->lr - gains->lr) * u;
                now.rl += (rampTo->rl - gains->rl) * u;
                now.rr += (rampTo->rr - gains->rr) * u;
                now.dll += (rampTo->dll - gains->dll) * u;
                now.dlr += (rampTo->dlr - gains->dlr) * u;
                now.drl += (rampTo->drl - gains->drl) * u;
                now.drr += (rampTo->drr - gains->drr) * u;
                now.dark = gains->dark || rampTo->dark;
            }
            outLeft[o] += el * now.ll + er * now.lr;
            outRight[o] += el * now.rl + er * now.rr;
            if (now.dark)
            {
                darkLeft[o] += el * now.dll + er * now.dlr;
                darkRight[o] += el * now.drl + er * now.drr;
            }
            if (sends != 0u)
            {
                const float cl = el * (now.ll + now.dll) + er * (now.lr + now.dlr), cr = el * (now.rl + now.drl) + er * (now.rr + now.drr);
                const float u = rampTo != nullptr ? static_cast<float> (t - from) * rampScale : 0.0f;
                for (int k = 0; k < room::numSends; ++k)
                    if ((sends >> k) & 1u)
                    {
                        const float s = rampTo != nullptr ? gains->send[k] + (rampTo->send[k] - gains->send[k]) * u : gains->send[k];
                        sendPath[k][0][o] += cl * s;
                        sendPath[k][1][o] += cr * s;
                    }
            }
        }
    }
}

void GrainEngine::renderRepeats (const Grain& g, const GrainSource& src, float* outLeft, float* outRight, std::int64_t end) noexcept
{
    // (2026-11-09) A ratcheted grain: its piece again every repeatHop, each 0.88 of the last, a
    // little left and right of its balance in turn.
    const double lean = (1.0 - glitch::ratchetBalance) * pi / 4.0;
    const auto wide = static_cast<float> (std::cos (lean) * std::sqrt (2.0)), narrow = static_cast<float> (std::sin (lean) * std::sqrt (2.0));
    float decay = 1.0f;
    for (int r = 0; r < g.repeats; ++r, decay *= static_cast<float> (glitch::ratchetDecay))
    {
        Grain piece = g;
        piece.onset = g.onset + static_cast<std::int64_t> (r) * g.repeatHop;
        piece.repeats = 1;
        piece.life = piece.length;
        const bool left = r % 2 == 0;
        piece.gainLeft = g.gainLeft * decay * (left ? wide : narrow);
        piece.gainRight = g.gainRight * decay * (left ? narrow : wide);
        const std::int64_t from = std::max (piece.onset, now), to = std::min (piece.onset + piece.length, end);
        if (from < to)
            renderGrain (piece, src, outLeft, outRight, from, to);
    }
}

void GrainEngine::render (const GrainSource* sources, float* outLeft, float* outRight, int count) noexcept
{
    if (! beginKnown)  // (2026-11-09: where each stream's grains read as the note began, set up)
    {
        for (int s = 0; s < numSources; ++s)
            streams[static_cast<std::size_t> (s)].begin = earliestSourceSecond (s);
        beginKnown = true;
    }
    // Grains are started in steps of at most spawnStep samples, so how many are alive at once
    // (and so the grain pool) does not depend on the caller's block size.
    for (int done = 0; done < count;)
    {
        const int chunk = std::min (spawnStep, count - done);
        renderChunk (sources, outLeft + done, outRight + done, chunk, done);
        done += chunk;
    }
}

void GrainEngine::renderChunk (const GrainSource* sources, float* outLeft, float* outRight, int count, int offset) noexcept
{
    const std::int64_t end = now + count;
    // (2026-11-18) the work ceiling: the chance a grain is kept, from the settings as they are now
    keepNow = 1.0;
    if (ceiling > 0.0)
        if (const double wanted = wantedWork(); wanted > ceiling)
            keepNow = ceiling / wanted;
    // ... and what the hard limit looks at: the work sounding over this chunk (each grain for the
    // share of the chunk it sounds; those begun in it are added as they begin)
    chunkEnd = end;
    gateWork = 0.0;
    if (ceiling > 0.0)
        for (std::size_t i = 0; i < numActive; ++i)
        {
            const Grain& g = grains[i];
            if (const std::int64_t from = std::max (g.onset, now), to = std::min (g.onset + static_cast<std::int64_t> (g.life), end); to > from)
                gateWork += g.work * static_cast<double> (to - from) / static_cast<double> (count);
        }
    for (int s = 0; s < numSources; ++s)
    {
        Stream& stream = streams[static_cast<std::size_t> (s)];
        while (stream.nextOnset < static_cast<double> (end))
        {
            // Onsets before `now` only come from the pre-roll: those grains are already
            // part-way through and sound from now on.
            spawn (s, sources[s], static_cast<std::int64_t> (std::floor (stream.nextOnset)));
            stream.nextOnset += nextGap (stream.rng);
        }
    }
    // The dark path: placed grains' shares, low-passed into the output (from the first grain that
    // went to it on; silence through the filter before that: the same whatever the block size).
    const bool dark = darkOn;
    if (dark)
        for (auto& path : darkPath)
            std::fill_n (path.data(), count, 0.0f);
    if (roomOn)  // (stage 5e)
        for (auto& send : sendPath)
            for (auto& path : send)
                std::fill_n (path.data(), count, 0.0f);
    for (std::size_t i = 0; i < numActive;)
    {
        const Grain& g = grains[i];
        if (g.repeats > 1)
            renderRepeats (g, sources[g.source], outLeft, outRight, end);
        else
        {
            const std::int64_t from = std::max (g.onset, now), to = std::min (g.onset + g.length, end);
            if (from < to)
                renderGrain (g, sources[g.source], outLeft, outRight, from, to);
        }
        if (g.onset + g.life <= end)
        {
            workNow -= g.work;
            grains[i] = grains[--numActive];  // finished: the last one takes its place
        }
        else
            ++i;
    }
    if (numActive == 0)
        workNow = 0.0;  // (nothing left of the sums' rounding)
    if (dark)
        for (int i = 0; i < count; ++i)
        {
            outLeft[i] += darkFilter.process (0, darkPath[0][static_cast<std::size_t> (i)]);
            outRight[i] += darkFilter.process (1, darkPath[1][static_cast<std::size_t> (i)]);
        }
    if (roomOn)
        for (int k = 0; k < room::numSends; ++k)
            for (int c = 0; c < 2; ++c)
                if (float* out = sendOut[2 * k + c]; out != nullptr)
                {
                    const float* path = sendPath[k][c].data();
                    for (int i = 0; i < count; ++i)
                        out[offset + i] += path[i];
                }
    now = end;
}

} // namespace gss
