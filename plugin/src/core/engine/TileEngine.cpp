#include "core/engine/TileEngine.h"

#include "core/dsp/FastMath.h"
#include "core/engine/NoiseTune.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gss
{
namespace
{
constexpr double twoPi = 6.283185307179586476925286766559;
constexpr double pi = 3.14159265358979323846;
constexpr int maxBandsPerLayout = TileEngine::maxBands;
constexpr int maxLayersSupported = 16;
constexpr double bandFminHz = 40.0;
constexpr int phaseTableBits = 12;

std::complex<float> unit (std::complex<float> z) noexcept
{
    const float m = std::abs (z);
    return m > 1e-20f ? z / m : std::complex<float> (1.0f, 0.0f);
}

bool isPeak (const std::vector<float>& v, int i) noexcept
{
    const auto b = static_cast<std::size_t> (i);
    return v[b] > 0.0f && v[b] > v[b - 1] && v[b] >= v[b + 1];
}

std::uint32_t recordOf (std::uint32_t payload) noexcept { return payload >> 16; }
bool isStatic (std::uint32_t payload) noexcept { return (payload & 0xffffu) == staticPayloadMark; }
int deltaOf (std::uint32_t payload) noexcept { return isStatic (payload) ? 0 : static_cast<std::int16_t> (payload & 0xffffu); }
} // namespace

void computeRegionDeltasScalar (const float* hz, const std::int8_t* pc, const dsp::half* correction, int n,
                                const float* shiftRatio16, float strength, float invBinHz, std::int16_t* out) noexcept
{
    const float k = strength / 12.0f;
    for (int i = 0; i < n; ++i)
    {
        const float ratio = shiftRatio16[pc[i] & 15] * dsp::fastExp2 (k * dsp::halfToFloat (correction[i]));
        const float d = std::clamp (hz[i] * (ratio - 1.0f) * invBinHz, -32767.0f, 32767.0f);
        out[i] = static_cast<std::int16_t> (std::nearbyint (d));
    }
}

void computeRegionDeltas (const float* hz, const std::int8_t* pc, const dsp::half* correction, int n,
                          const float* shiftRatio16, float strength, float invBinHz, std::int16_t* out) noexcept
{
    int i = 0;
#if GSS_HAVE_AVX2
    const __m256 tableLo = _mm256_loadu_ps (shiftRatio16), tableHi = _mm256_loadu_ps (shiftRatio16 + 8);
    const __m256 k = _mm256_set1_ps (strength / 12.0f);
    const __m256 one = _mm256_set1_ps (1.0f), scale = _mm256_set1_ps (invBinHz);
    const __m256 limit = _mm256_set1_ps (32767.0f), negLimit = _mm256_set1_ps (-32767.0f);
    for (; i + 8 <= n; i += 8)
    {
        const __m256i index = _mm256_and_si256 (_mm256_cvtepi8_epi32 (_mm_loadl_epi64 (reinterpret_cast<const __m128i*> (pc + i))),
                                                _mm256_set1_epi32 (15));
        const __m256 upper = _mm256_castsi256_ps (_mm256_cmpgt_epi32 (index, _mm256_set1_epi32 (7)));
        const __m256 shift = _mm256_blendv_ps (_mm256_permutevar8x32_ps (tableLo, index),
                                               _mm256_permutevar8x32_ps (tableHi, index), upper);
        const __m256 corr = _mm256_cvtph_ps (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (correction + i)));
        const __m256 ratio = _mm256_mul_ps (shift, dsp::fastExp2 (_mm256_mul_ps (k, corr)));
        __m256 d = _mm256_mul_ps (_mm256_mul_ps (_mm256_loadu_ps (hz + i), _mm256_sub_ps (ratio, one)), scale);
        d = _mm256_min_ps (_mm256_max_ps (d, negLimit), limit);
        const __m256i di = _mm256_cvtps_epi32 (d);
        _mm_storeu_si128 (reinterpret_cast<__m128i*> (out + i),
                          _mm_packs_epi32 (_mm256_castsi256_si128 (di), _mm256_extracti128_si256 (di, 1)));
    }
#endif
    computeRegionDeltasScalar (hz + i, pc + i, correction + i, n - i, shiftRatio16, strength, invBinHz, out + i);
}

void accumulateRunsScalar (const RegionRun* runs, int numRuns, const float* tl, const float* tr, int bandLo,
                           std::uint32_t record, float* pL, float* pR, float* loud, std::uint32_t* win, bool markStatic) noexcept
{
    for (int pass = 0; pass < 2; ++pass)
        for (int r = pass; r < numRuns; r += 2)
        {
            const RegionRun run = runs[r];
            const std::uint32_t pay = (record << 16) | (markStatic ? staticPayloadMark : static_cast<std::uint16_t> (run.delta));
            for (int b = run.lo; b < run.hi; ++b)
            {
                const auto o = static_cast<std::size_t> (b + run.delta);
                const float vl = tl[b - bandLo], vr = tr[b - bandLo];
                pL[o] += vl;
                pR[o] += vr;
                const float sum = vl + vr;
                const float old = loud[o];
                loud[o] = std::max (sum, old);
                const std::uint32_t take = 0u - static_cast<std::uint32_t> (sum > old);
                win[o] ^= (win[o] ^ pay) & take;
            }
        }
}

void accumulateRuns (const RegionRun* runs, int numRuns, const float* tl, const float* tr, int bandLo,
                     std::uint32_t record, float* pL, float* pR, float* loud, std::uint32_t* win, bool markStatic) noexcept
{
#if GSS_HAVE_AVX2
    // Whole eight-bin windows with the lanes past the run's end zeroed (adding zero leaves a
    // bin unchanged). Even runs first, then odd ones: neighbouring runs write overlapping
    // windows, and a load overlapping a store still in flight has to wait for it.
    const __m256i lane = _mm256_setr_epi32 (0, 1, 2, 3, 4, 5, 6, 7);
    for (int pass = 0; pass < 2; ++pass)
        for (int r = pass; r < numRuns; r += 2)
        {
            const RegionRun run = runs[r];
            const __m256i pay8 = _mm256_set1_epi32 (static_cast<int> ((record << 16) | (markStatic ? staticPayloadMark : static_cast<std::uint16_t> (run.delta))));
            for (int b = run.lo; b < run.hi; b += 8)
            {
                const __m256 keep = _mm256_castsi256_ps (_mm256_cmpgt_epi32 (_mm256_set1_epi32 (run.hi - b), lane));
                const auto o = static_cast<std::size_t> (b + run.delta);
                const __m256 vl = _mm256_and_ps (_mm256_loadu_ps (tl + (b - bandLo)), keep);
                const __m256 vr = _mm256_and_ps (_mm256_loadu_ps (tr + (b - bandLo)), keep);
                _mm256_storeu_ps (pL + o, _mm256_add_ps (_mm256_loadu_ps (pL + o), vl));
                _mm256_storeu_ps (pR + o, _mm256_add_ps (_mm256_loadu_ps (pR + o), vr));
                const __m256 sum = _mm256_add_ps (vl, vr);
                const __m256 old = _mm256_loadu_ps (loud + o);
                const __m256i take = _mm256_castps_si256 (_mm256_cmp_ps (sum, old, _CMP_GT_OQ));
                _mm256_storeu_ps (loud + o, _mm256_max_ps (sum, old));
                auto* const w = reinterpret_cast<__m256i*> (win + o);
                _mm256_storeu_si256 (w, _mm256_blendv_epi8 (_mm256_loadu_si256 (w), pay8, take));
            }
        }
#else
    accumulateRunsScalar (runs, numRuns, tl, tr, bandLo, record, pL, pR, loud, win, markStatic);
#endif
}

TileEngine::TileEngine() = default;
TileEngine::~TileEngine() = default;

bool TileEngine::bind (const SlotAsset& a) noexcept
{
    if (asset == nullptr || &a == asset)
        return asset != nullptr;
    const SlotAsset& was = *asset;
    if (a.sampleRate != was.sampleRate || a.fftSize != was.fftSize || a.hop != was.hop || a.numBins != was.numBins
        || std::clamp (a.numLayers, 1, maxLayersSupported) < maxLayers || static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame)) > zeroPc.size()
        || a.W.size() != static_cast<std::size_t> (a.numBins) * static_cast<std::size_t> (a.numLayers))
        return false;
    asset = &a;
    const auto nb = static_cast<std::size_t> (a.numBins);
    for (std::size_t j = 0; j < static_cast<std::size_t> (maxLayers); ++j)
        for (std::size_t b = 0; b < nb; ++b)
        {
            const float w = a.W[b * static_cast<std::size_t> (a.numLayers) + j];
            wSquared[j * nb + b] = w * w;
        }
    forgetDeltas();
    staticDeltaFrame.fill (-1);
    forgetMaterials();
    bandSemitonesLaidOut = -1;  // (its layers' band weights again at the next start)
    return true;
}

void TileEngine::forgetDeltas() noexcept
{
    for (auto& frames : deltaFrame)
        frames.fill (-1);
}

void TileEngine::forgetMaterials() noexcept
{
    std::fill (materialHeld.begin(), materialHeld.end(), -1);
}

std::size_t TileEngine::materialFrame (int layer, int srcM) noexcept
{
    const SlotAsset& a = *asset;
    const auto regions = static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame));
    const auto k = static_cast<std::size_t> (std::clamp (layer, 0, maxLayers - 1));
    const auto slot = static_cast<std::size_t> (srcM & (materialSlots - 1));
    const std::size_t at = (k * materialSlots + slot) * regions;
    int& held = materialHeld[k * materialSlots + slot];
    if (held == srcM)
        return at;
    const LayerMaterial& mat = materialOf (layer);
    const std::uint32_t first = a.regionStart[static_cast<std::size_t> (srcM)];
    const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (srcM) + 1] - first);
    const float* hz = a.regionHz.data() + first;
    const std::int8_t* pc = a.regionPc.data() + first;
    const dsp::half* correction = a.regionCorrection.data() + first;
    const float peakEnergy = frameEnergies (k, srcM, materialEnergy.data());
    const float strong = peakEnergy * std::pow (10.0f, -0.1f * material::strongDb);
    // The stretch's reference (material::stretchReference, from this frame and the one before:
    // the same whenever the frame is worked out again).
    const float exponent = mat.stretches() ? material::stretchExponent (mat.stretch) : 0.0f;
    float reference = 0.0f;
    if (exponent != 0.0f && peakEnergy > 0.0f)
    {
        float before = 0.0f;
        if (srcM > 0)
        {
            const float beforePeak = frameEnergies (k, srcM - 1, materialEnergyBefore.data());
            const std::uint32_t firstBefore = a.regionStart[static_cast<std::size_t> (srcM) - 1];
            before = material::lowestStrong (a.regionHz.data() + firstBefore, a.regionPc.data() + firstBefore, materialEnergyBefore.data(),
                                             static_cast<int> (first - firstBefore), beforePeak * std::pow (10.0f, -0.1f * material::strongDb));
        }
        reference = material::stretchReference (hz, pc, materialEnergy.data(), count, peakEnergy, before);
    }
    const float snap = settings.snapStrength;
    for (int i = 0; i < count; ++i)
    {
        const std::size_t e = at + static_cast<std::size_t> (i);
        if (pc[i] < 0 || pc[i] >= 12 || ! (hz[i] > 0.0f))
        {
            materialPc[e] = -1;  // (stays put)
            materialSemis[e] = 0.0f;
            materialGain[e] = 1.0f;
            materialStrong[e] = 0;
            continue;
        }
        int toPc = pc[i];
        const float midi = 69.0f + 12.0f * std::log2 (hz[i] / 440.0f);
        materialSemis[e] = material::partialSemis (midi, dsp::halfToFloat (correction[i]), pc[i], snap, material::stretchSemis (hz[i], reference, exponent),
                                                   mat.stretchInKey, a.key, toPc);
        materialPc[e] = static_cast<std::int8_t> (toPc);
        const float energy = materialEnergy[static_cast<std::size_t> (i)];
        const float below = energy > 0.0f && peakEnergy > 0.0f ? -10.0f * std::log10 (energy / peakEnergy) : 300.0f;
        const float g = mat.strips() ? material::stripGain (mat.strip, mat.stripAmount, below) : 1.0f;
        materialGain[e] = g;
        materialStrong[e] = peakEnergy > 0.0f && energy * g * g >= strong ? 1 : 0;
    }
    held = srcM;
    return at;
}

