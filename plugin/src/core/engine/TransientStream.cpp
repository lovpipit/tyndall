#include "core/engine/TransientStream.h"

#include "core/engine/GrainLevel.h"

#include <algorithm>
#include <cmath>

namespace gss
{
namespace
{
constexpr std::uint64_t seedMix = 0x7a3c5e1d2b4f6a8bull;

// The attacks' position spray: the voice's times (1 - protection) cubed, so the knob's middle
// still holds the attacks fairly tight (50 %: an eighth of the spray; 80 %: under 1 %). A plain
// 1 - protection left them as scattered as without protection from about 50 % down and put the
// whole knob's effect between 90 and 100 %. The ends are as before (100 %: no spray, 0 %: all).
// Under half a millisecond it is none (with any protection): so little scatter is not heard, but
// grains a fraction of a sample apart blur bright attacks through the interpolation (2.7 dB down
// at a few microseconds), which the level model does not count. The step there is small: at
// 0.6 ms the level is within 0.15 dB of no spray's (testTransientStream).
double attackSpraySec (double spraySec, float protect) noexcept
{
    if (! std::isfinite (spraySec))
        return 0.0;
    const double p = std::clamp (std::isfinite (protect) ? static_cast<double> (protect) : 1.0, 0.0, 1.0);
    const double spray = spraySec * (1.0 - p) * (1.0 - p) * (1.0 - p);
    return p > 0.0 && spray < 0.0005 ? 0.0 : spray;  // (at 0 % all of it, however little)
}

} // namespace

void TransientStream::prepare (const SlotAsset& asset)
{
    // One source; its pool (GrainEngine's least, 256 grains) holds 16 at a time even at the
    // shortest grains (7.5 ms on average: about 40 alive within one spawn step, about 140 when
    // placed far, heard 25 ms late).
    engine.prepare (asset.sampleRate, 1);
    prepareGrainPower (engine);
    bind (asset);
}

void TransientStream::bind (const SlotAsset& asset) noexcept
{
    source = GrainSource {};
    const std::size_t stride = asset.transientStride();
    if (asset.transient.size() == 2 * stride && stride <= GrainSource::linearMask)
    {
        for (int c = 0; c < 2; ++c)
            source.ring16[c] = asset.transient.data() + static_cast<std::size_t> (c) * stride;
        source.mask = GrainSource::linearMask;
        source.rate = 1.0;
        source.origin = SlotAsset::transientLead;
        source.linearLength = static_cast<std::int64_t> (stride);
    }
    spectrum = asset.transientSpectrum.empty() ? nullptr : asset.transientSpectrum.data();
    spectrumBins = static_cast<int> (asset.transientSpectrum.size());
    binHz = static_cast<double> (asset.sampleRate) / SlotAsset::transientSpectrumSize;
    levelGain = 1.0f;
}

double TransientStream::powerFactor (const GrainEngine& engine, const float* spectrum, int bins, double binHz) noexcept
{
    return grainPower (engine, spectrum, bins, binHz).factor();
}

void TransientStream::start (const GrainSettings& grains, float protect, int layers, std::uint64_t seed,
                             const GrainProgram* playhead, float grainKeep) noexcept
{
    GrainSettings s = grains;
    s.spraySec = attackSpraySec (grains.spraySec, protect);
    s.overlap = (std::isfinite (grains.overlap) ? grains.overlap : 2.0f) * static_cast<float> (std::max (1, layers));
    engine.start (s, seed ^ seedMix, active() ? 1 : 0);
    GrainProgram program;
    if (playhead != nullptr)
    {
        engine.setProgram (0, *playhead);  // (cleans it up)
        program = engine.program (0);
        levelGain = static_cast<float> (1.0 / std::sqrt (std::max (grainPower (engine, spectrum, spectrumBins, binHz, program.sprayScale,
                                                                               nullptr, program.speedScale).factor(), 1e-6)));
    }
    else
        levelGain = static_cast<float> (1.0 / std::sqrt (std::max (powerFactor (engine, spectrum, spectrumBins, binHz), 1e-6)));
    program.gain = levelGain;
    if (playhead == nullptr)
        program.keep = grainKeep;  // (else the playhead's own)
    engine.setProgram (0, program);
}

void TransientStream::setLive (const GrainSettings& grains, float protect, int layers, const GrainProgram* playhead, float grainKeep) noexcept
{
    GrainSettings s = grains;  // as start(): the spray less the protection, overlap x layers
    s.spraySec = attackSpraySec (grains.spraySec, protect);
    s.overlap = (std::isfinite (grains.overlap) ? grains.overlap : 2.0f) * static_cast<float> (std::max (1, layers));
    engine.setLive (s);
    engine.setSpeedKeepingPlace (grains.speed);
    GrainProgram program = playhead != nullptr ? *playhead : GrainProgram {};
    program.speedScale = std::isfinite (program.speedScale) ? std::max (0.0, program.speedScale) : 1.0;
    program.sprayScale = std::isfinite (program.sprayScale) ? std::max (0.0, program.sprayScale) : 1.0;
    levelGain = static_cast<float> (1.0 / std::sqrt (std::max (grainPower (engine, spectrum, spectrumBins, binHz, program.sprayScale, nullptr,
                                                                            program.speedScale).factor(), 1e-6)));
    program.gain = levelGain;
    if (playhead == nullptr)
        program.keep = grainKeep;
    engine.setProgramKeepingPlace (0, program);
}

void TransientStream::render (float* left, float* right, int count) noexcept
{
    if (active())
        engine.render (&source, left, right, count);
}

std::size_t TransientStream::bytes() const noexcept
{
    return sizeof (TransientStream);  // plus the grain engine's pool (see GrainEngine)
}

bool TransientGroups::bind (const SlotAsset& a) noexcept
{
    if (asset == nullptr || &a == asset)
        return asset != nullptr;
    if (std::min (a.numLayers, maxGroups) != numLayers || a.numBins != asset->numBins || a.fftSize != asset->fftSize)
        return false;
    const int bins = fftSize / 2 + 1;
    const auto k = static_cast<std::size_t> (numLayers);
    std::fill (weights.begin(), weights.end(), 0.0f);
    std::fill (mask.begin(), mask.end(), 0.0f);  // (scratch: the bins each filter bin takes, as prepare() counts them)
    const int ratio = std::max (1, a.fftSize / fftSize);
    if (a.W.size() == static_cast<std::size_t> (a.numBins) * static_cast<std::size_t> (a.numLayers))
        for (int b = 0; b < a.numBins; ++b)
        {
            const auto c = static_cast<std::size_t> (std::min (bins - 1, (b + ratio / 2) / ratio));
            mask[c] += 1.0f;
            for (std::size_t j = 0; j < k; ++j)
                weights[c * k + j] += a.W[static_cast<std::size_t> (b) * static_cast<std::size_t> (a.numLayers) + j];
        }
    for (std::size_t c = 0; c < static_cast<std::size_t> (bins); ++c)
        for (std::size_t j = 0; j < k; ++j)
            weights[c * k + j] = weights[c * k + j] / std::max (1.0f, mask[c]) + 1e-12f;
    std::fill (mask.begin(), mask.end(), 0.0f);
    for (Group& g : groupList)
        g.stream.bind (a);
    asset = &a;
    numGroups = 0;
    return true;
}

void TransientGroups::prepare (const SlotAsset& a)
{
    asset = nullptr;
    numGroups = 0;
    numLayers = std::min (a.numLayers, maxGroups);
    const int bins = fftSize / 2 + 1;
    const auto k = static_cast<std::size_t> (numLayers);
    // W at the filter's bins: the mean of the bins each takes.
    weights.assign (static_cast<std::size_t> (bins) * k, 0.0f);
    std::vector<int> taken (static_cast<std::size_t> (bins), 0);
    const int ratio = std::max (1, a.fftSize / fftSize);
    if (a.W.size() == static_cast<std::size_t> (a.numBins) * static_cast<std::size_t> (a.numLayers))
        for (int b = 0; b < a.numBins; ++b)
        {
            const auto c = static_cast<std::size_t> (std::min (bins - 1, (b + ratio / 2) / ratio));
            ++taken[c];
            for (std::size_t j = 0; j < k; ++j)
                weights[c * k + j] += a.W[static_cast<std::size_t> (b) * static_cast<std::size_t> (a.numLayers) + j];
        }
    for (std::size_t c = 0; c < static_cast<std::size_t> (bins); ++c)
        for (std::size_t j = 0; j < k; ++j)
            weights[c * k + j] = weights[c * k + j] / static_cast<float> (std::max (1, taken[c])) + 1e-12f;
    window.resize (static_cast<std::size_t> (fftSize));
    for (int i = 0; i < fftSize; ++i)
        window[static_cast<std::size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / fftSize));
    frame.assign (static_cast<std::size_t> (fftSize), 0.0f);
    mask.assign (static_cast<std::size_t> (bins), 0.0f);
    ownSquares.assign (static_cast<std::size_t> (bins), 0.0f);
    allSquares.assign (static_cast<std::size_t> (bins), 0.0f);
    for (auto& s : spec)
        s.assign (static_cast<std::size_t> (bins), {});
    streamLeft.assign (static_cast<std::size_t> (hop), 0.0f);
    streamRight.assign (static_cast<std::size_t> (hop), 0.0f);
    fft = std::make_unique<dsp::RealFft> (fftSize);
    for (Group& g : groupList)
    {
        g.stream.prepare (a);
        for (int c = 0; c < 2; ++c)
        {
            g.input[c].assign (static_cast<std::size_t> (fftSize), 0.0f);
            g.overlap[c].assign (static_cast<std::size_t> (fftSize), 0.0f);
            g.ready[c].assign (static_cast<std::size_t> (hop), 0.0f);
        }
    }
    asset = &a;
}