float TileEngine::frameEnergies (std::size_t layer, int srcM, float* out) const noexcept
{
    const SlotAsset& a = *asset;
    const std::uint32_t first = a.regionStart[static_cast<std::size_t> (srcM)];
    const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (srcM) + 1] - first);
    const std::int8_t* pc = a.regionPc.data() + first;
    const std::uint16_t* lo = a.regionLo.data() + first;
    const int nb = a.numBins;
    const dsp::half* magL = a.magnitudeFrame (0, srcM);
    const dsp::half* magR = a.magnitudeFrame (1, srcM);
    const std::uint8_t* share = a.pitchedShareFrame (srcM);
    const float* w2 = wSquared.data() + layer * static_cast<std::size_t> (nb);
    float peak = 0.0f;
    for (int i = 0; i < count; ++i)
    {
        float e = 0.0f;
        if (pc[i] >= 0)
            for (int b = lo[i]; b < (i + 1 < count ? static_cast<int> (lo[i + 1]) : nb); ++b)
            {
                const float l = dsp::halfToFloat (magL[b]), r = dsp::halfToFloat (magR[b]), s = static_cast<float> (share[b]) * (1.0f / 255.0f);
                e += (l * l + r * r) * w2[b] * s * s;
            }
        out[i] = e;
        peak = std::max (peak, e);
    }
    return peak;
}

float TileEngine::materialOutHz (std::size_t at, std::size_t region, int index, int variant) const noexcept
{
    const SlotAsset& a = *asset;
    const int toPc = materialPc[at + static_cast<std::size_t> (index)];
    const float hz = a.regionHz[region];
    if (toPc < 0 || toPc >= 12)
        return hz;
    return hz * std::exp2 ((shiftByPitchClass[std::clamp (variant, 0, numTables - 1)][toPc] + materialSemis[at + static_cast<std::size_t> (index)]) / 12.0f);
}

void TileEngine::materialMoves (std::size_t at, int srcM, int from, int to, int variant) noexcept
{
    const SlotAsset& a = *asset;
    const std::uint32_t first = a.regionStart[static_cast<std::size_t> (srcM)];
    const float invBinHz = static_cast<float> (a.fftSize) / static_cast<float> (a.sampleRate);
    for (int i = from; i < to; ++i)
    {
        const std::size_t r = first + static_cast<std::size_t> (i);
        const float shiftHz = materialOutHz (at, r, i, variant) - a.regionHz[r];
        materialDeltas[static_cast<std::size_t> (i)] = static_cast<std::int16_t> (std::nearbyint (std::clamp (shiftHz * invBinHz, -32767.0f, 32767.0f)));
    }
}

void TileEngine::prepare (const SlotAsset& a, int layers)
{
    asset = &a;
    static_assert (maxLayersSupported * maxBandsPerLayout * maxTilesPerStream + 1 <= 0xffff,
                   "tile records must fit the 16-bit field of the winner payload");
    maxLayers = std::clamp (layers, 1, std::min (maxLayersSupported, std::max (1, a.numLayers)));
    const auto nb = static_cast<std::size_t> (a.numBins);
    const auto n = static_cast<std::size_t> (a.fftSize);
    const auto kLayers = static_cast<std::size_t> (maxLayers);

    bands.reserve (maxBandsPerLayout);
    bandX.reserve (maxBandsPerLayout);
    bandPlace.reserve (maxBandsPerLayout);
    spectralPlaces.reserve (maxBandsPerLayout);
    bandPrograms.assign (maxBandsPerLayout, GrainProgram {});
    // Each bin lies in at most two bands, plus a few edge bins per band.
    weightStride = 2 * nb + 4 * static_cast<std::size_t> (maxBandsPerLayout);
    bandWeights.reserve (weightStride);
    layerWeights.assign (kLayers * weightStride, 0.0f);
    wSquared.assign (kLayers * nb, 0.0f);
    for (std::size_t j = 0; j < kLayers; ++j)
        for (std::size_t b = 0; b < nb; ++b)
        {
            const float w = a.W[b * static_cast<std::size_t> (a.numLayers) + j];
            wSquared[j * nb + b] = w * w;
        }
    streams.assign (kLayers * maxBandsPerLayout, Stream {});
    // (eight times the tiles: the material's harmonics and the prism's copies are records of their
    // own; the 16-bit payload field holds them)
    recordFrame.assign (std::min<std::size_t> (0xffff, 8 * (kLayers * maxBandsPerLayout * maxTilesPerStream) + 1), 0);
    harmonicRecordLimit = recordFrame.size() - (kLayers * maxBandsPerLayout * maxTilesPerStream + 1);
    recordVariant.assign (recordFrame.size(), static_cast<std::uint8_t> (maxRandomSteps));
    recordLayer.assign (recordFrame.size(), 0);
    recordHarmonic.assign (recordFrame.size(), 0);
    {
        const auto regions = static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame));
        const std::size_t entries = kLayers * static_cast<std::size_t> (materialSlots) * regions;
        materialPc.assign (entries, -1);
        materialSemis.assign (entries, 0.0f);
        materialGain.assign (entries, 1.0f);
        materialStrong.assign (entries, 0);
        materialHeld.assign (kLayers * static_cast<std::size_t> (materialSlots), -1);
        materialEnergy.assign (regions, 0.0f);
        materialEnergyBefore.assign (regions, 0.0f);
        materialDeltas.assign (regions + 1, 0);
        exciteLeft.assign (nb + 8, 0.0f);
        exciteRight.assign (nb + 8, 0.0f);
    }
    tuneComb.prepare (a.numBins, static_cast<double> (a.sampleRate) / a.fftSize);
    tuneMask.assign (nb + 8, 1.0f);
    tuneLeft.assign (nb + 8, 0.0f);
    tuneRight.assign (nb + 8, 0.0f);
    tuneOn = false;
    deltaCache.assign ((static_cast<std::size_t> (numVariants) * static_cast<std::size_t> (deltaSlots) + static_cast<std::size_t> (numPrismTables * prismSlots))
                           * static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame)),
                       0);
    forgetDeltas();
    staticDeltaCache.assign (static_cast<std::size_t> (deltaSlots) * static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame)), 0);
    bandLag.assign (kLayers * maxBandsPerLayout, 0);
    bandEntry.assign (kLayers * maxBandsPerLayout, 0);
    staticDeltaFrame.fill (-1);
    zeroPc.assign (static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame)), 0);

    // Eight floats of padding: the run loop reads and writes whole eight-bin windows.
    for (auto* v : { &totalLeft, &totalRight, &pitchedLeft, &pitchedRight, &staticLeft, &staticRight, &powerLeft, &powerRight, &loudest })
        v->assign (nb + 8, 0.0f);
    winPayload.assign (nb + 8, 0);
    for (int k = 0; k < room::numSends; ++k)
    {
        busLeft[k].assign (nb + 8, 0.0f);
        busRight[k].assign (nb + 8, 0.0f);
        for (auto& o : busOla[k])
            o.assign (n, 0.0f);
    }
    for (auto* v : { &magLeft, &magRight, &combined })
        v->assign (nb, 0.0f);
    for (auto* v : { &movedRuns, &stillRuns, &staticRuns, &togetherRuns, &staticMovedRuns })
        v->assign (static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame)) + 1, RegionRun {});
    for (auto* v : { &prevLeft, &prevRight, &specLeft, &specRight })
        v->assign (nb, { 1.0f, 0.0f });
    binAdvance.resize (nb);
    for (std::size_t b = 0; b < nb; ++b)
        binAdvance[b] = std::polar (1.0f, static_cast<float> (twoPi * static_cast<double> (b) * a.hop / a.fftSize));
    darkRe.resize (nb);
    darkPower.resize (nb);
    for (std::size_t b = 0; b < nb; ++b)
    {
        const std::complex<double> h = placement::darkResponse (static_cast<double> (b) * a.sampleRate / a.fftSize, a.sampleRate);
        darkRe[b] = static_cast<float> (h.real());
        darkPower[b] = static_cast<float> (std::norm (h));
    }
    phaseTable.resize (std::size_t { 1 } << phaseTableBits);
    for (std::size_t i = 0; i < phaseTable.size(); ++i)
        phaseTable[i] = std::polar (1.0f, static_cast<float> (twoPi * static_cast<double> (i) / static_cast<double> (phaseTable.size())));
    window.resize (n);
    for (std::size_t i = 0; i < n; ++i)
        window[i] = static_cast<float> (0.5 - 0.5 * std::cos (twoPi * static_cast<double> (i) / static_cast<double> (n)));
    // Each hop-long segment's share of the power a frame puts out (Hann analysis x Hann
    // synthesis, squared).
    const std::size_t segments = n / static_cast<std::size_t> (a.hop);
    segmentWeight.assign (segments, 0.0);
    double windowPower = 0.0;
    for (std::size_t i = 0; i < n; ++i)
    {
        const double w2 = static_cast<double> (window[i]) * window[i];
        segmentWeight[std::min (segments - 1, i / static_cast<std::size_t> (a.hop))] += w2 * w2;
        windowPower += w2 * w2;
    }
    for (auto& w : segmentWeight)
        w /= windowPower;
    recentPower.assign (segments, 0.0);
    lastRatio = 0.0;
    timeBuffer.assign (n, 0.0f);
    olaLeft.assign (n, 0.0f);
    olaRight.assign (n, 0.0f);
    fft = std::make_unique<dsp::RealFft> (a.fftSize);
    bandSemitonesLaidOut = -1;
    layoutBands (1);  // the largest layout
    TileSettings defaults;
    defaults.numLayers = maxLayers;
    start (defaults, 1);
}