void TransientGroups::start (const GrainSettings& grains, float protect, int layers, std::uint64_t seed,
                             const GrainProgram* programs, const std::int8_t* groupOf) noexcept
{
    numGroups = 0;
    silentLayers.fill (false);
    startedLayers = 0;
    if (! active() || programs == nullptr || groupOf == nullptr)
        return;
    layers = std::clamp (layers, 0, numLayers);
    startedLayers = layers;
    for (int k = 0; k < layers; ++k)
    {
        if (groupOf[k] != k)
            continue;  // not the first layer of its group
        Group& g = groupList[static_cast<std::size_t> (numGroups)];
        g.gains.fill (0.0f);
        g.member.fill (false);
        g.first = k;
        bool any = false, whole = true;
        int members = 0;
        for (int j = 0; j < layers; ++j)
        {
            if (groupOf[j] == k)
            {
                g.gains[static_cast<std::size_t> (j)] = std::isfinite (programs[j].gain) ? std::max (0.0f, programs[j].gain) : 1.0f;
                g.member[static_cast<std::size_t> (j)] = true;
                any = any || g.gains[static_cast<std::size_t> (j)] > 0.0f;
                ++members;
            }
            whole = whole && g.gains[static_cast<std::size_t> (j)] == 1.0f;
        }
        if (! any)
        {
            for (int j = 0; j < layers; ++j)
                silentLayers[static_cast<std::size_t> (j)] = silentLayers[static_cast<std::size_t> (j)] || groupOf[j] == k;
            continue;  // every layer of it muted
        }
        g.filtered = ! whole;
        g.stream.grains().setParticleSink (particleSink, Particle::Kind::attack, 1, nullptr, k, particleSlot);
        g.stream.start (grains, protect, std::max (members, std::min (minGroupLayers, layers)),
                        seed + 0x9e3779b97f4a7c15ull * static_cast<std::uint64_t> (k), &programs[k]);  // by its first layer: muting another keeps it
        g.stream.grains().setGlitchAll (glitchNow);  // (2026-11-09: before the priming below starts its first grains)
        g.stream.grains().setBeat (beatNow);
        const GrainProgram& p = g.stream.grains().program (0);
        const GrainSettings& s = g.stream.grains().activeSettings();
        g.startSec = s.startSec + p.offsetSec;
        g.speed = s.speed * p.speedScale;
        g.pushed = 0;
        g.quietHops = 0;
        g.power = g.own = g.apart = g.together = 0.0;
        for (int c = 0; c < 2; ++c)
        {
            std::fill (g.input[c].begin(), g.input[c].end(), 0.0f);
            std::fill (g.overlap[c].begin(), g.overlap[c].end(), 0.0f);
        }
        if (g.filtered)
            for (int i = 0; i < delay / hop; ++i)
                step (g);  // its first outputs come before the stream's start: silence, dropped
        g.readFrom = hop;
        ++numGroups;
    }
}

bool TransientGroups::setLive (const GrainSettings& grains, float protect, int layers, const GrainProgram* programs) noexcept
{
    if (! active() || programs == nullptr)
        return true;
    layers = std::clamp (layers, 0, numLayers);
    if (layers != startedLayers)
        return false;
    const auto gainOf = [programs] (int j) { return std::isfinite (programs[j].gain) ? std::max (0.0f, programs[j].gain) : 1.0f; };
    for (int j = 0; j < layers; ++j)
        if (silentLayers[static_cast<std::size_t> (j)] && gainOf (j) > 0.0f)
            return false;  // a group skipped as muted would sound again
    for (int i = 0; i < numGroups; ++i)  // (all checked before any changes)
        for (int j = 0; j < layers; ++j)
            if (groupList[static_cast<std::size_t> (i)].member[static_cast<std::size_t> (j)] && ! groupList[static_cast<std::size_t> (i)].filtered
                && gainOf (j) != 1.0f)
                return false;  // the whole part at 1, unfiltered: it cannot take a share
    for (int i = 0; i < numGroups; ++i)
    {
        Group& g = groupList[static_cast<std::size_t> (i)];
        int members = 0;
        for (int j = 0; j < layers; ++j)
            if (g.member[static_cast<std::size_t> (j)])
            {
                g.gains[static_cast<std::size_t> (j)] = gainOf (j);
                ++members;
            }
        const GrainProgram& p = programs[g.first];
        g.stream.setLive (grains, protect, std::max (members, std::min (minGroupLayers, layers)), &p);
        // The filter's frames read the shares where the stream's playhead is: it goes on from there.
        const GrainSettings& s = g.stream.grains().activeSettings();
        const double speed = s.speed * g.stream.grains().program (0).speedScale;
        const double t = (static_cast<double> (g.pushed) - fftSize / 2.0) / asset->sampleRate;
        g.startSec += (g.speed - speed) * t;
        g.speed = speed;
    }
    return true;
}