void TileEngine::layoutBands (int bandSemitones)
{
    if (bandSemitones == bandSemitonesLaidOut)
        return;
    bandSemitonesLaidOut = bandSemitones;
    bands.clear();
    bandX.clear();
    bandPlace.clear();
    spectralPlaces.clear();
    bandWeights.clear();
    const double nyquist = 0.5 * asset->sampleRate;
    const double binHz = static_cast<double> (asset->sampleRate) / asset->fftSize;
    double centres[maxBandsPerLayout];
    int count = 0;
    while (count < maxBandsPerLayout)
    {
        const double f = bandFminHz * std::exp2 (count * bandSemitones / 12.0);
        if (f >= nyquist)
            break;
        centres[count++] = f;
    }
    count = std::max (count, 1);
    // Raised-cosine crossfades in log frequency between neighbouring centres; the weights of
    // the bands covering a bin sum to one. Below the first centre and above the last, one band.
    for (int i = 0; i < count; ++i)
    {
        const double lowEdge = i == 0 ? 0.0 : centres[i - 1];
        const double highEdge = i + 1 < count ? centres[i + 1] : nyquist + binHz;
        Band band;
        band.lo = std::max (0, static_cast<int> (std::floor (lowEdge / binHz)));
        band.hi = std::min (asset->numBins, static_cast<int> (std::ceil (highEdge / binHz)) + 1);
        band.weightOffset = bandWeights.size();
        for (int b = band.lo; b < band.hi; ++b)
        {
            const double f = b * binHz;
            double w;
            if (f <= centres[i])
            {
                if (i == 0)
                    w = 1.0;
                else if (f <= lowEdge)
                    w = 0.0;
                else
                {
                    const double t = std::log (f / lowEdge) / std::log (centres[i] / lowEdge);
                    w = std::sin (0.5 * pi * t) * std::sin (0.5 * pi * t);
                }
            }
            else if (i + 1 >= count)
                w = 1.0;
            else if (f >= highEdge)
                w = 0.0;
            else
            {
                const double t = std::log (f / centres[i]) / std::log (highEdge / centres[i]);
                w = std::cos (0.5 * pi * t) * std::cos (0.5 * pi * t);
            }
            bandWeights.push_back (static_cast<float> (w));
        }
        bands.push_back (band);
        bandX.push_back (count > 1 ? bandCurveX (bandWeights.data() + band.weightOffset, band.lo, band.hi - band.lo, binHz, centres[i]) : fullBandX);
        {
            const double hz = std::sqrt (std::max (1.0, band.lo * binHz) * std::max (1.0, band.hi * binHz));
            bandPlace.push_back (static_cast<float> (std::clamp (std::log (hz / 40.0) / std::log (400.0), 0.0, 1.0)));
            spectralPlaces.push_back (placement::spectralPlace (hz, asset->spectrumLowHz, asset->spectrumHighHz));
        }
    }
    // Per layer: band weight x W^2 at the same positions.
    const auto nb = static_cast<std::size_t> (asset->numBins);
    for (std::size_t j = 0; j < static_cast<std::size_t> (maxLayers); ++j)
        for (const Band& band : bands)
            for (int b = band.lo; b < band.hi; ++b)
            {
                const std::size_t at = band.weightOffset + static_cast<std::size_t> (b - band.lo);
                layerWeights[j * weightStride + at] = bandWeights[at] * wSquared[j * nb + static_cast<std::size_t> (b)];
            }
}

std::uint64_t TileEngine::nextRandom() noexcept
{
    // splitmix64: small, fast, good enough for grain decisions.
    std::uint64_t z = (rngState += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

double TileEngine::uniform (double lo, double hi) noexcept
{
    return lo + (hi - lo) * static_cast<double> (nextRandom() >> 11) * (1.0 / 9007199254740992.0);
}

void TileEngine::start (const TileSettings& s, std::uint64_t seed) noexcept
{
    settings = s;
    settings.snapStrength = std::isfinite (s.snapStrength) ? std::clamp (s.snapStrength, 0.0f, 1.0f) : 0.0f;
    settings.numLayers = std::clamp (s.numLayers, 1, maxLayers);
    settings.randomSteps = std::clamp (s.randomSteps, 0, maxRandomSteps);
    for (GrainProgram& p : settings.layers)
    {
        if (! std::isfinite (p.offsetSec))
            p.offsetSec = 0.0;
        p.speedScale = std::isfinite (p.speedScale) ? std::max (0.0, p.speedScale) : 1.0;
        p.sprayScale = std::isfinite (p.sprayScale) ? std::max (0.0, p.sprayScale) : 1.0;
        p.gain = std::isfinite (p.gain) ? std::max (0.0f, p.gain) : 1.0f;
        p.keep = std::isfinite (p.keep) ? std::clamp (p.keep, 0.0f, 1.0f) : 1.0f;
    }
    settings.pitchedGain = std::isfinite (s.pitchedGain) ? std::clamp (s.pitchedGain, 0.0f, 4.0f) : 1.0f;
    settings.staticGain = std::isfinite (s.staticGain) ? std::clamp (s.staticGain, 0.0f, 4.0f) : 1.0f;
    settings.noiseRatio = std::isfinite (s.noiseRatio) ? std::clamp (s.noiseRatio, 0.25f, 4.0f) : 1.0f;
    settings.noiseSnap = std::isfinite (s.noiseSnap) ? std::clamp (s.noiseSnap, 0.0f, 1.0f) : 0.0f;
    settings.noiseTune = std::isfinite (s.noiseTune) ? std::clamp (s.noiseTune, 0.0f, 1.0f) : 0.0f;
    settings.tunePcs = static_cast<std::uint16_t> (s.tunePcs & 0x0fffu);
    buildTune();
    for (GrainPlace& p : settings.places)
        p = p.clean();
    for (LayerMaterial& mat : settings.materials)
        mat = mat.used();
    forgetMaterials();
    for (float& r : staticShiftRatio)
        r = settings.noiseRatio;
    staticDeltaFrame.fill (-1);
    rngState = seed;
    float durationMs, bandSemitones;
    shapeDims (settings.shape, durationMs, bandSemitones);
    layoutBands (std::max (1, static_cast<int> (std::lround (bandSemitones))));
    if (settings.curves.on())
        for (std::size_t q = 0; q < bands.size(); ++q)
            bandPrograms[q] = settings.curves.at (bandX[q]);
    tileFrames = durationMs / 1000.0f * static_cast<float> (asset->sampleRate) / static_cast<float> (asset->hop);
    bendSteps = 0;
    bendSemitones = 0.0f;
    shiftTables();
    forgetDeltas();
    for (auto& stream : streams)
        stream = Stream {};
    for (LayerParticle& q : settings.particles)
        q = q.used();
    settings.room = settings.room.used();
    for (int k = 0; k < room::numSends; ++k)
        for (auto& o : busOla[k])
            std::fill (o.begin(), o.end(), 0.0f);
    busLive.fill (0);
    layOutLags();
    frameIndex = 0;
    frameStage = FrameStage::none;  // (a frame begun and not finished: forgotten)
    synthMeasured = synthExpected = 0.0;
    std::fill (recentPower.begin(), recentPower.end(), 0.0);
    synthGain = lastRatio > 0.0 ? static_cast<float> (std::clamp (std::sqrt (lastRatio), 1.0, 2.0)) : 1.0f;
    std::fill (olaLeft.begin(), olaLeft.end(), 0.0f);
    std::fill (olaRight.begin(), olaRight.end(), 0.0f);
    std::fill (prevLeft.begin(), prevLeft.end(), std::complex<float> (1.0f, 0.0f));
    std::fill (prevRight.begin(), prevRight.end(), std::complex<float> (1.0f, 0.0f));
}

int TileEngine::displayBands (float* x, double* at, double* spray, int max, int frames) const noexcept
{
    if (asset == nullptr || ! settings.curves.on() || bands.empty() || max <= 0)
        return 0;
    const int total = static_cast<int> (bands.size());
    const int n = std::min (total, max);
    const double framesPerSecond = static_cast<double> (asset->sampleRate) / asset->hop;
    for (int i = 0; i < n; ++i)
    {
        const auto q = static_cast<std::size_t> (n == total ? i : static_cast<long long> (i) * (total - 1) / std::max (1, n - 1));
        const GrainProgram& p = bandPrograms[q];
        x[i] = bandX[q];
        at[i] = settings.startSec + p.offsetSec + settings.speed * p.speedScale * frames / framesPerSecond;
        spray[i] = std::max (0.0, settings.spraySec) * p.sprayScale;
    }
    return n;
}

void TileEngine::setLive (const TileSettings& s) noexcept
{
    if (asset == nullptr)
        return;
    const double framesPerSecond = static_cast<double> (asset->sampleRate) / asset->hop;
    const double at = frameIndex + asset->fftSize / (2.0 * asset->hop);  // where spawnTiles reads the next tile
    const double speed = std::isfinite (s.speed) ? std::max (0.0, s.speed) : settings.speed;
    settings.spraySec = std::isfinite (s.spraySec) ? std::max (0.0, s.spraySec) : settings.spraySec;
    settings.pitchedGain = std::isfinite (s.pitchedGain) ? std::clamp (s.pitchedGain, 0.0f, 4.0f) : settings.pitchedGain;
    settings.staticGain = std::isfinite (s.staticGain) ? std::clamp (s.staticGain, 0.0f, 4.0f) : settings.staticGain;
    const float noiseRatio = std::isfinite (s.noiseRatio) ? std::clamp (s.noiseRatio, 0.25f, 4.0f) : settings.noiseRatio;
    const float noiseSnap = std::isfinite (s.noiseSnap) ? std::clamp (s.noiseSnap, 0.0f, 1.0f) : settings.noiseSnap;
    if (noiseRatio != settings.noiseRatio || noiseSnap != settings.noiseSnap)
    {
        settings.noiseRatio = noiseRatio;
        settings.noiseSnap = noiseSnap;
        for (float& r : staticShiftRatio)
            r = noiseRatio;
        staticDeltaFrame.fill (-1);
    }
    if (settings.curves.on() && s.curves.on())
    {
        // Classic: each band's playhead from the curves now, going on from where it reads.
        settings.curves = s.curves;
        for (std::size_t q = 0; q < bands.size(); ++q)
        {
            GrainProgram& p = bandPrograms[q];
            const GrainProgram next = settings.curves.at (bandX[q]);
            for (int k = 0; k < settings.numLayers; ++k)  // (stage 5d: a late band, as the layers' below)
                if (const int lag = bandLag[static_cast<std::size_t> (k) * maxBandsPerLayout + q]; lag != 0)
                    streams[static_cast<std::size_t> (k) * maxBandsPerLayout + q].shiftSec
                        -= (settings.speed * p.speedScale - speed * next.speedScale) * lag / framesPerSecond;
            p.offsetSec += (settings.speed * p.speedScale - speed * next.speedScale) * at / framesPerSecond;
            p.speedScale = next.speedScale;
            p.sprayScale = next.sprayScale;
            p.gain = next.gain;
            p.keep = next.keep;
        }
    }
    for (int k = 0; k < settings.numLayers; ++k)
    {
        GrainProgram& p = settings.layers[static_cast<std::size_t> (k)];
        const GrainProgram& q = s.layers[static_cast<std::size_t> (k)];
        const double scale = std::isfinite (q.speedScale) ? std::max (0.0, q.speedScale) : p.speedScale;
        // (stage 5d) its late bands read where they read now too: a band late by L frames moves by
        // the change of rate over L less than the layer (the grains' late sources the same).
        if (! settings.curves.on())
            for (std::size_t b = 0; b < bands.size(); ++b)
                if (const int lag = bandLag[static_cast<std::size_t> (k) * maxBandsPerLayout + b]; lag != 0)
                    streams[static_cast<std::size_t> (k) * maxBandsPerLayout + b].shiftSec
                        -= (settings.speed * p.speedScale - speed * scale) * lag / framesPerSecond;
        p.offsetSec += (settings.speed * p.speedScale - speed * scale) * at / framesPerSecond;  // reads on from here
        p.speedScale = scale;
        p.sprayScale = std::isfinite (q.sprayScale) ? std::max (0.0, q.sprayScale) : p.sprayScale;
        p.gain = std::isfinite (q.gain) ? std::max (0.0f, q.gain) : p.gain;
        p.keep = std::isfinite (q.keep) ? std::clamp (q.keep, 0.0f, 1.0f) : p.keep;
    }
    settings.speed = speed;
    for (std::size_t k = 0; k < settings.places.size(); ++k)
        settings.places[k] = s.places[k].clean();
    settings.motions = s.motions;  // (stage 5b: tiles from now on)
    settings.well = s.well.used();  // (stage 5e)
    settings.room = s.room.used();
    // (stage 5c: from the next frame on)
    std::array<LayerMaterial, 16> materials;
    for (std::size_t k = 0; k < materials.size(); ++k)
        materials[k] = s.materials[k].used();
    if (materials != settings.materials)
    {
        settings.materials = materials;
        forgetMaterials();
    }
    // (stage 5d: the prism's width and amount; the chords and the dispersion are the note's)
    for (std::size_t k = 0; k < settings.particles.size(); ++k)
    {
        const LayerParticle next = s.particles[k].used();
        LayerParticle& q = settings.particles[k];
        if (next.prism == q.prism)
        {
            q.prismWidth = next.prismWidth;
            q.prismAmount = next.prismAmount;
        }
    }
}

void TileEngine::layOutLags() noexcept
{
    // Each layer's bands late by their dispersion, in whole frames (as the grains', by the note's
    // seed: the same order).
    std::fill (bandLag.begin(), bandLag.end(), static_cast<std::int16_t> (0));
    std::fill (bandEntry.begin(), bandEntry.end(), static_cast<std::int16_t> (0));
    const double framesPerSecond = static_cast<double> (asset->sampleRate) / asset->hop;
    const auto elapsed = static_cast<int> (std::lround (std::clamp (std::isfinite (settings.particleElapsedSec) ? settings.particleElapsedSec : 0.0, 0.0, 60.0)
                                                        * framesPerSecond));
    for (int layer = 0; layer < settings.numLayers; ++layer)
    {
        const LayerParticle& q = particleOf (layer);
        if (! q.disperses())
            continue;
        for (std::size_t b = 0; b < bands.size() && b < static_cast<std::size_t> (maxBandsPerLayout); ++b)
        {
            const double lag = particle::disperseLag (q, bandPlace[b], settings.particleSeed, settings.curves.on() ? 0 : layer);
            const auto frames = static_cast<int> (std::lround (lag * framesPerSecond));
            bandLag[static_cast<std::size_t> (layer) * maxBandsPerLayout + b] = static_cast<std::int16_t> (frames);
            bandEntry[static_cast<std::size_t> (layer) * maxBandsPerLayout + b] = static_cast<std::int16_t> (std::max (0, frames - elapsed));
        }
    }
}

float TileEngine::prismGainOf (int layer) const noexcept
{
    return particle::prismGain (particleOf (layer), settings.prismCopies[static_cast<std::size_t> (std::clamp (layer, 0, 15))]);
}

void TileEngine::setRegionCacheEnabled (bool enabled) noexcept
{
    regionCacheEnabled = enabled;
    forgetDeltas();
}

void TileEngine::shiftTables() noexcept
{
    // One table per random steps (the middle one: none), then one per prism interval (stage 5d),
    // then one per copy of the chord input's (2026-11-23: by semitones, the first layer's that has it).
    constexpr int intervals = static_cast<int> (particle::prismIntervals.size());
    std::array<std::int8_t, 3> chordSemis {};
    for (const LayerParticle& q : settings.particles)
        if (q.prism == PrismChord::chord)
        {
            chordSemis = q.chordSemis;
            break;
        }
    for (int v = 0; v < numTables; ++v)
    {
        const int j = v - numVariants;
        const int extra = v < numVariants ? v - maxRandomSteps : j < intervals ? particle::prismIntervals[static_cast<std::size_t> (j)] : 0;
        const float semis = v >= numVariants && j >= intervals ? static_cast<float> (chordSemis[static_cast<std::size_t> (j - intervals)]) : 0.0f;
        for (int pc = 0; pc < 12; ++pc)
        {
            const int moved = diatonicShiftSemitones (pc, settings.steps + bendSteps + extra, asset->key);
            // (2026-11-25: with a chord, pulled on to its nearest note as far as the snap goes)
            const float pull = settings.chordPcs != 0 ? settings.snapStrength * static_cast<float> (nearestPcOffset (pc + moved + static_cast<int> (std::lround (semis)), settings.chordPcs))
                                                      : 0.0f;
            shiftByPitchClass[v][pc] = static_cast<float> (moved) + bendSemitones + semis + pull;
            shiftRatio[v][pc] = static_cast<float> (std::exp2 (static_cast<double> (shiftByPitchClass[v][pc]) / 12.0));
        }
        for (int pc = 12; pc < 16; ++pc)
            shiftRatio[v][pc] = 1.0f;
    }
}

void TileEngine::setBend (int extraSteps, float semitones) noexcept
{
    semitones = std::isfinite (semitones) ? std::clamp (semitones, -48.0f, 48.0f) : 0.0f;
    extraSteps = std::clamp (extraSteps, -48, 48);
    if (asset == nullptr || (extraSteps == bendSteps && semitones == bendSemitones))
        return;
    bendSteps = extraSteps;
    bendSemitones = semitones;
    shiftTables();
    forgetDeltas();
}

void TileEngine::setSnapStrength (float strength) noexcept
{
    strength = std::isfinite (strength) ? std::clamp (strength, 0.0f, 1.0f) : 0.0f;
    if (strength == settings.snapStrength)
        return;
    settings.snapStrength = strength;
    if (settings.chordPcs != 0 && asset != nullptr)
        shiftTables();  // (how far to the chord: the snap's)
    forgetDeltas();
    forgetMaterials();
}

void TileEngine::buildTune() noexcept
{
    tuneOn = false;
    if (asset != nullptr && tuneComb.size() == asset->numBins && tuneMask.size() >= static_cast<std::size_t> (asset->numBins) && settings.noiseTune > 0.0f
        && settings.tunePcs != 0)
    {
        tuneComb.setNotes (settings.tunePcs);  // (the same notes: nothing to work out)
        tuneOn = tuneComb.blend (tuneMask.data(), settings.noiseTune);
    }
}

void TileEngine::setNoiseTune (float strength, std::uint16_t pcs) noexcept
{
    strength = std::isfinite (strength) ? std::clamp (strength, 0.0f, 1.0f) : 0.0f;
    pcs = static_cast<std::uint16_t> (pcs & 0x0fffu);
    if (strength == settings.noiseTune && pcs == settings.tunePcs)
        return;
    settings.noiseTune = strength;
    settings.tunePcs = pcs;
    buildTune();
}

void TileEngine::setChordMap (std::uint16_t pcs) noexcept
{
    pcs = static_cast<std::uint16_t> (pcs & 0x0fffu);
    if (pcs == settings.chordPcs || asset == nullptr)
        return;
    settings.chordPcs = pcs;
    shiftTables();
    forgetDeltas();
    forgetMaterials();
}

void TileEngine::spawnTiles (Stream& stream, const GrainProgram& program, int m, int layer, const Band* band, int ahead) noexcept
{
    int kept = 0;  // drop tiles that have ended
    for (int i = 0; i < stream.count; ++i)
        if (stream.tiles[i].start + stream.tiles[i].length > m)
            stream.tiles[kept++] = stream.tiles[i];
    stream.count = kept;

    // (Written so that the default program, offset 0 and scales 1, gives the same numbers as
    // the main playhead's alone.) An output frame's middle sounds half a window after the frame
    // starts (synthesise: it is added from its window's start and a hop goes out at once), so a
    // tile reads where the playhead will be by then: the same moment of the source as the
    // time-domain grains at that time.
    const double framesPerSecond = static_cast<double> (asset->sampleRate) / asset->hop;
    const double spread = settings.spraySec * program.sprayScale * framesPerSecond;
    const double speed = settings.speed * program.speedScale;
    const double middle = asset->fftSize / (2.0 * asset->hop);  // frames
    while (stream.nextSpawn <= m)
    {
        Tile tile;
        tile.start = static_cast<int> (std::lround (stream.nextSpawn));
        tile.length = std::max (2, static_cast<int> (std::lround (tileFrames * (1.0 + uniform (-settings.tileJitter, settings.tileJitter)))));
        double playhead = (settings.startSec + program.offsetSec) * framesPerSecond + speed * (tile.start + middle);
        if (ahead != 0 || stream.shiftSec != 0.0)
            playhead += stream.shiftSec * framesPerSecond - speed * ahead;  // (stage 5d: a late band reads behind its clock)
        tile.source = static_cast<int> (std::lround (playhead + (spread > 0.0 ? uniform (-spread, spread) : 0.0)));
        tile.kept = program.keep >= 1.0f || uniform (0.0, 1.0) < program.keep;  // (no draw at 1)
        if (settings.randomSteps > 0)  // (no draw without)
        {
            const int r = settings.randomSteps;
            tile.variant = static_cast<std::uint8_t> (maxRandomSteps - r + std::min (2 * r, static_cast<int> (uniform (0.0, 2.0 * r + 1.0))));
        }
        // (stage 5d: its prism copies, each kept with the amount's chance; no draws without)
        if (const LayerParticle& q = particleOf (layer); q.prisms())
            for (int j = 0; j < std::min (static_cast<int> (settings.prismCopies[static_cast<std::size_t> (std::clamp (layer, 0, 15))]), particle::prismVoices (q.prism)); ++j)
                if (uniform (0.0, 1.0) < particle::prismKeep (q))
                    tile.copies = static_cast<std::uint8_t> (tile.copies | (1u << j));
        float px = 0.0f, pz = 0.0f;
        const GrainMotion motion = motionOf (layer).used();
        if (const GrainPlace& place = placeOf (layer); ! place.centred() || motion.on() || settings.well.on() || settings.room.on())  // (no draws for a centred cloud, nor one that does not spread)
        {
            px = place.x;
            pz = place.z;
            if (place.spread > 0.0f)
            {
                const double u = uniform (0.0, 1.0), v = uniform (0.0, 1.0);
                placement::point (place, u, v, px, pz);
            }
            tile.well = placement::wellPull (settings.well, px, pz);  // (stage 5e)
            if (motion.on() || tile.well > 0.0f)
            {
                // (stage 5b: worked out again at each of its frames)
                tile.moving = true;
                tile.offU = px - place.x;
                tile.offW = pz - place.z;
                tile.seed = placement::seedOf ((static_cast<std::uint64_t> (std::max (0, layer) + 1) << 32) ^ (band != nullptr ? static_cast<std::uint64_t> (band->lo) : 0u),
                                               static_cast<std::uint64_t> (m) + (1ull << 40));
            }
            tile.offU = px - place.x;  // (also the copies' offsets in theirs)
            tile.offW = pz - place.z;
            const placement::Mix mix = placement::mixAt (px, pz);
            tile.placed = true;
            tile.ll = mix.ll;
            tile.lr = mix.lr;
            tile.rl = mix.rl;
            tile.rr = mix.rr;
            tile.dark = mix.dark;
        }
        if (settings.room.on())  // (stage 5e: its sends where it is born, the glass's share out of it)
        {
            float dry = 1.0f;
            tile.sends = static_cast<std::uint8_t> (room::sendsAt (settings.room, px, pz, tile.send, dry));
            tile.ll *= dry;
            tile.lr *= dry;
            tile.rl *= dry;
            tile.rr *= dry;
        }
        if (stream.count < maxTilesPerStream)
            stream.tiles[stream.count++] = tile;
        else
            stream.tiles[0] = tile;  // not expected with overlap <= 4; keeps the newest
        if (particleSink != nullptr && band != nullptr && tile.kept)
        {
            Particle p;
            p.kind = Particle::Kind::tile;
            p.slot = particleSlot;
            p.layer = static_cast<std::int8_t> (layer);
            const double binHz = static_cast<double> (asset->sampleRate) / asset->fftSize;
            p.loHz = static_cast<float> (band->lo * binHz);
            p.hiHz = static_cast<float> (band->hi * binHz);
            p.sourceSec = static_cast<float> (tile.source / framesPerSecond);  // (frames centred on m x hop)
            p.spanSec = p.lengthSec = static_cast<float> (tile.length / framesPerSecond);
            p.gain = program.gain;
            p.x = px;
            p.z = pz;
            particleSink->add (p);
        }
        const double interval = std::clamp (tile.length / settings.overlap * uniform (0.8, 1.2), 1.0,
                                            static_cast<double> (tile.length));
        stream.nextSpawn += interval;
    }
}

const std::int16_t* TileEngine::regionDeltas (int srcM, int variant) noexcept
{
    const SlotAsset& a = *asset;
    const auto v = static_cast<std::size_t> (std::clamp (variant, 0, numTables - 1));
    // (the prism's tables after the random steps', prismSlots frames each)
    const bool prismTable = v >= static_cast<std::size_t> (numVariants);
    const auto slot = static_cast<std::size_t> (srcM & ((prismTable ? prismSlots : deltaSlots) - 1));
    const std::size_t entry = prismTable ? static_cast<std::size_t> (numVariants * deltaSlots) + (v - numVariants) * prismSlots + slot : v * deltaSlots + slot;
    std::int16_t* out = deltaCache.data() + entry * static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame));
    if (deltaFrame[v][slot] != srcM || ! regionCacheEnabled)
    {
        const std::uint32_t first = a.regionStart[static_cast<std::size_t> (srcM)];
        const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (srcM) + 1] - first);
        computeRegionDeltas (a.regionHz.data() + first, a.regionPc.data() + first, a.regionCorrection.data() + first,
                             count, shiftRatio[v], settings.snapStrength,
                             static_cast<float> (a.fftSize) / static_cast<float> (a.sampleRate), out);
        deltaFrame[v][slot] = srcM;
    }
    return out;
}