void TransientGroups::setPlaces (const GrainPlace* perLayer, const float* layerWeights, const GrainMotion* perLayerMotions) noexcept
{
    for (int i = 0; i < numGroups; ++i)
    {
        Group& g = groupList[static_cast<std::size_t> (i)];
        std::array<GrainPlace, maxGroups> places {};
        std::array<float, maxGroups> chances {};
        std::array<GrainMotion, maxGroups> motions {};
        int n = 0;
        for (int j = 0; j < startedLayers; ++j)
            if (g.member[static_cast<std::size_t> (j)])
            {
                places[static_cast<std::size_t> (n)] = perLayer != nullptr ? perLayer[j] : GrainPlace {};
                chances[static_cast<std::size_t> (n)] = layerWeights != nullptr ? layerWeights[j] : 1.0f;
                motions[static_cast<std::size_t> (n)] = perLayerMotions != nullptr ? perLayerMotions[j] : GrainMotion {};
                ++n;
            }
        g.stream.setPlaces (places.data(), chances.data(), n, perLayerMotions != nullptr ? motions.data() : nullptr);
    }
}

void TransientGroups::shares (const Group& g) noexcept
{
    // Where the frame's middle reads in the source, between two frames of the activations.
    const SlotAsset& a = *asset;
    const double centre = static_cast<double> (g.pushed) - fftSize / 2.0;
    const double atFrame = (g.startSec + g.speed * centre / a.sampleRate) * a.sampleRate / a.hop;
    const double clamped = std::isfinite (atFrame) ? std::clamp (atFrame, 0.0, a.numFrames - 1.0) : 0.0;
    const int m0 = static_cast<int> (clamped), m1 = std::min (m0 + 1, a.numFrames - 1);
    const double t = clamped - m0;
    const auto frames = static_cast<std::size_t> (a.numFrames), k = static_cast<std::size_t> (numLayers);
    double h[maxGroups] {};
    for (std::size_t j = 0; j < k; ++j)
        h[j] = (1.0 - t) * a.transientH[j * frames + static_cast<std::size_t> (m0)] + t * a.transientH[j * frames + static_cast<std::size_t> (m1)];
    const int bins = fftSize / 2 + 1;
    for (int b = 0; b < bins; ++b)
    {
        const float* w = weights.data() + static_cast<std::size_t> (b) * k;
        double total = 0.0;
        for (std::size_t j = 0; j < k; ++j)
            total += w[j] * h[j];
        double share = 0.0, own = 0.0, all = 0.0;
        for (std::size_t j = 0; j < k; ++j)
        {
            const double s = total > 1e-30 ? w[j] * h[j] / total : 1.0 / static_cast<double> (k);
            const double gs = g.gains[j] * s;
            share += gs;
            own += gs * gs;
            all += s * s;
        }
        mask[static_cast<std::size_t> (b)] = static_cast<float> (share);
        ownSquares[static_cast<std::size_t> (b)] = static_cast<float> (own);
        allSquares[static_cast<std::size_t> (b)] = static_cast<float> (all);
    }
}