const std::int16_t* TileEngine::staticRegionDeltas (int srcM) noexcept
{
    const SlotAsset& a = *asset;
    const auto slot = static_cast<std::size_t> (srcM & (deltaSlots - 1));
    std::int16_t* out = staticDeltaCache.data() + slot * static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame));
    if (staticDeltaFrame[slot] != srcM || ! regionCacheEnabled)
    {
        const std::uint32_t first = a.regionStart[static_cast<std::size_t> (srcM)];
        const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (srcM) + 1] - first);
        computeRegionDeltas (a.regionHz.data() + first, zeroPc.data(), a.regionNoiseCorrection.data() + first, count, staticShiftRatio,
                             settings.noiseSnap, static_cast<float> (a.fftSize) / static_cast<float> (a.sampleRate), out);
        staticDeltaFrame[slot] = srcM;
    }
    return out;
}

void TileEngine::accumulateTile (int layer, const Band& band, const Tile& tile, int m, float envelopeShare, const GrainProgram& program,
                                 int clock, int copy) noexcept
{
    const SlotAsset& a = *asset;
    if (numRecords >= (copy >= 0 ? harmonicRecordLimit : recordFrame.size()))
        return;  // (a copy: the tiles still to come keep room for their own; the tiles always fit)
    // A layer on a playhead of its own reads nothing outside the sample, as its time-domain
    // grains (on the main playhead the first / last frame holds, as before stage 3).
    const int unclamped = tile.source + m - tile.start;
    if ((program.offsetSec != 0.0 || program.speedScale != 1.0) && (unclamped < 0 || unclamped >= a.numFrames))
        return;
    const int srcM = std::clamp (unclamped, 0, a.numFrames - 1);
    const float h = a.H[static_cast<std::size_t> (layer) * static_cast<std::size_t> (a.numFrames) + static_cast<std::size_t> (srcM)];
    const LayerParticle& particles = particleOf (layer);
    const float prismGain = particles.prisms() ? prismGainOf (layer) : 1.0f;  // (stage 5d: the layer and its copies)
    const float layerGain = program.gain * prismGain;
    const float gain = envelopeShare * h * h * (layerGain * layerGain);
    // (a copy: its own steps' table)
    const int variant = copy < 0 ? tile.variant
                      : particles.prism == PrismChord::chord ? numVariants + static_cast<int> (particle::prismIntervals.size()) + std::clamp (copy, 0, 2)
                                                             : numVariants + particle::prismTable (particle::prismSteps (particles.prism, copy));
    const std::uint32_t record = numRecords++;
    recordFrame[record] = srcM;
    recordVariant[record] = static_cast<std::uint8_t> (variant);
    const LayerMaterial& mat = materialOf (layer);
    const bool reworked = mat.on();  // (stage 5c)
    recordLayer[record] = static_cast<std::uint8_t> (layer);
    recordHarmonic[record] = reworked ? 1 : 0;
    const std::size_t materialAt = reworked ? materialFrame (layer, srcM) : 0;
    const bool withStatic = settings.withStatic && copy < 0;  // (a copy: the pitched share alone)
    // (stage 5e) its sends this frame (powers: the amplitude shares squared): where it was born,
    // or where it is now (moving, a copy)
    unsigned busMask = settings.room.on() ? tile.sends : 0u;
    float busScale[room::numSends] {};
    float busDark = tile.placed ? tile.dark : 0.0f;  // (the dark share placeTile applied: the sends without it)
    float hereDry = 1.0f;  // (where it is now: the glass's share out of it)
    const auto sendsHere = [&] (float x, float z) {
        float s[room::numSends] {};
        hereDry = 1.0f;
        busMask = settings.room.on() ? room::sendsAt (settings.room, x, z, s, hereDry) : 0u;
        for (int k = 0; k < room::numSends; ++k)
            busScale[k] = s[k] * s[k];
    };
    for (int k = 0; k < room::numSends; ++k)
        busScale[k] = tile.send[k] * tile.send[k];

    // 1. The tile's weighted powers over its band, in source bins: T = envelope share x H^2 x
    //    band weight x W^2 x |X|^2 (the magnitude plane already holds |X| / sum W H), its
    //    pitched part s^2 T and its static part (1 - s)^2 T.
    {
        const dsp::half* magL = a.magnitudeFrame (0, srcM) + band.lo;
        const dsp::half* magR = a.magnitudeFrame (1, srcM) + band.lo;
        const std::uint8_t* pitchedShare = a.pitchedShareFrame (srcM) + band.lo;
        const float* lw = layerWeights.data() + static_cast<std::size_t> (layer) * weightStride + band.weightOffset;
        float *tl = totalLeft.data(), *tr = totalRight.data(), *pl = pitchedLeft.data(), *pr = pitchedRight.data();
        float *sl = staticLeft.data(), *sr = staticRight.data();
        const int width = band.hi - band.lo;
        int i = 0;
#if GSS_HAVE_AVX2
        const __m256 g8 = _mm256_set1_ps (gain), shareScale = _mm256_set1_ps (1.0f / 255.0f), one = _mm256_set1_ps (1.0f);
        for (; i + 8 <= width; i += 8)
        {
            const __m256 g = _mm256_mul_ps (g8, _mm256_loadu_ps (lw + i));
            const __m256 ml = _mm256_cvtph_ps (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (magL + i)));
            const __m256 mr = _mm256_cvtph_ps (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (magR + i)));
            const __m256 s = _mm256_mul_ps (_mm256_cvtepi32_ps (_mm256_cvtepu8_epi32 (_mm_loadl_epi64 (reinterpret_cast<const __m128i*> (pitchedShare + i)))),
                                            shareScale);
            const __m256 tL = _mm256_mul_ps (g, _mm256_mul_ps (ml, ml)), tR = _mm256_mul_ps (g, _mm256_mul_ps (mr, mr));
            const __m256 s2 = _mm256_mul_ps (s, s), rest = _mm256_sub_ps (one, s), rest2 = _mm256_mul_ps (rest, rest);
            _mm256_storeu_ps (pl + i, _mm256_mul_ps (tL, s2));
            _mm256_storeu_ps (pr + i, _mm256_mul_ps (tR, s2));
            if (withStatic)
            {
                _mm256_storeu_ps (tl + i, tL);
                _mm256_storeu_ps (tr + i, tR);
                _mm256_storeu_ps (sl + i, _mm256_mul_ps (tL, rest2));
                _mm256_storeu_ps (sr + i, _mm256_mul_ps (tR, rest2));
            }
        }
#endif
        for (; i < width; ++i)
        {
            const float g = gain * lw[i];
            const float ml = dsp::halfToFloat (magL[i]), mr = dsp::halfToFloat (magR[i]);
            const float s = static_cast<float> (pitchedShare[i]) * (1.0f / 255.0f), s2 = s * s, rest2 = (1.0f - s) * (1.0f - s);
            tl[i] = g * (ml * ml);
            tr[i] = g * (mr * mr);
            pl[i] = tl[i] * s2;
            pr[i] = tr[i] * s2;
            sl[i] = tl[i] * rest2;
            sr[i] = tr[i] * rest2;
        }
        // The tonal / noise balance: each share at its gain, and where they coincide (unmoved)
        // their amplitudes added at theirs. The material's strip (stage 5c): each region's
        // pitched share at its gain too, the unpitched share at the strip's.
        const float gpBase = settings.pitchedGain, gsBase = settings.staticGain;
        const bool stripping = reworked && mat.strips();
        const float stripNoise = stripping ? material::stripNoise (mat.strip, mat.stripAmount) : 1.0f;
        const std::uint32_t frameFirst = a.regionStart[static_cast<std::size_t> (srcM)];
        const int frameCount = static_cast<int> (a.regionStart[static_cast<std::size_t> (srcM) + 1] - frameFirst);
        const std::uint16_t* frameLo = a.regionLo.data() + frameFirst;
        int region = stripping ? static_cast<int> (std::upper_bound (frameLo, frameLo + frameCount, static_cast<std::uint16_t> (band.lo)) - frameLo) - 1 : 0;
        if (gpBase != 1.0f || gsBase != 1.0f || stripping)
            for (int j = 0; j < width; ++j)
            {
                float gp = gpBase, gs = gsBase;
                if (stripping)
                {
                    while (region + 1 < frameCount && static_cast<int> (frameLo[region + 1]) <= band.lo + j)
                        ++region;
                    gp *= materialGain[materialAt + static_cast<std::size_t> (std::max (0, region))];
                    gs *= stripNoise;
                }
                const float s = static_cast<float> (pitchedShare[j]) * (1.0f / 255.0f);
                const float both = gp * s + gs * (1.0f - s), whole = both * both, p2 = gp * gp, s2 = gs * gs;
                const float totalL = tl[j], totalR = tr[j];
                tl[j] = totalL * whole;
                tr[j] = totalR * whole;
                pl[j] *= p2;
                pr[j] *= p2;
                sl[j] *= s2;
                sr[j] *= s2;
                if (! withStatic)
                {
                    tl[j] = totalL;  // (unused without the static share)
                    tr[j] = totalR;
                }
            }
        // (stage 5d: a copy in its own cloud, at the tile's offset from the layer's centre)
        const GrainPlace centre = copy >= 0 ? particle::prismPlace (placeOf (layer), particles, copy) : placeOf (layer);
        if ((tile.placed || copy >= 0) && tile.moving)
        {
            // (stage 5b: where it is at this frame; its band's place along frequency, spectral)
            const double hopSec = static_cast<double> (a.hop) / a.sampleRate;
            const auto q = static_cast<std::size_t> (&band - bands.data());
            const float here = q < spectralPlaces.size() ? spectralPlaces[q] : 0.5f;
            float x = 0.0f, z = 0.0f, darken = 0.0f;
            placement::moveAt (centre, motionOf (layer).used(), clock * hopSec, (m - tile.start) * hopSec, tile.length * hopSec, tile.offU, tile.offW, here,
                               tile.seed, x, z, darken);
            float fade = 1.0f;
            if (tile.well > 0.0f)
            {
                // (stage 5e: pulled towards the well, fading)
                const double f = static_cast<double> (m - tile.start) / std::max (1, tile.length);
                placement::wellPoint (settings.well, tile.well, f, x, z);
                fade = placement::wellFade (tile.well, f);
            }
            sendsHere (x, z);
            placement::Mix mix = placement::movedMix (x, z, darken);
            busDark = mix.dark;
            mix.ll *= fade * hereDry;
            mix.lr *= fade * hereDry;
            mix.rl *= fade * hereDry;
            mix.rr *= fade * hereDry;
            Tile now = tile;
            now.ll = mix.ll;
            now.lr = mix.lr;
            now.rl = mix.rl;
            now.rr = mix.rr;
            now.dark = mix.dark;
            placeTile (now, srcM, band.lo, width, copy >= 0);
        }
        else if (copy >= 0)
        {
            const auto reflect = [] (float v, float lo, float hi) {
                for (int i = 0; i < 4 && (v < lo || v > hi); ++i)
                    v = v < lo ? 2.0f * lo - v : 2.0f * hi - v;
                return std::clamp (v, lo, hi);
            };
            const float cx = reflect (centre.x + tile.offU, -1.0f, 1.0f), cz = reflect (centre.z + tile.offW, 0.0f, 1.0f);
            sendsHere (cx, cz);
            const placement::Mix mix = placement::mixAt (cx, cz);
            busDark = mix.dark;
            Tile now = tile;
            now.ll = mix.ll * hereDry;
            now.lr = mix.lr * hereDry;
            now.rl = mix.rl * hereDry;
            now.rr = mix.rr * hereDry;
            now.dark = mix.dark;
            placeTile (now, srcM, band.lo, width, true);
        }
        else if (tile.placed)
            placeTile (tile, srcM, band.lo, width);
    }

    // 2. Runs: neighbouring regions with the same move. A moved run adds its pitched part at the
    //    moved bins and, for the owner, its static part where it was; an unmoved run adds the
    //    whole power for the owner (pitched and static coincide), else only the pitched part.
    const std::uint32_t first = a.regionStart[static_cast<std::size_t> (srcM)];
    const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (srcM) + 1] - first);
    if (count <= 0)
        return;
    const std::uint16_t* lo = a.regionLo.data() + first;
    // (the material's moves for the band's regions, and the one after them the loops look at)
    const int bandFirst = static_cast<int> (std::upper_bound (lo, lo + count, static_cast<std::uint16_t> (band.lo)) - lo) - 1;
    const int bandEnd = static_cast<int> (std::lower_bound (lo, lo + count, static_cast<std::uint16_t> (std::min (band.hi, 65535))) - lo);
    if (reworked)
        materialMoves (materialAt, srcM, std::max (0, bandFirst), std::min (count, bandEnd + 1), variant);
    const std::int16_t* deltas = reworked ? materialDeltas.data() : regionDeltas (srcM, variant);
    // Each accumulation, and its share into the sends' spectra (stage 5e).
    const auto acc = [&] (const RegionRun* runs, int numRuns, const float* tl, const float* tr, std::uint32_t rec, bool markStatic = false) {
        accumulateRuns (runs, numRuns, tl, tr, band.lo, rec, powerLeft.data(), powerRight.data(), loudest.data(), winPayload.data(), markStatic);
        if (busMask == 0u)
            return;
        const float keep = 1.0f - busDark;
        const unsigned mask = busMask & room::activeSends (settings.room);
        busUsed |= mask;
        for (int r = 0; r < numRuns; ++r)
            for (int b = runs[r].lo; b < runs[r].hi; ++b)
            {
                const auto o = static_cast<std::size_t> (b + runs[r].delta);
                const auto bin = static_cast<std::size_t> (b);
                const float tone = busDark > 0.0f ? keep * keep + 2.0f * busDark * keep * darkRe[bin] + busDark * busDark * darkPower[bin] : 1.0f;
                const float inv = 1.0f / std::max (tone, 1.0e-6f);
                const float vl = tl[b - band.lo] * inv, vr = tr[b - band.lo] * inv;
                for (int k = 0; k < room::numSends; ++k)
                    if ((mask >> k) & 1u)
                    {
                        busLeft[k][o] += vl * busScale[k];
                        busRight[k][o] += vr * busScale[k];
                    }
            }
    };
    // The exciter (stage 5c): each strong region's peak (+-3 bins, in the band) added again at
    // its in-key harmonics, each a record of its own.
    const auto excite = [&] {
        if (! reworked || ! mat.excites())
            return;
        const int top = material::harmonics (mat.excite);
        const float sr = static_cast<float> (a.sampleRate), invBinHz = static_cast<float> (a.fftSize) / sr, limit = 0.475f * sr;
        const float bendRatio = std::exp2 (bendSemitones / 12.0f);
        for (int r = std::max (0, bandFirst); r < std::min (count, bandEnd); ++r)
        {
            if (materialStrong[materialAt + static_cast<std::size_t> (r)] == 0)
                continue;
            const std::size_t abs = first + static_cast<std::size_t> (r);
            const float hz = a.regionHz[abs];
            const int peak = static_cast<int> (std::nearbyint (hz * invBinHz));
            const int from = std::max ({ static_cast<int> (lo[r]), peak - 3, band.lo });
            const int to = std::min ({ r + 1 < count ? static_cast<int> (lo[r + 1]) : a.numBins, peak + 4, band.hi });
            if (from >= to)
                continue;
            const float outHz = materialOutHz (materialAt, abs, r, variant);
            for (int h = 2; h <= top; ++h)
            {
                if (! (outHz * static_cast<float> (h) < limit))
                    break;
                const float up = material::harmonicHz (outHz, h, settings.snapStrength, bendRatio, a.key, limit, mat.chordPcs);
                if (up <= 0.0f)
                    continue;
                const int d = static_cast<int> (std::nearbyint (std::clamp ((up - hz) * invBinHz, -32767.0f, 32767.0f)));
                if (from + d < 0 || to + d > a.numBins)
                    continue;
                if (numRecords >= harmonicRecordLimit)
                    return;  // (the tiles still to come keep room for their own)
                const std::uint32_t rec = numRecords++;
                recordFrame[rec] = srcM;
                recordVariant[rec] = static_cast<std::uint8_t> (variant);
                recordLayer[rec] = static_cast<std::uint8_t> (layer);
                recordHarmonic[rec] = static_cast<std::uint8_t> (h);
                const float g = material::harmonicGain (h, mat.excite), g2 = g * g;
                for (int b = from; b < to; ++b)
                {
                    exciteLeft[static_cast<std::size_t> (b - band.lo)] = pitchedLeft[static_cast<std::size_t> (b - band.lo)] * g2;
                    exciteRight[static_cast<std::size_t> (b - band.lo)] = pitchedRight[static_cast<std::size_t> (b - band.lo)] * g2;
                }
                const RegionRun run { from, to, d };
                acc (&run, 1, exciteLeft.data(), exciteRight.data(), rec);
            }
        }
    };
    // (2026-11-26) Tune noise: the unpitched share's powers through the comb where they land (a
    // run's bins moved by its delta); where the shares coincide, their amplitudes added with the
    // unpitched one tuned: (sqrt pitched + sqrt static x comb)^2, which is the whole power untuned.
    const bool tune = tuneOn && withStatic;
    const auto tunedStatic = [&] (const RegionRun* runs, int numRuns) {
        for (int r = 0; r < numRuns; ++r)
            for (int b = runs[r].lo; b < runs[r].hi; ++b)
            {
                const auto j = static_cast<std::size_t> (b - band.lo);
                const float g = tuneMask[static_cast<std::size_t> (b + runs[r].delta)], g2 = g * g;
                tuneLeft[j] = staticLeft[j] * g2;
                tuneRight[j] = staticRight[j] * g2;
            }
    };
    const auto tunedTotal = [&] (const RegionRun* runs, int numRuns) {
        for (int r = 0; r < numRuns; ++r)
            for (int b = runs[r].lo; b < runs[r].hi; ++b)
            {
                const auto j = static_cast<std::size_t> (b - band.lo);
                const float g = tuneMask[static_cast<std::size_t> (b + runs[r].delta)];
                const float l = std::sqrt (pitchedLeft[j]) + std::sqrt (staticLeft[j]) * g, rr = std::sqrt (pitchedRight[j]) + std::sqrt (staticRight[j]) * g;
                tuneLeft[j] = l * l;
                tuneRight[j] = rr * rr;
            }
    };
    int numMoved = 0, numStill = 0, numStatic = 0;
    auto append = [] (std::vector<RegionRun>& list, int& n, int b0, int b1) {
        if (n > 0 && list[static_cast<std::size_t> (n) - 1].hi == b0)
            list[static_cast<std::size_t> (n) - 1].hi = b1;  // contiguous: one longer run
        else
            list[static_cast<std::size_t> (n++)] = { b0, b1, 0 };
    };
    // Last region starting at or before the band's first bin (regions start at bin 0).
    int i = static_cast<int> (std::upper_bound (lo, lo + count, static_cast<std::uint16_t> (band.lo)) - lo) - 1;
    if (movesStatic() && withStatic)
    {
        // The unpitched share moves too: where both shares make the same move they coincide
        // (their whole power there), else each goes its own way.
        const std::int16_t* moves = staticRegionDeltas (srcM);
        int numTogether = 0, numStaticMoved = 0;
        const auto clip = [&a] (int from, int to, int d, RegionRun& run) {
            run = { std::max (from, -d), std::min (to, a.numBins - d), d };
            return run.lo < run.hi;
        };
        while (i < count && lo[i] < band.hi)
        {
            const int d = deltas[i], e = moves[i];
            int j = i + 1;
            while (j < count && deltas[j] == d && moves[j] == e && lo[j] < band.hi)
                ++j;
            const int from = std::max (band.lo, static_cast<int> (lo[i]));
            const int to = std::min (band.hi, j < count ? static_cast<int> (lo[j]) : a.numBins);
            if (d == e)
            {
                if (clip (from, to, d, togetherRuns[static_cast<std::size_t> (numTogether)]))
                    ++numTogether;
            }
            else
            {
                if (clip (from, to, d, movedRuns[static_cast<std::size_t> (numMoved)]))
                    ++numMoved;
                if (clip (from, to, e, staticMovedRuns[static_cast<std::size_t> (numStaticMoved)]))
                    ++numStaticMoved;
            }
            i = j;
        }
        acc (movedRuns.data(), numMoved, pitchedLeft.data(), pitchedRight.data(), record);
        if (tune)
        {
            tunedTotal (togetherRuns.data(), numTogether);
            acc (togetherRuns.data(), numTogether, tuneLeft.data(), tuneRight.data(), record);
            tunedStatic (staticMovedRuns.data(), numStaticMoved);
            acc (staticMovedRuns.data(), numStaticMoved, tuneLeft.data(), tuneRight.data(), record);
        }
        else
        {
            acc (togetherRuns.data(), numTogether, totalLeft.data(), totalRight.data(), record);
            acc (staticMovedRuns.data(), numStaticMoved, staticLeft.data(), staticRight.data(), record);
        }
        excite();
        return;
    }
    while (i < count && lo[i] < band.hi)
    {
        const int d = deltas[i];
        int j = i + 1;
        while (j < count && deltas[j] == d && lo[j] < band.hi)
            ++j;
        const int from = std::max (band.lo, static_cast<int> (lo[i]));
        const int to = std::min (band.hi, j < count ? static_cast<int> (lo[j]) : a.numBins);
        if (d == 0)
            append (stillRuns, numStill, from, to);
        else
        {
            const int b0 = std::max (from, -d), b1 = std::min (to, a.numBins - d);
            if (b0 < b1)
                movedRuns[static_cast<std::size_t> (numMoved++)] = { b0, b1, d };
            if (withStatic)
                append (staticRuns, numStatic, from, to);
        }
        i = j;
    }
    acc (movedRuns.data(), numMoved, pitchedLeft.data(), pitchedRight.data(), record);
    if (tune)
    {
        tunedTotal (stillRuns.data(), numStill);
        acc (stillRuns.data(), numStill, tuneLeft.data(), tuneRight.data(), record);
        tunedStatic (staticRuns.data(), numStatic);
        acc (staticRuns.data(), numStatic, tuneLeft.data(), tuneRight.data(), record, true);
    }
    else
    {
        acc (stillRuns.data(), numStill, withStatic ? totalLeft.data() : pitchedLeft.data(), withStatic ? totalRight.data() : pitchedRight.data(), record);
        if (withStatic)
            acc (staticRuns.data(), numStatic, staticLeft.data(), staticRight.data(), record, true);
    }
    excite();
}