void TransientGroups::step (Group& g) noexcept
{
    std::fill (streamLeft.begin(), streamLeft.end(), 0.0f);
    std::fill (streamRight.begin(), streamRight.end(), 0.0f);
    g.stream.render (streamLeft.data(), streamRight.data(), hop);
    g.pushed += hop;
    const float* fresh[2] = { streamLeft.data(), streamRight.data() };
    constexpr float scale = 1.0f / 1.5f;  // Hann x Hann at four frames per window adds up to 1.5
    constexpr double decay = 0.75;
    const int bins = fftSize / 2 + 1;
    // A window of silence (attacks are sparse): nothing to filter, the overlap only moves on.
    bool silent = true;
    for (int i = 0; i < hop && silent; ++i)
        silent = fresh[0][i] == 0.0f && fresh[1][i] == 0.0f;
    g.quietHops = silent ? std::min (g.quietHops + 1, fftSize / hop) : 0;
    if (g.quietHops >= fftSize / hop)
    {
        for (int c = 0; c < 2; ++c)
        {
            std::vector<float>& in = g.input[c];
            std::copy (in.begin() + hop, in.end(), in.begin());
            std::fill (in.end() - hop, in.end(), 0.0f);
            std::vector<float>& ola = g.overlap[c];
            std::copy (ola.begin(), ola.begin() + hop, g.ready[c].begin());
            std::copy (ola.begin() + hop, ola.end(), ola.begin());
            std::fill (ola.end() - hop, ola.end(), 0.0f);
        }
        g.power *= decay;
        g.own *= decay;
        g.apart *= decay;
        g.together *= decay;
        g.readFrom = 0;
        return;
    }
    shares (g);
    for (int c = 0; c < 2; ++c)
    {
        std::vector<float>& in = g.input[c];
        std::copy (in.begin() + hop, in.end(), in.begin());
        std::copy (fresh[c], fresh[c] + hop, in.end() - hop);
        for (int j = 0; j < fftSize; ++j)
            frame[static_cast<std::size_t> (j)] = in[static_cast<std::size_t> (j)] * window[static_cast<std::size_t> (j)];
        fft->forward (frame.data(), spec[c].data());
    }
    // The level: on this frame's spectrum, the group's layers' powers apart, all the layers'
    // powers apart, and the group's summed share's power (sums decaying over a few frames).
    double power = 0.0, own = 0.0, apart = 0.0, together = 0.0;
    for (int b = 0; b < bins; ++b)
    {
        const auto i = static_cast<std::size_t> (b);
        const double p = std::norm (spec[0][i]) + std::norm (spec[1][i]);
        power += p;
        own += ownSquares[i] * p;
        apart += allSquares[i] * p;
        together += static_cast<double> (mask[i]) * mask[i] * p;
    }
    g.power = decay * g.power + power;
    g.own = decay * g.own + own;
    g.apart = decay * g.apart + apart;
    g.together = decay * g.together + together;
    const double gain = g.apart > 1e-30 && g.together > 1e-30 ? std::min (4.0, std::sqrt (g.own * g.power / (g.apart * g.together))) : 1.0;
    for (int c = 0; c < 2; ++c)
    {
        for (int b = 0; b < bins; ++b)
            spec[c][static_cast<std::size_t> (b)] *= static_cast<float> (mask[static_cast<std::size_t> (b)] * gain);
        fft->inverse (spec[c].data(), frame.data());
        std::vector<float>& ola = g.overlap[c];
        for (int j = 0; j < fftSize; ++j)
            ola[static_cast<std::size_t> (j)] += frame[static_cast<std::size_t> (j)] * window[static_cast<std::size_t> (j)] * scale;
        std::copy (ola.begin(), ola.begin() + hop, g.ready[c].begin());
        std::copy (ola.begin() + hop, ola.end(), ola.begin());
        std::fill (ola.end() - hop, ola.end(), 0.0f);
    }
    g.readFrom = 0;
}

void TransientGroups::render (float* left, float* right, int count) noexcept
{
    for (int i = 0; i < numGroups; ++i)
    {
        Group& g = groupList[static_cast<std::size_t> (i)];
        if (! g.filtered)
        {
            g.stream.render (left, right, count);
            continue;
        }
        for (int done = 0; done < count;)
        {
            if (g.readFrom >= hop)
                step (g);
            const int n = std::min (count - done, hop - g.readFrom);
            const float* l = g.ready[0].data() + g.readFrom;
            const float* r = g.ready[1].data() + g.readFrom;
            for (int s = 0; s < n; ++s)
            {
                left[done + s] += l[s];
                right[done + s] += r[s];
            }
            g.readFrom += n;
            done += n;
        }
    }
}

std::size_t TransientGroups::bytes() const noexcept
{
    std::size_t total = sizeof (TransientGroups) + (weights.size() + window.size() + frame.size() + mask.size() + ownSquares.size()
                                                    + allSquares.size() + streamLeft.size() + streamRight.size()) * sizeof (float)
                      + 2 * spec[0].size() * sizeof (std::complex<float>);
    for (const Group& g : groupList)
        total += (g.input[0].size() + g.overlap[0].size() + g.ready[0].size()) * 2 * sizeof (float);
    return total;
}

} // namespace gss