void TileEngine::placeTile (const Tile& tile, int srcM, int bandLo, int width, bool pitchedOnly) noexcept
{
    // Each share's left and right powers as the matrix would mix the amplitudes: left out =
    // ll^2 L + lr^2 R + 2 ll lr sqrt (L R) cos (phase difference), and so on; then the dark share
    // as the power of its response, |1 - d + d H|^2.
    const SlotAsset& a = *asset;
    const std::uint16_t* phaseL = a.phaseFrame (0, srcM) + bandLo;
    const std::uint16_t* phaseR = a.phaseFrame (1, srcM) + bandLo;
    const float d = tile.dark, keep = 1.0f - d;
    const float cl = 2.0f * tile.ll * tile.lr, cr = 2.0f * tile.rl * tile.rr;
    const float ll2 = tile.ll * tile.ll, lr2 = tile.lr * tile.lr, rl2 = tile.rl * tile.rl, rr2 = tile.rr * tile.rr;
    constexpr int dropBits = 16 - phaseTableBits;
    float* pairs[3][2] = { { pitchedLeft.data(), pitchedRight.data() }, { totalLeft.data(), totalRight.data() },
                           { staticLeft.data(), staticRight.data() } };
    const int used = settings.withStatic && ! pitchedOnly ? 3 : 1;  // (without the static share only the pitched part is added)
    for (int j = 0; j < width; ++j)
    {
        const auto bin = static_cast<std::size_t> (bandLo + j);
        const auto diff = static_cast<unsigned> (static_cast<std::uint16_t> (phaseL[j] - phaseR[j]));
        const float coherence = phaseTable[((diff + (1u << (dropBits - 1))) >> dropBits) & ((1u << phaseTableBits) - 1)].real();
        const float tone = d > 0.0f ? keep * keep + 2.0f * d * keep * darkRe[bin] + d * d * darkPower[bin] : 1.0f;
        for (int q = 0; q < used; ++q)
        {
            float* const* pair = pairs[q];
            const float l = pair[0][j], r = pair[1][j];
            const float cross = std::sqrt (l * r) * coherence;
            pair[0][j] = std::max (0.0f, ll2 * l + lr2 * r + cl * cross) * tone;
            pair[1][j] = std::max (0.0f, rl2 * l + rr2 * r + cr * cross) * tone;
        }
    }
}

void TileEngine::renderFrame (float* outLeft, float* outRight, float* const* sendOut) noexcept
{
    beginFrame();
    continueFrame (outLeft, outRight, sendOut, 1.0);
}

bool TileEngine::continueFrame (float* outLeft, float* outRight, float* const* sendOut, double upTo) noexcept
{
    const bool whole = ! (upTo < 1.0);
    const std::int64_t until = whole ? workTotal : static_cast<std::int64_t> (std::ceil (std::max (0.0, upTo) * static_cast<double> (workTotal)));
    while (frameStage != FrameStage::none && (whole || workDone < until))
        switch (frameStage)
        {
            case FrameStage::bands:  bandStep(); break;
            case FrameStage::phases: phaseStep(); break;
            case FrameStage::left:   leftStep(); break;
            case FrameStage::right:  rightStep (outLeft, outRight); break;
            case FrameStage::sends:  sendStep (sendOut); break;
            case FrameStage::end:    endStep(); break;
            case FrameStage::none:   break;
        }
    return frameStage == FrameStage::none;
}

void TileEngine::beginFrame() noexcept
{
    busUsed = 0;
    if (settings.room.on())  // (stage 5e: the sends of the objects that are on)
        for (int k = 0; k < room::numSends; ++k)
            if ((room::activeSends (settings.room) >> k) & 1u)
            {
                std::fill (busLeft[k].begin(), busLeft[k].end(), 0.0f);
                std::fill (busRight[k].begin(), busRight[k].end(), 0.0f);
            }
    frameM = frameIndex++;
    std::fill (powerLeft.begin(), powerLeft.end(), 0.0f);
    std::fill (powerRight.begin(), powerRight.end(), 0.0f);
    std::fill (loudest.begin(), loudest.end(), 0.0f);
    std::fill (winPayload.begin(), winPayload.end(), 0u);
    numRecords = 1;
    // The steps to come, and their work together (see the header).
    stepLayer = stepSend = 0;
    stepBand = 0;
    workUnit = 0;
    for (const Band& band : bands)
        workUnit += std::max (1, band.hi - band.lo);
    workUnit = std::max<std::int64_t> (1, workUnit);
    workTotal = 3 * workUnit + endWork();
    for (int layer = 0; layer < settings.numLayers; ++layer)
        for (std::size_t q = 0; q < bands.size(); ++q)
            workTotal += bandWork (layer, q);
    for (int k = 0; k < room::numSends; ++k)
        workTotal += sendWork (k);
    workDone = 0;
    frameStage = FrameStage::bands;
}

// One band of one layer. Layers are independent clouds, so their powers add; within a band the
// active tiles are averaged with their envelopes as weights; the loudest contribution at a bin
// provides that bin's phase.
void TileEngine::bandStep() noexcept
{
    if (stepLayer >= settings.numLayers || bands.empty())
    {
        frameStage = FrameStage::phases;
        return;
    }
    const int layer = stepLayer, m = frameM;
    const std::size_t q = stepBand;
    if (++stepBand >= bands.size())
    {
        stepBand = 0;
        ++stepLayer;
    }
    workDone += bandWork (layer, q);
    const GrainProgram& program = programOf (layer, q);
    const bool muted = program.gain <= 0.0f;
    Stream& stream = streams[static_cast<std::size_t> (layer) * maxBandsPerLayout + q];
    // (stage 5d: a band late by its dispersion runs on its own clock, from its entry, reading
    // as far behind as its lag)
    const auto at = static_cast<std::size_t> (layer) * maxBandsPerLayout + q;
    const int local = m - bandEntry[at];
    if (local < 0)
        return;
    spawnTiles (stream, program, local, layer, muted ? nullptr : &bands[q], bandLag[at] - bandEntry[at]);
    if (muted)
        return;  // its tiles drawn all the same (the others' do not change), not rendered
    float env[maxTilesPerStream];
    float total = 0.0f;
    for (int i = 0; i < stream.count; ++i)
    {
        const Tile& tile = stream.tiles[i];
        const double arg = pi * (local - tile.start + 1) / (tile.length + 1);
        env[i] = tile.start <= local ? static_cast<float> (std::sin (arg) * std::sin (arg)) : 0.0f;
        total += env[i];  // a tile not kept (A/B) weighs in the average all the same, adding nothing:
        if (! tile.kept)  // the band's share of the power is its kept tiles' (as each tile picking A or B)
            env[i] = 0.0f;
    }
    if (total <= 0.0f)
        return;
    for (int i = 0; i < stream.count; ++i)
        if (env[i] > 0.0f)
        {
            const Tile& tile = stream.tiles[i];
            accumulateTile (layer, bands[q], tile, local, env[i] / total, program, m);
            for (int j = 0; tile.copies != 0 && j < particle::maxPrismVoices; ++j)  // (stage 5d: its prism copies)
                if ((tile.copies >> j) & 1u)
                    accumulateTile (layer, bands[q], tile, local, env[i] / total, program, m, j);
        }
}

std::size_t TileEngine::regionOf (int srcM, int srcBin) const noexcept
{
    const SlotAsset& a = *asset;
    const std::uint16_t* lo = a.regionLo.data();
    const std::uint32_t first = a.regionStart[static_cast<std::size_t> (srcM)];
    const std::uint32_t last = a.regionStart[static_cast<std::size_t> (srcM) + 1];
    return static_cast<std::size_t> (std::upper_bound (lo + first, lo + last, static_cast<std::uint16_t> (srcBin)) - lo) - 1;
}

float TileEngine::peakOutHz (int srcM, int srcBin, bool unshifted, int variant) const noexcept
{
    const SlotAsset& a = *asset;
    const std::size_t r = regionOf (srcM, srcBin);
    const int pc = a.regionPc[r];
    if (unshifted || pc < 0 || pc >= 12)
    {
        // Its measured frequency, or the bin's own where nothing was measured (the stay-put
        // regions outside the analysis band, frames without peaks).
        const float hz = a.regionHz[r];
        return hz > 0.0f ? hz : static_cast<float> (srcBin) * static_cast<float> (a.sampleRate) / static_cast<float> (a.fftSize);
    }
    const float semis = settings.snapStrength * dsp::halfToFloat (a.regionCorrection[r])
                      + shiftByPitchClass[std::clamp (variant, 0, numTables - 1)][pc];
    return a.regionHz[r] * dsp::fastExp2 (semis / 12.0f);
}

float TileEngine::outHzOf (std::uint32_t record, int srcBin, bool unshifted) noexcept
{
    const int srcM = recordFrame[record];
    const int variant = recordVariant[record];
    const int harmonic = recordHarmonic[record];
    if (harmonic == 0 || unshifted)
        return peakOutHz (srcM, srcBin, unshifted, variant);
    const SlotAsset& a = *asset;
    const std::size_t r = regionOf (srcM, srcBin);
    const int index = static_cast<int> (r - a.regionStart[static_cast<std::size_t> (srcM)]);
    const std::size_t at = materialFrame (recordLayer[record], srcM);
    const float outHz = materialOutHz (at, r, index, variant);
    if (harmonic < 2)
        return outHz;
    const float sr = static_cast<float> (a.sampleRate);
    const float up = material::harmonicHz (outHz, harmonic, settings.snapStrength, std::exp2 (bendSemitones / 12.0f), a.key, 0.475f * sr,
                                           materialOf (recordLayer[record]).chordPcs);
    return up > 0.0f ? up : outHz * static_cast<float> (harmonic);
}

std::complex<float> TileEngine::phasor (int channel, int srcM, int srcBin) const noexcept
{
    constexpr int dropBits = 16 - phaseTableBits;
    const unsigned p = asset->phaseFrame (channel, srcM)[srcBin];
    return phaseTable[((p + (1u << (dropBits - 1))) >> dropBits) & ((1u << phaseTableBits) - 1)];
}

// The frame's magnitudes and phases.
void TileEngine::phaseStep() noexcept
{
    const SlotAsset& a = *asset;
    const int nb = a.numBins;
    const double hopSeconds = static_cast<double> (a.hop) / a.sampleRate;
    double framePower = 0.0;
    for (std::size_t bi = 0; bi < static_cast<std::size_t> (nb); ++bi)
    {
        combined[bi] = std::sqrt (powerLeft[bi] + powerRight[bi]);
        magLeft[bi] = std::sqrt (powerLeft[bi]);
        magRight[bi] = std::sqrt (powerRight[bi]);
        framePower += static_cast<double> (powerLeft[bi]) + powerRight[bi];
    }
    // Identity phase locking: each output peak advances by its source frequency (times the
    // shift ratio); bins of its region that come from the same tile keep their source phase
    // relative to the peak. Regions end at the lowest bin before the next peak.
    int peak = -1;
    for (int i = 1; i < nb - 1; ++i)
        if (isPeak (combined, i))
        {
            peak = i;
            break;
        }
    int b = 0;
    while (b < nb)
    {
        int end = nb, nextPeak = -1;
        if (peak >= 0)
        {
            for (int i = peak + 1; i < nb - 1; ++i)
                if (isPeak (combined, i))
                {
                    nextPeak = i;
                    break;
                }
            if (nextPeak > 0)
            {
                end = peak + 1;
                for (int i = peak + 1; i <= nextPeak; ++i)
                    if (combined[static_cast<std::size_t> (i)] < combined[static_cast<std::size_t> (end)])
                        end = i;
            }
        }
        std::complex<float> offset (1.0f, 0.0f);
        std::uint32_t peakRecord = 0;
        if (peak >= 0 && winPayload[static_cast<std::size_t> (peak)] != 0)
        {
            const auto p = static_cast<std::size_t> (peak);
            peakRecord = recordOf (winPayload[p]);
            const int srcM = recordFrame[peakRecord];
            const int srcBin = peak - deltaOf (winPayload[p]);
            const bool leftLoud = dsp::halfToFloat (a.magnitudeFrame (0, srcM)[srcBin])
                               >= dsp::halfToFloat (a.magnitudeFrame (1, srcM)[srcBin]);
            // One hop's rotation at the peak's output frequency, from the phase table. A static
            // share stayed put while its region moved: its own frequency.
            const double turns = outHzOf (peakRecord, srcBin, isStatic (winPayload[p])) * hopSeconds;
            const auto step = static_cast<std::uint32_t> ((turns - std::floor (turns)) * static_cast<double> (phaseTable.size()) + 0.5);
            const auto advance = phaseTable[step & static_cast<std::uint32_t> (phaseTable.size() - 1)];
            offset = unit ((leftLoud ? prevLeft[p] : prevRight[p]) * advance) * std::conj (phasor (leftLoud ? 0 : 1, srcM, srcBin));
        }
        for (int i = b; i < end; ++i)
        {
            const auto bi = static_cast<std::size_t> (i);
            std::complex<float> ul, ur;
            if (peakRecord != 0 && recordOf (winPayload[bi]) == peakRecord)
            {
                const int srcM = recordFrame[peakRecord];
                const int srcBin = i - deltaOf (winPayload[bi]);
                ul = offset * phasor (0, srcM, srcBin);
                ur = offset * phasor (1, srcM, srcBin);
            }
            else
            {
                ul = prevLeft[bi] * binAdvance[bi];
                ur = prevRight[bi] * binAdvance[bi];
            }
            prevLeft[bi] = ul;
            prevRight[bi] = ur;
            specLeft[bi] = ul * magLeft[bi];
            specRight[bi] = ur * magRight[bi];
        }
        b = end;
        peak = nextPeak;
    }
    stepPower = framePower;
    workDone += workUnit;
    frameStage = FrameStage::left;
}

// Inverse FFT, synthesis window, overlap-add: Hann x Hann summed over the overlapping frames is
// 0.375 n / hop (1.5 at 75 % overlap).
void TileEngine::leftStep() noexcept
{
    const int n = asset->fftSize;
    fft->inverse (specLeft.data(), timeBuffer.data());
    for (int i = 0; i < n; ++i)
        olaLeft[static_cast<std::size_t> (i)] += timeBuffer[static_cast<std::size_t> (i)] * window[static_cast<std::size_t> (i)];
    workDone += workUnit;
    frameStage = FrameStage::right;
}

// The right channel's, then the make-up gain and the hop out.
void TileEngine::rightStep (float* outLeft, float* outRight) noexcept
{
    const SlotAsset& a = *asset;
    const int n = a.fftSize, hop = a.hop;
    const float norm = static_cast<float> (hop) / (0.375f * static_cast<float> (n));
    const double framePower = stepPower;
    fft->inverse (specRight.data(), timeBuffer.data());
    for (int i = 0; i < n; ++i)
        olaRight[static_cast<std::size_t> (i)] += timeBuffer[static_cast<std::size_t> (i)] * window[static_cast<std::size_t> (i)];
    // The make-up gain (see the header). Frames that follow on from each other reproduce the
    // signal their spectra came from: a hop then holds 2 hop / (0.375 n^2) of a frame's power
    // (one-sided spectra, the inverse FFT dividing by n). The hop out now holds the first
    // segment of this frame, the second of the one before, and so on.
    for (std::size_t j = recentPower.size() - 1; j > 0; --j)
        recentPower[j] = recentPower[j - 1];
    recentPower[0] = framePower;
    double framesPower = 0.0, quietest = recentPower[0], strongest = recentPower[0];
    for (std::size_t j = 0; j < recentPower.size(); ++j)
    {
        framesPower += segmentWeight[j] * recentPower[j];
        quietest = std::min (quietest, recentPower[j]);
        strongest = std::max (strongest, recentPower[j]);
    }
    const double expected = framesPower * 2.0 * hop / (0.375 * static_cast<double> (n) * n);
    const bool comparable = frameIndex >= static_cast<int> (recentPower.size()) && quietest >= 0.1 * strongest;
    double hopEnergy = 0.0;
    for (int i = 0; i < hop; ++i)
    {
        const double l = olaLeft[static_cast<std::size_t> (i)] * norm, r = olaRight[static_cast<std::size_t> (i)] * norm;
        hopEnergy += l * l + r * r;
    }
    float target = makeUp ? synthGain : 1.0f;
    if (makeUp && comparable && expected > 1e-30 && hopEnergy > 1e-30)
    {
        if (synthMeasured <= 0.0)
        {
            synthMeasured = 3.0 * hopEnergy;  // the last note's ratio (or none) as three hops of evidence
            synthExpected = 3.0 * hopEnergy * (lastRatio > 0.0 ? lastRatio : 1.0);
        }
        const double decay = std::exp (-static_cast<double> (hop) / (0.3 * a.sampleRate));
        synthMeasured = decay * synthMeasured + hopEnergy;
        synthExpected = decay * synthExpected + expected;
        lastRatio = synthExpected / synthMeasured;
        target = static_cast<float> (std::clamp (std::sqrt (lastRatio), 1.0, 2.0));
    }
    const float step = (target - synthGain) / static_cast<float> (hop);
    for (int i = 0; i < hop; ++i)
    {
        const float g = (synthGain + step * static_cast<float> (i + 1)) * norm;
        outLeft[i] += olaLeft[static_cast<std::size_t> (i)] * g;
        outRight[i] += olaRight[static_cast<std::size_t> (i)] * g;
    }
    gainStep = step;
    gainTarget = target;
    workDone += workUnit;
    frameStage = FrameStage::sends;
}

// (stage 5e) One send: its spectrum with this frame's phases (the output's), overlap-added and
// scaled as the output.
void TileEngine::sendStep (float* const* sendOut) noexcept
{
    if (stepSend >= room::numSends)
    {
        frameStage = FrameStage::end;
        return;
    }
    const int k = stepSend++;
    workDone += sendWork (k);
    const SlotAsset& a = *asset;
    const int nb = a.numBins, n = a.fftSize, hop = a.hop;
    const float norm = static_cast<float> (hop) / (0.375f * static_cast<float> (n));
    const float step = gainStep;
    // (a send some tile went to: its spectrum this frame; its tail out until the overlap-add is empty)
    const bool used = ((busUsed >> k) & 1u) != 0u;
    if (used)
        busLive[static_cast<std::size_t> (k)] = n / hop + 1;
    else if (busLive[static_cast<std::size_t> (k)] <= 0)
        return;
    else
        --busLive[static_cast<std::size_t> (k)];
    const std::vector<float>* power[2] = { &busLeft[k], &busRight[k] };
    const std::vector<std::complex<float>>* unit[2] = { &prevLeft, &prevRight };
    for (int c = 0; c < 2; ++c)
    {
        float* o = busOla[k][c].data();
        if (used)
        {
            for (std::size_t bi = 0; bi < static_cast<std::size_t> (nb); ++bi)
                specLeft[bi] = (*unit[c])[bi] * std::sqrt ((*power[c])[bi]);
            fft->inverse (specLeft.data(), timeBuffer.data());
            for (int i = 0; i < n; ++i)
                o[i] += timeBuffer[static_cast<std::size_t> (i)] * window[static_cast<std::size_t> (i)];
        }
        if (sendOut != nullptr && sendOut[2 * k + c] != nullptr)
            for (int i = 0; i < hop; ++i)
                sendOut[2 * k + c][i] += o[i] * (synthGain + step * static_cast<float> (i + 1)) * norm;
        std::memmove (o, o + hop, sizeof (float) * static_cast<std::size_t> (n - hop));
        std::fill (o + (n - hop), o + n, 0.0f);
    }
}

// The make-up gain where its ramp ended; the overlap-adds moved on by a hop.
void TileEngine::endStep() noexcept
{
    const int n = asset->fftSize, hop = asset->hop;
    synthGain = gainTarget;
    std::memmove (olaLeft.data(), olaLeft.data() + hop, sizeof (float) * static_cast<std::size_t> (n - hop));
    std::memmove (olaRight.data(), olaRight.data() + hop, sizeof (float) * static_cast<std::size_t> (n - hop));
    std::fill (olaLeft.begin() + (n - hop), olaLeft.end(), 0.0f);
    std::fill (olaRight.begin() + (n - hop), olaRight.end(), 0.0f);
    workDone = workTotal;
    frameStage = FrameStage::none;
}

} // namespace gss
