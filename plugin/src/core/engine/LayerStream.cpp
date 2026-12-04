#include "core/engine/LayerStream.h"

#include "core/dsp/FastMath.h"
#include "core/dsp/Simd4.h"
#include "core/Scale.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace gss
{
namespace
{
constexpr double twoPi = 6.283185307179586476925286766559;

constexpr std::size_t ringPadding = 16;  // after each ring: a copy of its first samples (grains read pairs across the end)

// (fours, here and below: eight at a time as two fours, dsp/Simd4.h: what arm64 runs; where the
// build has AVX2 only the tests ask for it, LayerStream::setFoursForTests, and hold the two to
// the same bits. Whole eights either way: what is left over goes one by one.)
inline void toHalf (const float* in, dsp::half* out, std::size_t count, [[maybe_unused]] bool fours) noexcept
{
    std::size_t i = 0;
#if GSS_HAVE_AVX2
    if (! fours)
        for (; i + 8 <= count; i += 8)
            _mm_storeu_si128 (reinterpret_cast<__m128i*> (out + i), _mm256_cvtps_ph (_mm256_loadu_ps (in + i), _MM_FROUND_TO_NEAREST_INT));
#endif
#if GSS_HAVE_SIMD4_OPS
    if (fours || ! GSS_HAVE_AVX2)
        for (; i + 8 <= count; i += 8)
        {
            dsp::simd4::storeHalves (out + i, dsp::simd4::load (in + i));
            dsp::simd4::storeHalves (out + i + 4, dsp::simd4::load (in + i + 4));
        }
#endif
    for (; i < count; ++i)
        out[i] = dsp::floatToHalf (in[i]);
}

inline void toFloat (const dsp::half* in, float* out, std::size_t count, [[maybe_unused]] bool fours) noexcept
{
    std::size_t i = 0;
#if GSS_HAVE_AVX2
    if (! fours)
        for (; i + 8 <= count; i += 8)
            _mm256_storeu_ps (out + i, _mm256_cvtph_ps (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (in + i))));
#endif
#if GSS_HAVE_SIMD4_OPS
    if (fours || ! GSS_HAVE_AVX2)
        for (; i + 8 <= count; i += 8)
        {
            dsp::simd4::store (out + i, dsp::simd4::loadHalves (in + i));
            dsp::simd4::store (out + i + 4, dsp::simd4::loadHalves (in + i + 4));
        }
#endif
    for (; i < count; ++i)
        out[i] = dsp::halfToFloat (in[i]);
}

// out[i] += in[i] x w[i]
inline void addWindowed (float* out, const float* in, const float* w, std::size_t count, [[maybe_unused]] bool fours) noexcept
{
    std::size_t i = 0;
#if GSS_HAVE_AVX2
    if (! fours)
        for (; i + 8 <= count; i += 8)
            _mm256_storeu_ps (out + i, _mm256_fmadd_ps (_mm256_loadu_ps (in + i), _mm256_loadu_ps (w + i), _mm256_loadu_ps (out + i)));
#endif
#if GSS_HAVE_SIMD4_OPS
    if (fours || ! GSS_HAVE_AVX2)
        for (; i + 8 <= count; i += 8)
        {
            namespace s4 = dsp::simd4;
            s4::store (out + i, s4::madd (s4::load (in + i), s4::load (w + i), s4::load (out + i)));
            s4::store (out + i + 4, s4::madd (s4::load (in + i + 4), s4::load (w + i + 4), s4::load (out + i + 4)));
        }
#endif
    for (; i < count; ++i)
        out[i] += in[i] * w[i];
}

#if GSS_HAVE_AVX2
// Stores re[0..8) and im[0..8) as eight interleaved complex numbers.
inline void storeComplex8 (std::complex<float>* out, __m256 re, __m256 im) noexcept
{
    const __m256 lo = _mm256_unpacklo_ps (re, im);  // r0 i0 r1 i1 | r4 i4 r5 i5
    const __m256 hi = _mm256_unpackhi_ps (re, im);  // r2 i2 r3 i3 | r6 i6 r7 i7
    float* f = reinterpret_cast<float*> (out);
    _mm256_storeu_ps (f, _mm256_permute2f128_ps (lo, hi, 0x20));
    _mm256_storeu_ps (f + 8, _mm256_permute2f128_ps (lo, hi, 0x31));
}
#endif
} // namespace

void computeRegionRotationsScalar (const float* hz, const std::int8_t* pc, const dsp::half* correction,
                                   const std::int16_t* previous, int count, const float* shiftRatio16, float strength,
                                   float invBinHz, float turnsPerHz, const std::uint32_t* thetaPrevious,
                                   std::int32_t* delta, std::uint32_t* theta, float* rotCos, float* rotSin) noexcept
{
    const float k = strength / 12.0f;
    for (int i = 0; i < count; ++i)
    {
        if (pc[i] < 0)
        {
            delta[i] = 0;
            theta[i] = 0;
            rotCos[i] = 1.0f;
            rotSin[i] = 0.0f;
            continue;
        }
        const float ratio = shiftRatio16[pc[i] & 15] * dsp::fastExp2 (k * dsp::halfToFloat (correction[i]));
        const float shiftHz = hz[i] * (ratio - 1.0f);
        const int d = static_cast<int> (std::nearbyint (std::clamp (shiftHz * invBinHz, -32767.0f, 32767.0f)));
        // The fraction of a turn in [-0.5, 0.5] as a signed 32-bit step (+0.5 gives
        // 0x80000000, the same half turn as -0.5).
        const float turns = shiftHz * turnsPerHz;
        const float fraction = turns - std::nearbyint (turns);
        const auto step = static_cast<std::uint32_t> (static_cast<std::int64_t> (std::nearbyint (fraction * 4294967296.0f)));
        const std::uint32_t base = thetaPrevious != nullptr && previous[i] >= 0 ? thetaPrevious[previous[i]] : 0u;
        theta[i] = base + step;
        const std::uint32_t rotation = theta[i] + ((d & 1) != 0 ? 0x80000000u : 0u);
        dsp::unitFromPhase (rotation >> 16, rotCos[i], rotSin[i]);
        delta[i] = d;
    }
}

void computeRegionRotations (const float* hz, const std::int8_t* pc, const dsp::half* correction,
                             const std::int16_t* previous, int count, const float* shiftRatio16, float strength,
                             float invBinHz, float turnsPerHz, const std::uint32_t* thetaPrevious,
                             std::int32_t* delta, std::uint32_t* theta, float* rotCos, float* rotSin) noexcept
{
    int i = 0;
#if GSS_HAVE_AVX2
    const __m256 tableLo = _mm256_loadu_ps (shiftRatio16), tableHi = _mm256_loadu_ps (shiftRatio16 + 8);
    const __m256 k8 = _mm256_set1_ps (strength / 12.0f), one = _mm256_set1_ps (1.0f), toBins = _mm256_set1_ps (invBinHz);
    const __m256 toTurns = _mm256_set1_ps (turnsPerHz), fullTurn = _mm256_set1_ps (4294967296.0f);
    const __m256 limit = _mm256_set1_ps (32767.0f), negLimit = _mm256_set1_ps (-32767.0f);
    const __m256i minusOne = _mm256_set1_epi32 (-1);
    const __m256i hasHistory = _mm256_set1_epi32 (thetaPrevious != nullptr ? -1 : 0);
    const auto* thetaBase = reinterpret_cast<const int*> (thetaPrevious != nullptr ? thetaPrevious : theta);
    for (; i + 8 <= count; i += 8)
    {
        const __m256i p = _mm256_cvtepi8_epi32 (_mm_loadl_epi64 (reinterpret_cast<const __m128i*> (pc + i)));
        const __m256i snapped = _mm256_cmpgt_epi32 (p, minusOne);
        const __m256i index = _mm256_and_si256 (p, _mm256_set1_epi32 (15));
        const __m256 shift = _mm256_blendv_ps (_mm256_permutevar8x32_ps (tableLo, index), _mm256_permutevar8x32_ps (tableHi, index),
                                               _mm256_castsi256_ps (_mm256_cmpgt_epi32 (index, _mm256_set1_epi32 (7))));
        const __m256 corr = _mm256_cvtph_ps (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (correction + i)));
        const __m256 ratio = _mm256_mul_ps (shift, dsp::fastExp2 (_mm256_mul_ps (k8, corr)));
        const __m256 shiftHz = _mm256_mul_ps (_mm256_loadu_ps (hz + i), _mm256_sub_ps (ratio, one));
        const __m256i d = _mm256_and_si256 (_mm256_cvtps_epi32 (_mm256_min_ps (_mm256_max_ps (_mm256_mul_ps (shiftHz, toBins), negLimit), limit)),
                                            snapped);
        const __m256 turns = _mm256_mul_ps (shiftHz, toTurns);
        const __m256 fraction = _mm256_sub_ps (turns, _mm256_round_ps (turns, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC));
        const __m256i step = _mm256_cvtps_epi32 (_mm256_mul_ps (fraction, fullTurn));
        const __m256i previousIndex = _mm256_cvtepi16_epi32 (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (previous + i)));
        const __m256i usePrevious = _mm256_and_si256 (_mm256_and_si256 (_mm256_cmpgt_epi32 (previousIndex, minusOne), snapped), hasHistory);
        const __m256i base = _mm256_mask_i32gather_epi32 (_mm256_setzero_si256(), thetaBase, previousIndex, usePrevious, 4);
        const __m256i th = _mm256_and_si256 (_mm256_add_epi32 (base, step), snapped);
        _mm256_storeu_si256 (reinterpret_cast<__m256i*> (theta + i), th);
        _mm256_storeu_si256 (reinterpret_cast<__m256i*> (delta + i), d);
        const __m256i rotation = _mm256_add_epi32 (th, _mm256_slli_epi32 (_mm256_and_si256 (d, _mm256_set1_epi32 (1)), 31));
        __m256 cosine, sine;
        dsp::unitFromPhase (_mm256_srli_epi32 (rotation, 16), cosine, sine);
        _mm256_storeu_ps (rotCos + i, cosine);
        _mm256_storeu_ps (rotSin + i, sine);
    }
#endif
    computeRegionRotationsScalar (hz + i, pc + i, correction + i, previous + i, count - i, shiftRatio16, strength, invBinHz,
                                  turnsPerHz, thetaPrevious, delta + i, theta + i, rotCos + i, rotSin + i);
}

void addRotatedRegionsScalar (const RegionRun* regions, const float* rotCos, const float* rotSin, int count,
                              const std::complex<float>* inLeft, const std::complex<float>* inRight,
                              std::complex<float>* outLeft, std::complex<float>* outRight) noexcept
{
    // (pr + i pi)(rc + i rs) = (pr rc - pi rs) + i (pi rc + pr rs)
    for (int pass = 0; pass < 2; ++pass)
        for (int k = pass; k < count; k += 2)
        {
            const RegionRun region = regions[k];
            const float rc = rotCos[k], rs = rotSin[k];
            for (int b = region.lo; b < region.hi; ++b)
            {
                const int o = 2 * (b + region.delta);
                for (int c = 0; c < 2; ++c)
                {
                    const float* in = reinterpret_cast<const float*> (c == 0 ? inLeft : inRight);
                    float* out = reinterpret_cast<float*> (c == 0 ? outLeft : outRight);
                    const float pr = in[2 * b], pi = in[2 * b + 1];
                    out[o] += pr * rc - pi * rs;
                    out[o + 1] += pi * rc + pr * rs;
                }
            }
        }
}

void addRotatedRegions (const RegionRun* regions, const float* rotCos, const float* rotSin, int count,
                        const std::complex<float>* inLeft, const std::complex<float>* inRight,
                        std::complex<float>* outLeft, std::complex<float>* outRight) noexcept
{
#if GSS_HAVE_AVX2
    // Four bins (eight floats) at a time with the lanes past the region's end zeroed; even
    // regions, then odd ones, so neighbouring regions are not written back to back.
    const float* inL = reinterpret_cast<const float*> (inLeft);
    const float* inR = reinterpret_cast<const float*> (inRight);
    float* outL = reinterpret_cast<float*> (outLeft);
    float* outR = reinterpret_cast<float*> (outRight);
    const __m256i lane = _mm256_setr_epi32 (0, 1, 2, 3, 4, 5, 6, 7);
    for (int pass = 0; pass < 2; ++pass)
        for (int k = pass; k < count; k += 2)
        {
            const RegionRun region = regions[k];
            const __m256 wc = _mm256_set1_ps (rotCos[k]), ws = _mm256_set1_ps (rotSin[k]);
            const int length = 2 * (region.hi - region.lo), from = 2 * region.lo, to = 2 * (region.lo + region.delta);
            for (int f = 0; f < length; f += 8)
            {
                const __m256 keep = _mm256_castsi256_ps (_mm256_cmpgt_epi32 (_mm256_set1_epi32 (length - f), lane));
                const __m256 vl = _mm256_loadu_ps (inL + from + f), vr = _mm256_loadu_ps (inR + from + f);
                const __m256 pl = _mm256_addsub_ps (_mm256_mul_ps (vl, wc), _mm256_mul_ps (_mm256_permute_ps (vl, 0xb1), ws));
                const __m256 pr = _mm256_addsub_ps (_mm256_mul_ps (vr, wc), _mm256_mul_ps (_mm256_permute_ps (vr, 0xb1), ws));
                _mm256_storeu_ps (outL + to + f, _mm256_add_ps (_mm256_loadu_ps (outL + to + f), _mm256_and_ps (pl, keep)));
                _mm256_storeu_ps (outR + to + f, _mm256_add_ps (_mm256_loadu_ps (outR + to + f), _mm256_and_ps (pr, keep)));
            }
        }
#else
    addRotatedRegionsScalar (regions, rotCos, rotSin, count, inLeft, inRight, outLeft, outRight);
#endif
}

LayerStream::LayerStream() = default;
LayerStream::~LayerStream() = default;
LayerStream::LayerStream (LayerStream&&) noexcept = default;
LayerStream& LayerStream::operator= (LayerStream&&) noexcept = default;

void LayerStream::prepare (const SlotAsset& a, int layerIndex, int ringSamples, float narrowestBandSemitones)
{
    if (narrowestBandSemitones > 0.0f)
    {
        TimeBandLayoutTable layouts;
        layouts.build (a.sampleRate, a.fftSize, narrowestBandSemitones);
        allocate (a, layerIndex, ringSamples, &layouts);
    }
    else
        allocate (a, layerIndex, ringSamples, nullptr);
}

void LayerStream::prepare (const SlotAsset& a, int layerIndex, int ringSamples, const TimeBandLayoutTable& layouts, bool oneBand)
{
    if (layouts.size() > 0 && (layouts.sampleRate() != a.sampleRate || layouts.fftSize() != a.fftSize))
        throw std::invalid_argument ("LayerStream::prepare: the layouts are for another sample rate or FFT size");
    allocate (a, layerIndex, ringSamples, &layouts, oneBand);
}

bool LayerStream::bind (const SlotAsset& a) noexcept
{
    if (asset == nullptr || &a == asset)
        return asset != nullptr;
    const SlotAsset& was = *asset;
    if (a.sampleRate != was.sampleRate || a.fftSize != was.fftSize || a.hop != was.hop || a.numBins != was.numBins
        || (layer != wholeLayer && layer >= a.numLayers) || static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame)) > delta.size()
        || a.W.size() != static_cast<std::size_t> (a.numBins) * static_cast<std::size_t> (a.numLayers))
        return false;
    asset = &a;
    if (layer != wholeLayer)
        for (std::size_t b = 0; b < static_cast<std::size_t> (a.numBins); ++b)
            weight[b] = a.W[b * static_cast<std::size_t> (a.numLayers) + static_cast<std::size_t> (layer)];
    havePrevious = false;
    return true;
}

bool LayerStream::bindLike (const LayerStream& bound) noexcept
{
    if (bound.asset == nullptr || bound.layer != layer || bound.weight.size() != weight.size()
        || static_cast<std::size_t> (std::max (1, bound.asset->maxRegionsPerFrame)) > delta.size())
        return false;
    asset = bound.asset;
    std::copy (bound.weight.begin(), bound.weight.end(), weight.begin());
    havePrevious = false;
    return true;
}

void LayerStream::allocate (const SlotAsset& a, int layerIndex, int ringSamples, const TimeBandLayoutTable* layouts, bool oneBand)
{
    if ((layerIndex < 0 && layerIndex != wholeLayer) || layerIndex >= a.numLayers)
        throw std::invalid_argument ("LayerStream::prepare: the asset has no such layer");
    asset = &a;
    layer = layerIndex;
    const auto nb = static_cast<std::size_t> (a.numBins);
    const auto n = static_cast<std::size_t> (a.fftSize);
    weight.resize (nb + 8, 0.0f);  // (the whole's is filled per frame, eight at a time)
    if (layer != wholeLayer)
        for (std::size_t b = 0; b < nb; ++b)
            weight[b] = a.W[b * static_cast<std::size_t> (a.numLayers) + static_cast<std::size_t> (layer)];
    const auto regions = static_cast<std::size_t> (std::max (1, a.maxRegionsPerFrame));
    delta.assign (regions, 0);
    theta.assign (regions, 0);
    thetaPrevious.assign (regions, 0);
    rotCos.assign (regions, 1.0f);
    rotSin.assign (regions, 0.0f);
    runs.assign (regions, RegionRun {});
    runCos.assign (regions, 1.0f);
    runSin.assign (regions, 0.0f);
    zeroPc.assign (regions, 0);
    staticDelta.assign (regions, 0);
    staticTheta.assign (regions, 0);
    staticThetaPrevious.assign (regions, 0);
    staticRotCos.assign (regions, 1.0f);
    staticRotSin.assign (regions, 0.0f);
    staticRuns.assign (regions, RegionRun {});
    staticRunCos.assign (regions, 1.0f);
    staticRunSin.assign (regions, 0.0f);
    const auto harmonicSlots = regions * static_cast<std::size_t> (material::maxHarmonic - 1);
    regionEnergy.assign (regions, 0.0f);
    regionOutHz.assign (regions, 0.0f);
    regionGain.assign (regions, 1.0f);
    harmonicTheta.assign (harmonicSlots, 0);
    harmonicThetaPrevious.assign (harmonicSlots, 0);
    harmonicStamp.assign (harmonicSlots, -1000000);
    harmonicStampPrevious.assign (harmonicSlots, -1000000);
    harmonicRuns.assign (harmonicSlots, RegionRun {});
    harmonicCos.assign (harmonicSlots, 1.0f);
    harmonicSin.assign (harmonicSlots, 0.0f);
    for (int c = 0; c < 2; ++c)
    {
        pitched[c].assign (nb + 4, {});
        spectrum[c].assign (nb + 4, {});
        noise[c].assign (nb + 4, {});
    }
    // Synthesis Hann window with the overlap-add normalisation (Hann x Hann summed over the
    // overlapping frames is 0.375 n / hop) and the inverse FFT's 1 / n folded in.
    timeBuffer.assign (n, 0.0f);
    window.resize (n);
    againMix.assign (static_cast<std::size_t> (std::max (1, a.hop)), 0.0f);
    const double norm = static_cast<double> (a.hop) / (0.375 * static_cast<double> (n)) / static_cast<double> (n);
    // (a frame's samples are the signal times Hann squared times hop / (0.375 n): the window's square times n / norm)
    windowShare = static_cast<float> (static_cast<double> (n) / norm);
    for (std::size_t i = 0; i < n; ++i)
        window[i] = static_cast<float> ((0.5 - 0.5 * std::cos (twoPi * static_cast<double> (i) / static_cast<double> (n))) * norm);
    std::size_t capacity = 1;
    while (capacity < std::max (static_cast<std::size_t> (std::max (ringSamples, 1)), 2 * n))
        capacity <<= 1;
    ringMask = capacity - 1;
    fft = std::make_unique<dsp::RealFft> (a.fftSize);
    fullRing = { 0, capacity, 0, 0, a.fftSize, 1 };

    // Storage for the full band or any layout of the table, whichever needs most: each band's
    // ring holds the same span as the full ring, at its rate, and its sums in progress one frame.
    std::size_t rings = capacity + ringPadding, partial = n;
    std::size_t largestBands = 0, largestOrdered = 0;
    if (layouts != nullptr)
        for (int index = 0; index < layouts->size(); ++index)
        {
            const TimeBandLayout& layout = layouts->at (index);
            if (layout.bands.size() <= 1)
                continue;  // the full band
            std::size_t ringTotal = 0, partialTotal = 0, ordered = 0;
            for (const TimeBand& band : layout.bands)
            {
                const std::size_t ring = capacity / static_cast<std::size_t> (a.fftSize / band.fftSize) + ringPadding;
                if (oneBand)  // one band at a time: room for the largest
                {
                    ringTotal = std::max (ringTotal, ring);
                    partialTotal = std::max (partialTotal, static_cast<std::size_t> (band.fftSize));
                    ordered = std::max (ordered, 2 * static_cast<std::size_t> (band.fftSize));
                    continue;
                }
                ringTotal += ring;
                partialTotal += static_cast<std::size_t> (band.fftSize);
                ordered += 2 * static_cast<std::size_t> (band.fftSize);
            }
            rings = std::max (rings, ringTotal);
            partial = std::max (partial, partialTotal);
            largestBands = std::max (largestBands, oneBand ? std::size_t { 1 } : layout.bands.size());
            largestOrdered = std::max (largestOrdered, ordered);
        }
    for (int c = 0; c < 2; ++c)
    {
        store[c].assign (rings, dsp::half {});
        partials[c].assign (partial, 0.0f);
    }
    bandRings.assign (largestBands, BandRing {});
    bandFfts.clear();
    bandWindows.clear();
    bandOrdered.reset();
    bandTime.reset();
    for (int size = 32; size <= a.fftSize && largestBands > 0; size *= 2)
    {
        bandFfts.push_back (std::make_unique<dsp::RealFft> (size));
        std::vector<float> w (static_cast<std::size_t> (size));
        for (int i = 0; i < size; ++i)
            w[static_cast<std::size_t> (i)] = static_cast<float> ((0.5 - 0.5 * std::cos (twoPi * i / size)) * norm);
        bandWindows.push_back (std::move (w));
    }
    if (largestBands > 0)
    {
        bandOrdered = std::make_unique<dsp::AlignedBuffer> (largestOrdered);
        bandTime = std::make_unique<dsp::AlignedBuffer> (n);
    }
    start (LayerStreamSettings {}, 0);
}

std::size_t LayerStream::bytes() const noexcept
{
    std::size_t total = (store[0].size() + store[1].size()) * sizeof (dsp::half) + (partials[0].size() + partials[1].size()) * sizeof (float)
                      + (pitched[0].size() + pitched[1].size() + spectrum[0].size() + spectrum[1].size()) * sizeof (std::complex<float>)
                      + (timeBuffer.size() + window.size() + weight.size() + againMix.size()) * sizeof (float);
    for (const auto& w : bandWindows)
        total += w.size() * sizeof (float);
    if (bandOrdered != nullptr)
        total += bandOrdered->size() * sizeof (float);
    if (bandTime != nullptr)
        total += bandTime->size() * sizeof (float);
    return total;
}

bool LayerStream::start (const LayerStreamSettings& s, int first, const TimeBandLayout* bands, int soloBand) noexcept
{
    // Sub-bands only if the layout fits the rings prepared.
    bandLayout = nullptr;
    solo = -1;
    bool usable = bands == nullptr || bands->bands.size() <= 1;
    const bool one = bands != nullptr && soloBand >= 0 && soloBand < static_cast<int> (bands->bands.size());
    if (bands != nullptr && bands->bands.size() > 1 && (one ? ! bandRings.empty() : bands->bands.size() <= bandRings.size()))
    {
        const std::size_t capacity = ringMask + 1;
        std::size_t offset = 0, ordered = 0, partial = 0;
        bool fits = true;
        const std::size_t count = one ? 1 : bands->bands.size();
        for (std::size_t b = 0; b < count; ++b)
        {
            const TimeBand& band = bands->bands[one ? static_cast<std::size_t> (soloBand) : b];
            const int size = band.fftSize;
            if (size < 32 || size > asset->fftSize || (size & (size - 1)) != 0 || asset->hop % (asset->fftSize / size) != 0
                || band.lo < 0 || band.hi <= band.lo || band.hi > size / 2 + 1
                || band.weightOffset + static_cast<std::size_t> (band.hi - band.lo) > bands->weights.size())
            {
                fits = false;
                break;
            }
            const std::int64_t down = asset->fftSize / size;
            bandRings[b] = { offset, capacity / static_cast<std::size_t> (down), ordered, partial, size, down };
            offset += bandRings[b].capacity + ringPadding;
            ordered += 2 * static_cast<std::size_t> (size);
            partial += static_cast<std::size_t> (size);
        }
        if (fits && offset <= store[0].size() && partial <= partials[0].size() && bandOrdered != nullptr
            && ordered <= bandOrdered->size())
        {
            bandLayout = bands;
            solo = one ? soloBand : -1;
            usable = true;
            std::fill_n (bandOrdered->data(), ordered, 0.0f);  // bins outside each band stay zero
        }
    }
    settings = s;
    settings.snapStrength = std::isfinite (s.snapStrength) ? std::clamp (s.snapStrength, 0.0f, 1.0f) : 0.0f;
    bendStepsNow = 0;
    bendSemisNow = 0.0f;
    settings.chordPcs = static_cast<std::uint16_t> (settings.chordPcs & 0x0fffu);
    buildShifts();
    setNoiseMove (s.noiseRatio, s.noiseSnap);
    material = {};
    materialStatic = 1.0f;
    harmonicHistory = false;
    harmonicCount = 0;
    lowestBefore = 0.0f;
    lowestFrame = -1000000;
    bendRatio = 1.0f;
    frame = firstFrame = first;
    againFirst = againEnd = first;
    havePrevious = false;
    haveStaticPrevious = false;
    writeEnd = static_cast<std::int64_t> (first) * asset->hop - asset->fftSize / 2;
    return usable;
}

void LayerStream::setNoiseMove (float ratio, float snap) noexcept
{
    settings.noiseRatio = std::isfinite (ratio) ? std::clamp (ratio, 0.25f, 4.0f) : 1.0f;
    settings.noiseSnap = std::isfinite (snap) ? std::clamp (snap, 0.0f, 1.0f) : 0.0f;
    for (float& r : noiseRatio16)
        r = settings.noiseRatio;  // (the same for every region: the root's shift)
}

void LayerStream::setBend (int extraSteps, float semitones) noexcept
{
    if (asset == nullptr)
        return;
    bendSemisNow = std::isfinite (semitones) ? std::clamp (semitones, -48.0f, 48.0f) : 0.0f;
    bendStepsNow = std::clamp (extraSteps, -48, 48);
    buildShifts();
    bendRatio = std::exp2 (bendSemisNow / 12.0f);
}

void LayerStream::setChordMap (std::uint16_t pcs) noexcept
{
    settings.chordPcs = static_cast<std::uint16_t> (pcs & 0x0fffu);
    if (asset != nullptr)
        buildShifts();
}

void LayerStream::buildShifts() noexcept
{
    // Each pitch class moved by the voice's steps (and the bend's, a copy's semitones); with a
    // chord, pulled on to its nearest note, as far as the snap goes (2026-11-25).
    for (int pc = 0; pc < 12; ++pc)
    {
        const int moved = diatonicShiftSemitones (pc, settings.steps + bendStepsNow, asset->key);
        double semis = moved + static_cast<double> (bendSemisNow) + static_cast<double> (settings.semitones);
        if (settings.chordPcs != 0)
            semis += static_cast<double> (settings.snapStrength)
                   * nearestPcOffset (pc + moved + static_cast<int> (std::lround (settings.semitones)), settings.chordPcs);
        shiftRatio[pc] = static_cast<float> (std::exp2 (semis / 12.0));
    }
    for (int pc = 12; pc < 16; ++pc)
        shiftRatio[pc] = 1.0f;
}

void LayerStream::tuneStatic() noexcept
{
    const int nb = asset->numBins;
    for (int c = 0; c < 2; ++c)
    {
        std::complex<float>* y = spectrum[c].data();
        for (int b = 0; b < nb; ++b)
            y[b] *= tuneMask[b];
    }
}

void LayerStream::takeStatic() noexcept
{
    for (int c = 0; c < 2; ++c)
    {
        spectrum[c].swap (noise[c]);
        std::fill (spectrum[c].begin(), spectrum[c].end(), std::complex<float> {});
    }
}

void LayerStream::moveStaticRegions (int m) noexcept
{
    const SlotAsset& a = *asset;
    const std::uint32_t first = a.regionStart[static_cast<std::size_t> (m)];
    const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (m) + 1] - first);
    computeRegionRotations (a.regionHz.data() + first, zeroPc.data(), a.regionNoiseCorrection.data() + first, a.regionPrev.data() + first, count,
                            noiseRatio16, settings.noiseSnap, static_cast<float> (a.fftSize) / static_cast<float> (a.sampleRate),
                            static_cast<float> (a.hop) / static_cast<float> (a.sampleRate),
                            haveStaticPrevious && staticPreviousFrame == m - 1 ? staticThetaPrevious.data() : nullptr, staticDelta.data(),
                            staticTheta.data(), staticRotCos.data(), staticRotSin.data());
    const std::uint16_t* lo = a.regionLo.data() + first;
    const int nb = a.numBins;
    int n = 0;
    for (int i = 0; i < count; ++i)  // (every region: the unpitched share lies everywhere)
    {
        const int d = staticDelta[static_cast<std::size_t> (i)];
        const int b0 = std::max (static_cast<int> (lo[i]), -d);
        const int b1 = std::min (i + 1 < count ? static_cast<int> (lo[i + 1]) : nb, nb - d);
        if (b0 < b1)
        {
            staticRuns[static_cast<std::size_t> (n)] = { b0, b1, d };
            staticRunCos[static_cast<std::size_t> (n)] = staticRotCos[static_cast<std::size_t> (i)];
            staticRunSin[static_cast<std::size_t> (n)] = staticRotSin[static_cast<std::size_t> (i)];
            ++n;
        }
    }
    addRotatedRegions (staticRuns.data(), staticRunCos.data(), staticRunSin.data(), n, noise[0].data(), noise[1].data(), spectrum[0].data(),
                       spectrum[1].data());
    staticTheta.swap (staticThetaPrevious);
    staticPreviousFrame = m;
    haveStaticPrevious = true;
}

void LayerStream::setMaterial (const LayerMaterial& m) noexcept
{
    material = m.used();
    materialStatic = material.strips() ? material::stripNoise (material.strip, material.stripAmount) : 1.0f;
}

void LayerStream::materialRotations (int m) noexcept
{
    const SlotAsset& a = *asset;
    const std::size_t first = a.regionStart[static_cast<std::size_t> (m)];
    const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (m) + 1] - first);
    const float* hz = a.regionHz.data() + first;
    const std::int8_t* pc = a.regionPc.data() + first;
    const dsp::half* correction = a.regionCorrection.data() + first;
    const std::int16_t* previous = a.regionPrev.data() + first;
    const std::uint16_t* lo = a.regionLo.data() + first;
    const int nb = a.numBins;
    const float sr = static_cast<float> (a.sampleRate);
    const float invBinHz = static_cast<float> (a.fftSize) / sr, turnsPerHz = static_cast<float> (a.hop) / sr;
    const std::uint32_t* thetaBack = havePrevious && previousFrame == m - 1 ? thetaPrevious.data() : nullptr;
    const auto hiOf = [&] (int i) { return i + 1 < count ? static_cast<int> (lo[i + 1]) : nb; };
    // Each region's pitched energy (both channels) and the loudest.
    float loudest = 0.0f;
    for (int i = 0; i < count; ++i)
    {
        float e = 0.0f;
        if (pc[i] >= 0)
            for (int b = lo[i]; b < hiOf (i); ++b)
                e += std::norm (pitched[0][static_cast<std::size_t> (b)]) + std::norm (pitched[1][static_cast<std::size_t> (b)]);
        regionEnergy[static_cast<std::size_t> (i)] = e;
        loudest = std::max (loudest, e);
    }
    const float strong = loudest * std::pow (10.0f, -0.1f * material::strongDb);
    // The stretch's reference (material::stretchReference): the last frame's lowest strong
    // partial while this frame has it, else this frame's.
    const float exponent = material.stretches() ? material::stretchExponent (material.stretch) : 0.0f;
    float reference = 0.0f;
    if (exponent != 0.0f)
        reference = material::stretchReference (hz, pc, regionEnergy.data(), count, loudest, lowestFrame == m - 1 ? lowestBefore : 0.0f);
    lowestBefore = material::lowestStrong (hz, pc, regionEnergy.data(), count, strong);
    lowestFrame = m;
    const float s = settings.snapStrength;
    const auto stepOf = [turnsPerHz] (float shiftHz) {
        // (the fraction of a turn in [-0.5, 0.5] as a signed 32-bit step, as computeRegionRotations)
        const float turns = shiftHz * turnsPerHz;
        return static_cast<std::uint32_t> (static_cast<std::int64_t> (std::nearbyint ((turns - std::nearbyint (turns)) * 4294967296.0f)));
    };
    for (int i = 0; i < count; ++i)
    {
        const auto r = static_cast<std::size_t> (i);
        if (pc[i] < 0 || ! (hz[i] > 0.0f))
        {
            delta[r] = 0;
            theta[r] = 0;
            rotCos[r] = 1.0f;
            rotSin[r] = 0.0f;
            regionOutHz[r] = hz[i];
            regionGain[r] = 1.0f;
            continue;
        }
        // Its pitch as snapping puts it (before the voice's shift), stretched from the reference
        // (in key: snapped again as strongly).
        const float midi = 69.0f + 12.0f * std::log2 (hz[i] / 440.0f);
        int toPc = pc[i];
        const float semis = material::partialSemis (midi, dsp::halfToFloat (correction[i]), pc[i], s, material::stretchSemis (hz[i], reference, exponent),
                                                    material.stretchInKey, a.key, toPc);
        const float ratio = shiftRatio[toPc & 15] * std::exp2 (semis / 12.0f);
        const float shiftHz = hz[i] * (ratio - 1.0f);
        const int d = static_cast<int> (std::nearbyint (std::clamp (shiftHz * invBinHz, -32767.0f, 32767.0f)));
        const std::uint32_t base = thetaBack != nullptr && previous[i] >= 0 ? thetaBack[previous[i]] : 0u;
        theta[r] = base + stepOf (shiftHz);
        float cosine = 1.0f, sine = 0.0f;
        dsp::unitFromPhase ((theta[r] + ((d & 1) != 0 ? 0x80000000u : 0u)) >> 16, cosine, sine);
        const float e = regionEnergy[r];
        const float below = e > 0.0f && loudest > 0.0f ? -10.0f * std::log10 (e / loudest) : 300.0f;
        const float g = material.strips() ? material::stripGain (material.strip, material.stripAmount, below) : 1.0f;
        rotCos[r] = cosine * g;
        rotSin[r] = sine * g;
        delta[r] = d;
        regionOutHz[r] = hz[i] * ratio;
        regionGain[r] = g;
    }
    // The exciter: harmonics of the strong partials (as the strip leaves them) that land on a
    // note of the key, each from the partial's peak (+-3 bins), moved there as a region is.
    harmonicCount = 0;
    if (! material.excites() || ! (loudest > 0.0f))
        return;
    const int top = material::harmonics (material.excite);
    const auto regions = regionEnergy.size();
    const std::uint32_t* harmonicBack = harmonicHistory && thetaBack != nullptr ? harmonicThetaPrevious.data() : nullptr;
    for (int i = 0; i < count; ++i)
    {
        const auto r = static_cast<std::size_t> (i);
        if (pc[i] < 0 || ! (hz[i] > 0.0f) || regionEnergy[r] * regionGain[r] * regionGain[r] < strong)
            continue;
        const int peak = static_cast<int> (std::nearbyint (hz[i] * invBinHz));
        const int from = std::max (static_cast<int> (lo[i]), peak - 3), to = std::min (hiOf (i), peak + 4);
        if (from >= to)
            continue;
        for (int h = 2; h <= top; ++h)
        {
            if (! (regionOutHz[r] * static_cast<float> (h) < 0.475f * sr))
                break;
            // (in the key as played, the bend left out: a bend does not make them come and go)
            const float upHz = material::harmonicHz (regionOutHz[r], h, s, bendRatio, a.key, 0.475f * sr, material.chordPcs);
            if (upHz <= 0.0f)
                continue;
            const float shiftHz = upHz - hz[i];
            const int d = static_cast<int> (std::nearbyint (std::clamp (shiftHz * invBinHz, -32767.0f, 32767.0f)));
            if (from + d < 0 || to + d > nb)
                continue;
            const std::size_t slot = static_cast<std::size_t> (h - 2) * regions + r;
            std::uint32_t base = 0u;
            if (harmonicBack != nullptr && previous[i] >= 0)
                if (const std::size_t back = static_cast<std::size_t> (h - 2) * regions + static_cast<std::size_t> (previous[i]);
                    harmonicStampPrevious[back] == m - 1)
                    base = harmonicBack[back];
            harmonicTheta[slot] = base + stepOf (shiftHz);
            harmonicStamp[slot] = m;
            float cosine = 1.0f, sine = 0.0f;
            dsp::unitFromPhase ((harmonicTheta[slot] + ((d & 1) != 0 ? 0x80000000u : 0u)) >> 16, cosine, sine);
            const float g = material::harmonicGain (h, material.excite) * regionGain[r];
            const auto n = static_cast<std::size_t> (harmonicCount++);
            harmonicRuns[n] = { from, to, d };
            harmonicCos[n] = cosine * g;
            harmonicSin[n] = sine * g;
        }
    }
}

int LayerStream::renderAgainFrom (int from) noexcept
{
    if (asset == nullptr || asset->fftSize != 4 * asset->hop)
        return 0;
    const int head = std::max (frame, againEnd);  // where the stream had got to
    const std::int64_t hop = asset->hop, half = asset->fftSize / 2;
    // No earlier than its first frame, or than the ring holds every sample the frame reaches.
    const std::int64_t oldest = static_cast<std::int64_t> (head) * hop - half - static_cast<std::int64_t> (ringSize()) + half;
    const std::int64_t held = oldest >= 0 ? (oldest + hop - 1) / hop : -((-oldest) / hop);  // (rounded up)
    from = static_cast<int> (std::max<std::int64_t> ({ static_cast<std::int64_t> (from), static_cast<std::int64_t> (firstFrame), held }));
    if (from >= head)
        return 0;
    // The sums in progress at its head start over with these frames: all of the three before it.
    from = std::max (std::min (from, head - 3), firstFrame);
    againFirst = from;
    againEnd = head;
    frame = from;
    writeEnd = static_cast<std::int64_t> (from) * hop - half;  // (the sums in progress start over, at this frame)
    havePrevious = false;
    haveStaticPrevious = false;
    harmonicHistory = false;
    lowestBefore = 0.0f;
    lowestFrame = -1000000;
    return head - from;
}

void LayerStream::setSnapStrength (float strength) noexcept
{
    settings.snapStrength = std::isfinite (strength) ? std::clamp (strength, 0.0f, 1.0f) : 0.0f;
    if (settings.chordPcs != 0 && asset != nullptr)
        buildShifts();  // (how far to the chord: the snap's)
}

LayerStream::RingView LayerStream::ringView (int b) const noexcept
{
    // A window keeps the finished samples grains may read, [from, ready), and the sums in
    // progress that later frames add to, [ready, to).
    const BandRing& r = bandRing (b);
    const std::int64_t complete = static_cast<std::int64_t> (firstFrame - 1) * asset->hop + asset->fftSize / 2;
    const std::int64_t ready = readyEnd() / r.down, to = writeEnd / r.down;
    const std::int64_t from = std::max (complete / r.down, ready - static_cast<std::int64_t> (ringSize()) / r.down);
    return { { const_cast<dsp::half*> (store[0].data()) + r.offset, const_cast<dsp::half*> (store[1].data()) + r.offset },
             { const_cast<float*> (partials[0].data()) + r.partial, const_cast<float*> (partials[1].data()) + r.partial },
             r.capacity - 1,
             static_cast<std::size_t> (r.size) - 1,
             from,
             ready,
             to };
}

void LayerStream::capture (StartWindow& w) const
{
    w.asset = asset;
    w.layer = layer;
    w.layout = bandLayout;
    w.soloBand = solo;
    w.settings = settings;
    w.ringCapacity = ringMask + 1;
    w.firstFrame = firstFrame;
    w.frame = frame;
    w.previousFrame = previousFrame;
    w.havePrevious = havePrevious;
    w.writeEnd = writeEnd;
    std::size_t regions = 0;
    if (havePrevious)
        regions = asset->regionStart[static_cast<std::size_t> (previousFrame) + 1] - asset->regionStart[static_cast<std::size_t> (previousFrame)];
    w.theta.assign (thetaPrevious.begin(), thetaPrevious.begin() + static_cast<std::ptrdiff_t> (regions));
    const int count = numBands();
    w.spans.resize (static_cast<std::size_t> (count));
    std::size_t total = 0, totalPartial = 0;
    for (int b = 0; b < count; ++b)
    {
        const RingView v = ringView (b);
        const auto finished = static_cast<std::size_t> (std::max<std::int64_t> (0, v.ready - v.from));
        const auto inProgress = static_cast<std::size_t> (std::max<std::int64_t> (0, v.to - v.ready));
        w.spans[static_cast<std::size_t> (b)] = { v.from, finished, total, inProgress, totalPartial };
        total += finished;
        totalPartial += inProgress;
    }
    for (int c = 0; c < 2; ++c)
    {
        w.samples[c].resize (total);
        w.partial[c].resize (totalPartial);
        for (int b = 0; b < count; ++b)
        {
            const RingView v = ringView (b);
            const StartWindow::Span& span = w.spans[static_cast<std::size_t> (b)];
            for (std::size_t i = 0; i < span.count; ++i)
                w.samples[c][span.offset + i] = v.data[c][static_cast<std::size_t> (v.from + static_cast<std::int64_t> (i)) & v.mask];
            for (std::size_t i = 0; i < span.partialCount; ++i)
                w.partial[c][span.partialOffset + i] = v.partial[c][static_cast<std::size_t> (v.ready + static_cast<std::int64_t> (i)) & v.partialMask];
        }
    }
}

bool LayerStream::restore (const StartWindow& w, const StartWindow* staticPart) noexcept
{
    if (w.asset != asset || w.layer != layer || w.ringCapacity != ringMask + 1 || w.theta.size() > thetaPrevious.size())
        return false;
    const LayerMaterial keep = material;  // (start() turns it off; a restored stream keeps the one set)
    const bool started = start (w.settings, w.firstFrame, w.layout, w.soloBand);
    setMaterial (keep);
    if (! started || bandLayout != w.layout || solo != w.soloBand)
        return false;
    if (staticPart != nullptr
        && (w.settings.withStatic || staticPart->asset != asset || staticPart->layer != layer || staticPart->layout != w.layout
            || staticPart->ringCapacity != w.ringCapacity || staticPart->firstFrame != w.firstFrame || staticPart->frame != w.frame
            || staticPart->writeEnd != w.writeEnd || staticPart->settings.withPitched || ! staticPart->settings.withStatic
            || staticPart->spans.size() != w.spans.size()))
        return false;
    // The rings as they stood when the window was captured: the spans must match them exactly.
    const int count = numBands();
    const int startFrame = frame;
    const std::int64_t startWriteEnd = writeEnd;
    frame = w.frame;  // (past start()'s againEnd: nothing to render again)
    writeEnd = w.writeEnd;
    auto inside = [] (const StartWindow& window, const StartWindow::Span& span) {
        return span.offset + span.count <= window.samples[0].size() && span.offset + span.count <= window.samples[1].size()
            && span.partialOffset + span.partialCount <= window.partial[0].size()
            && span.partialOffset + span.partialCount <= window.partial[1].size();
    };
    bool fits = count == static_cast<int> (w.spans.size());
    for (int b = 0; fits && b < count; ++b)
    {
        const StartWindow::Span& span = w.spans[static_cast<std::size_t> (b)];
        const RingView v = ringView (b);
        fits = span.from == v.from && static_cast<std::int64_t> (span.count) == std::max<std::int64_t> (0, v.ready - v.from)
            && static_cast<std::int64_t> (span.partialCount) == std::max<std::int64_t> (0, v.to - v.ready) && inside (w, span);
        if (fits && staticPart != nullptr)
        {
            const StartWindow::Span& other = staticPart->spans[static_cast<std::size_t> (b)];
            fits = other.from == span.from && other.count == span.count && other.partialCount == span.partialCount
                && inside (*staticPart, other);
        }
    }
    if (! fits)
    {
        frame = startFrame;
        writeEnd = startWriteEnd;
        return false;
    }
    for (int b = 0; b < count; ++b)
    {
        const StartWindow::Span& span = w.spans[static_cast<std::size_t> (b)];
        const StartWindow::Span* other = staticPart != nullptr ? &staticPart->spans[static_cast<std::size_t> (b)] : nullptr;
        const RingView v = ringView (b);
        for (int c = 0; c < 2; ++c)
        {
            const dsp::half* in = w.samples[c].data() + span.offset;
            const dsp::half* add = other != nullptr ? staticPart->samples[c].data() + other->offset : nullptr;
            for (std::size_t i = 0; i < span.count;)
            {
                // In up to two pieces around the ring's end.
                const std::size_t index = static_cast<std::size_t> (span.from + static_cast<std::int64_t> (i)) & v.mask;
                const std::size_t run = std::min (span.count - i, v.mask + 1 - index);
                if (add != nullptr)
                    for (std::size_t j = 0; j < run; ++j)
                        v.data[c][index + j] = dsp::floatToHalf (dsp::halfToFloat (in[i + j]) + dsp::halfToFloat (add[i + j]));
                else
                    std::memcpy (v.data[c] + index, in + i, run * sizeof (dsp::half));
                i += run;
            }
            const float* sums = w.partial[c].data() + span.partialOffset;
            const float* addSums = other != nullptr ? staticPart->partial[c].data() + other->partialOffset : nullptr;
            for (std::size_t i = 0; i < span.partialCount; ++i)
                v.partial[c][static_cast<std::size_t> (v.ready + static_cast<std::int64_t> (i)) & v.partialMask]
                    = addSums != nullptr ? sums[i] + addSums[i] : sums[i];
        }
    }
    for (int b = 0; b < count; ++b)
    {
        const RingView v = ringView (b);
        for (int c = 0; c < 2; ++c)
            std::memcpy (v.data[c] + v.mask + 1, v.data[c], ringPadding * sizeof (dsp::half));  // the copy of the start
    }
    std::copy (w.theta.begin(), w.theta.end(), thetaPrevious.begin());
    previousFrame = w.previousFrame;
    havePrevious = w.havePrevious;
    if (staticPart != nullptr)
        settings.withStatic = true;
    return true;
}

std::int64_t LayerStream::readyEnd() const noexcept
{
    // The next frame starts at frame x hop - n / 2, so everything before it is final. (Rendering
    // again: the frame the stream had reached; what is before it stays readable throughout.)
    return static_cast<std::int64_t> (std::max (frame, againEnd)) * asset->hop - asset->fftSize / 2;
}

std::int64_t LayerStream::validFrom() const noexcept
{
    // The first rendered frame lacks the frames before it until (first - 1) hop + n / 2; the
    // ring keeps the last ringSize() finished samples.
    const std::int64_t complete = static_cast<std::int64_t> (firstFrame - 1) * asset->hop + asset->fftSize / 2;
    return std::max (complete, readyEnd() - static_cast<std::int64_t> (ringSize()));
}

void LayerStream::read (std::int64_t from, int count, float* left, float* right) const noexcept
{
    if (count <= 0)
        return;
    // The part inside the valid range is copied (in up to two pieces around the ring's end);
    // the rest is zero.
    const std::int64_t end = from + count;
    const std::int64_t lo = std::clamp (validFrom(), from, end), hi = std::clamp (readyEnd(), lo, end);
    for (int c = 0; c < 2; ++c)
    {
        float* out = c == 0 ? left : right;
        std::fill (out, out + (lo - from), 0.0f);
        std::fill (out + (hi - from), out + count, 0.0f);
        if (hi <= lo)
            continue;
        const auto index = static_cast<std::size_t> (lo) & ringMask;
        const auto length = static_cast<std::size_t> (hi - lo);
        const std::size_t first = std::min (length, ringMask + 1 - index);
        toFloat (store[c].data() + index, out + (lo - from), first, foursOnly);
        toFloat (store[c].data(), out + (lo - from) + static_cast<std::ptrdiff_t> (first), length - first, foursOnly);
    }
}

void LayerStream::renderFrame() noexcept
{
    const int m = frame++;
    const bool inside = m >= 0 && m < asset->numFrames;
    if (inside && settings.withPitched)
    {
        const SlotAsset& a = *asset;
        const std::size_t first = a.regionStart[static_cast<std::size_t> (m)];
        const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (m) + 1] - first);
        const bool reworked = material.on();  // (stage 5c: its own moves, from the pitched share)
        if (! reworked)
            computeRegionRotations (a.regionHz.data() + first, a.regionPc.data() + first, a.regionCorrection.data() + first,
                                    a.regionPrev.data() + first, count, shiftRatio, settings.snapStrength,
                                    static_cast<float> (a.fftSize) / static_cast<float> (a.sampleRate),
                                    static_cast<float> (a.hop) / static_cast<float> (a.sampleRate),
                                    havePrevious && previousFrame == m - 1 ? thetaPrevious.data() : nullptr,
                                    delta.data(), theta.data(), rotCos.data(), rotSin.data());
        layerSpectrum (0, m);
        layerSpectrum (1, m);
        if (reworked)
            materialRotations (m);
        const bool moveStatic = movesStatic();
        if (moveStatic)
            takeStatic();
        // (2026-11-26) Tuned: the unpitched share moved first and through the comb while it is
        // alone in the spectrum, the pitched share added after (the moves add up, in any order).
        const bool tune = tunesStatic();
        if (tune)
        {
            if (moveStatic)
                moveStaticRegions (m);
            tuneStatic();
        }
        moveRegions (m);
        if (reworked && harmonicCount > 0)
            addRotatedRegions (harmonicRuns.data(), harmonicCos.data(), harmonicSin.data(), harmonicCount, pitched[0].data(), pitched[1].data(),
                               spectrum[0].data(), spectrum[1].data());
        if (moveStatic && ! tune)
            moveStaticRegions (m);
        else if (! moveStatic)
            haveStaticPrevious = false;
        theta.swap (thetaPrevious);
        harmonicHistory = reworked && material.excites();
        if (harmonicHistory)
        {
            harmonicTheta.swap (harmonicThetaPrevious);
            harmonicStamp.swap (harmonicStampPrevious);
        }
        previousFrame = m;
        havePrevious = true;
    }
    else
    {
        if (inside)
        {
            layerSpectrum (0, m);  // the unpitched share alone
            layerSpectrum (1, m);
            if (movesStatic())
            {
                takeStatic();
                moveStaticRegions (m);
            }
            if (tunesStatic())
                tuneStatic();
        }
        if (! inside || ! movesStatic())
            haveStaticPrevious = false;
        havePrevious = false;
        harmonicHistory = false;
    }
    if (bandLayout != nullptr)
        bandSynthesis (inside ? m : -1);
    else
        overlapAdd (inside ? m : -1);
}

void LayerStream::layerSpectrum (int c, int m) noexcept
{
    const SlotAsset& a = *asset;
    const dsp::half* mag = a.magnitudeFrame (c, m);
    const std::uint16_t* phase = a.phaseFrame (c, m);
    const std::uint8_t* share = a.pitchedShareFrame (m);
    float h = 1.0f;
    if (layer != wholeLayer)
        h = a.H[static_cast<std::size_t> (layer) * static_cast<std::size_t> (a.numFrames) + static_cast<std::size_t> (m)];
    else if (c == 0)
    {
        // The whole: every layer's share added back, sum_k W[b][k] H[k][m] (the magnitude plane
        // holds |X| / that), once per frame.
        const auto layers = static_cast<std::size_t> (a.numLayers);
        float column[16] {};
        for (std::size_t k = 0; k < std::min<std::size_t> (layers, 16); ++k)
            column[k] = a.H[k * static_cast<std::size_t> (a.numFrames) + static_cast<std::size_t> (m)];
        for (std::size_t b = 0; b < static_cast<std::size_t> (a.numBins); ++b)
        {
            const float* w = a.W.data() + b * layers;
            float sum = 0.0f;
            for (std::size_t k = 0; k < std::min<std::size_t> (layers, 16); ++k)
                sum += w[k] * column[k];
            weight[b] = sum;
        }
    }
    const float keepStatic = settings.withStatic ? settings.staticGain * materialStatic : 0.0f;
    const float pitchedGain = settings.pitchedGain;
    std::complex<float>* p = pitched[c].data();
    std::complex<float>* y = spectrum[c].data();
    const int nb = a.numBins;
    int b = 0;
#if GSS_HAVE_AVX2
    const __m256 h8 = _mm256_set1_ps (h), shareScale = _mm256_set1_ps (1.0f / 255.0f), static8 = _mm256_set1_ps (keepStatic);
    for (; ! foursOnly && b + 8 <= nb; b += 8)
    {
        const __m256 amp = _mm256_mul_ps (_mm256_mul_ps (_mm256_cvtph_ps (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (mag + b))),
                                                         _mm256_loadu_ps (weight.data() + b)), h8);
        const __m256 s = _mm256_mul_ps (_mm256_cvtepi32_ps (_mm256_cvtepu8_epi32 (_mm_loadl_epi64 (reinterpret_cast<const __m128i*> (share + b)))),
                                        shareScale);
        const __m256 pitchedAmp = _mm256_mul_ps (amp, s);
        const __m256 staticAmp = _mm256_mul_ps (_mm256_sub_ps (amp, pitchedAmp), static8);
        const __m256 pitchedOut = pitchedGain == 1.0f ? pitchedAmp : _mm256_mul_ps (pitchedAmp, _mm256_set1_ps (pitchedGain));
        __m256 cosine, sine;
        dsp::unitFromPhase (_mm256_cvtepu16_epi32 (_mm_loadu_si128 (reinterpret_cast<const __m128i*> (phase + b))), cosine, sine);
        storeComplex8 (p + b, _mm256_mul_ps (pitchedOut, cosine), _mm256_mul_ps (pitchedOut, sine));
        storeComplex8 (y + b, _mm256_mul_ps (staticAmp, cosine), _mm256_mul_ps (staticAmp, sine));
    }
#endif
#if GSS_HAVE_SIMD4_OPS
    // The same eight bins as two fours (line for line the loop above; change the two together).
    if (foursOnly || ! GSS_HAVE_AVX2)
    {
        namespace s4 = dsp::simd4;
        const s4::f4 h4 = s4::set1 (h), shareScale4 = s4::set1 (1.0f / 255.0f), static4 = s4::set1 (keepStatic), gain4 = s4::set1 (pitchedGain);
        for (; b + 8 <= nb; b += 8)
            for (int at = b; at < b + 8; at += 4)
            {
                const s4::f4 amp = s4::mul (s4::mul (s4::loadHalves (mag + at), s4::load (weight.data() + at)), h4);
                const s4::f4 s = s4::mul (s4::toFloat (s4::loadBytes (share + at)), shareScale4);
                const s4::f4 pitchedAmp = s4::mul (amp, s);
                const s4::f4 staticAmp = s4::mul (s4::sub (amp, pitchedAmp), static4);
                const s4::f4 pitchedOut = pitchedGain == 1.0f ? pitchedAmp : s4::mul (pitchedAmp, gain4);
                s4::f4 cosine, sine;
                s4::unitFromPhase (s4::loadWords (phase + at), cosine, sine);
                s4::storeComplex (p + at, s4::mul (pitchedOut, cosine), s4::mul (pitchedOut, sine));
                s4::storeComplex (y + at, s4::mul (staticAmp, cosine), s4::mul (staticAmp, sine));
            }
    }
#endif
    for (; b < nb; ++b)
    {
        const auto i = static_cast<std::size_t> (b);
        const float amp = dsp::halfToFloat (mag[b]) * weight[i] * h;
        const float pitchedAmp = amp * (static_cast<float> (share[b]) * (1.0f / 255.0f));
        const float staticAmp = (amp - pitchedAmp) * keepStatic;
        const float pitchedOut = pitchedAmp * pitchedGain;
        float cosine, sine;
        dsp::unitFromPhase (phase[b], cosine, sine);
        p[b] = { pitchedOut * cosine, pitchedOut * sine };
        y[b] = { staticAmp * cosine, staticAmp * sine };
    }
}

void LayerStream::moveRegions (int m) noexcept
{
    // Each region turns by its rotation and moves by its delta (both channels together).
    // Regions with no snap (pc < 0: outside the analysed band, or static as a whole) have no
    // pitched share (validateSlotAsset) and are skipped.
    const SlotAsset& a = *asset;
    const std::uint32_t first = a.regionStart[static_cast<std::size_t> (m)];
    const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (m) + 1] - first);
    const std::uint16_t* lo = a.regionLo.data() + first;
    const std::int8_t* pc = a.regionPc.data() + first;
    const int nb = a.numBins;
    int n = 0;
    for (int i = 0; i < count; ++i)
    {
        if (pc[i] < 0)
            continue;
        const int d = delta[static_cast<std::size_t> (i)];
        const int b0 = std::max (static_cast<int> (lo[i]), -d);
        const int b1 = std::min (i + 1 < count ? static_cast<int> (lo[i + 1]) : nb, nb - d);
        if (b0 < b1)
        {
            runs[static_cast<std::size_t> (n)] = { b0, b1, d };
            runCos[static_cast<std::size_t> (n)] = rotCos[static_cast<std::size_t> (i)];
            runSin[static_cast<std::size_t> (n)] = rotSin[static_cast<std::size_t> (i)];
            ++n;
        }
    }
    addRotatedRegions (runs.data(), runCos.data(), runSin.data(), n, pitched[0].data(), pitched[1].data(), spectrum[0].data(),
                       spectrum[1].data());
}

GrainSource LayerStream::grainSource (int band) const noexcept
{
    GrainSource source;
    if (band < 0 || band >= numBands())
        return source;  // a band this stream does not render: empty
    const BandRing& r = bandRing (band);
    source.ring16[0] = store[0].data() + r.offset;
    source.ring16[1] = store[1].data() + r.offset;
    source.mask = r.capacity - 1;
    source.rate = 1.0 / static_cast<double> (r.down);
    // Frame starts are multiples of the band's hop, so these divide exactly.
    const std::int64_t complete = (static_cast<std::int64_t> (firstFrame - 1) * asset->hop + asset->fftSize / 2) / r.down;
    source.readyEnd = readyEnd() / r.down;
    source.wrapFrom = source.readyEnd - static_cast<std::int64_t> (ringSize()) / r.down;
    source.validFrom = std::max (complete, source.wrapFrom);
    source.guard = asset->hop / r.down;
    return source;
}

void LayerStream::accumulateAgain (int c, const BandRing& r, std::int64_t from, std::int64_t fresh, std::int64_t hop, const float* time,
                                   const float* w, std::int64_t held, int since) noexcept
{
    float* part = partials[c].data() + r.partial;
    const auto size = static_cast<std::size_t> (r.size);
    const std::size_t pmask = size - 1;
    const std::int64_t end = from + r.size;
    // Positions this frame reaches first start from zero (as accumulate, which does it again).
    for (std::int64_t q = fresh; q < end;)
    {
        const std::size_t index = static_cast<std::size_t> (q) & pmask;
        const auto run = static_cast<std::size_t> (std::min<std::int64_t> (end - q, static_cast<std::int64_t> (size - index)));
        std::fill_n (part + index, run, 0.0f);
        q += static_cast<std::int64_t> (run);
    }
    // Hop by hop of the frame (the q-th: 3 - q frames before this one reached it, `earlier` of
    // them rendered again): the ring holds old x (1 - their shares) + their sum (the sums in
    // progress); this frame's share of what is left of the old goes out, the frame goes in.
    //   ring += frame - (ring - sum) x share / (1 - the earlier shares)
    // The first hop once three frames rendered again came before: the sum alone (accumulate).
    dsp::half* ring = store[c].data() + r.offset;
    const std::size_t smask = r.capacity - 1;
    const auto h = static_cast<std::size_t> (hop);
    const bool sumAlone = since >= 3;
    float* mix = againMix.data();
    for (int q = sumAlone ? 1 : 0; q < 4; ++q)
    {
        const std::int64_t at = from + static_cast<std::int64_t> (q) * hop;
        if (at >= held || h > againMix.size())
            break;
        const auto count = static_cast<std::size_t> (std::min<std::int64_t> (hop, held - at));
        const std::size_t si = static_cast<std::size_t> (at) & smask, pi = static_cast<std::size_t> (at) & pmask;
        const std::size_t firstRun = std::min (count, r.capacity - si);
        toFloat (ring + si, mix, firstRun, foursOnly);
        toFloat (ring, mix + firstRun, count - firstRun, foursOnly);
        const int earlier = std::min (3 - q, since);
        const float* wq = w + static_cast<std::size_t> (q) * h;
        const float* sums = part + pi;  // (a hop of the frame never wraps the sums' ring: both start at multiples of the hop)
        for (std::size_t i = 0; i < count; ++i)
        {
            float left = 1.0f;
            for (int j = 1; j <= earlier; ++j)
                left -= wq[i + static_cast<std::size_t> (j) * h] * wq[i + static_cast<std::size_t> (j) * h] * windowShare;
            const float share = wq[i] * wq[i] * windowShare / left;
            const float in = time != nullptr ? time[static_cast<std::size_t> (q) * h + i] * wq[i] : 0.0f;
            mix[i] = mix[i] + in - (mix[i] - sums[i]) * share;
        }
        toHalf (mix, ring + si, firstRun, foursOnly);
        toHalf (mix + firstRun, ring, count - firstRun, foursOnly);
        if (si < ringPadding)  // the copy of the start after the ring's end
            std::memcpy (ring + r.capacity + si, ring + si, std::min (firstRun, ringPadding - si) * sizeof (dsp::half));
        if (firstRun < count)
            std::memcpy (ring + r.capacity, ring, std::min (count - firstRun, ringPadding) * sizeof (dsp::half));
    }
    accumulate (c, r, from, fresh, hop, time, time != nullptr ? w : nullptr, sumAlone || from >= held);
}

void LayerStream::accumulate (int c, const BandRing& r, std::int64_t from, std::int64_t fresh, std::int64_t hop, const float* time,
                              const float* w, bool finish) noexcept
{
    float* part = partials[c].data() + r.partial;
    const auto size = static_cast<std::size_t> (r.size);
    const std::size_t pmask = size - 1;
    const std::int64_t end = from + r.size;
    // Positions this frame reaches first start from zero.
    for (std::int64_t q = fresh; q < end;)
    {
        const std::size_t index = static_cast<std::size_t> (q) & pmask;
        const auto run = static_cast<std::size_t> (std::min<std::int64_t> (end - q, static_cast<std::int64_t> (size - index)));
        std::fill_n (part + index, run, 0.0f);
        q += static_cast<std::int64_t> (run);
    }
    if (time != nullptr)
    {
        const std::size_t index = static_cast<std::size_t> (from) & pmask;
        const std::size_t firstPart = size - index;
        addWindowed (part + index, time, w, firstPart, foursOnly);
        addWindowed (part, time + firstPart, w + firstPart, size - firstPart, foursOnly);
    }
    if (! finish)
        return;
    // Its first hop is finished (the next frame starts after it): into the ring.
    dsp::half* ring = store[c].data() + r.offset;
    const std::size_t smask = r.capacity - 1;
    for (std::int64_t q = from; q < from + hop;)
    {
        const std::size_t pi = static_cast<std::size_t> (q) & pmask, si = static_cast<std::size_t> (q) & smask;
        const auto run = static_cast<std::size_t> (std::min<std::int64_t> (
            { from + hop - q, static_cast<std::int64_t> (size - pi), static_cast<std::int64_t> (r.capacity - si) }));
        toHalf (part + pi, ring + si, run, foursOnly);
        if (si < ringPadding)  // the copy of the start after the ring's end
            std::memcpy (ring + r.capacity + si, ring + si, std::min (run, ringPadding - si) * sizeof (dsp::half));
        q += static_cast<std::int64_t> (run);
    }
}

void LayerStream::bandSynthesis (int m) noexcept
{
    // Each band: its bins of the frame's spectrum times its weights, placed in a spectrum of
    // the band's size (pffft's ordered layout), inverse FFT, window, overlap-add at its rate.
    const int n = asset->fftSize;
    const std::int64_t start = static_cast<std::int64_t> (frame - 1) * asset->hop - n / 2;
    const TimeBandLayout& layout = *bandLayout;
    const std::size_t count = solo >= 0 ? 1 : layout.bands.size();
    for (std::size_t b = 0; b < count; ++b)
    {
        const TimeBand& band = layout.bands[solo >= 0 ? static_cast<std::size_t> (solo) : b];
        const BandRing& r = bandRings[b];
        const int size = band.fftSize;
        const std::int64_t bandStart = start / r.down, fresh = std::max (writeEnd / r.down, bandStart), hop = asset->hop / r.down;
        int level = 0;
        while ((32 << level) < size)
            ++level;
        const float* w = bandWindows[static_cast<std::size_t> (level)].data();
        // (rendered again, renderAgainFrom: over the finished samples the band's ring holds up to there)
        const bool again = frame - 1 < againEnd;
        const std::int64_t held = (static_cast<std::int64_t> (againEnd) * asset->hop - n / 2) / r.down;
        if (m < 0)
        {
            for (int c = 0; c < 2; ++c)  // outside the source: silence
            {
                if (again)
                    accumulateAgain (c, r, bandStart, fresh, hop, nullptr, w, held, frame - 1 - againFirst);
                else
                    accumulate (c, r, bandStart, fresh, hop, nullptr, nullptr);
            }
            continue;
        }
        dsp::RealFft& bandFft = *bandFfts[static_cast<std::size_t> (level)];
        const float* weights = layout.weights.data() + band.weightOffset;
        for (int c = 0; c < 2; ++c)
        {
            float* ordered = bandOrdered->data() + r.ordered + static_cast<std::size_t> (c) * static_cast<std::size_t> (size);
            const float* y = reinterpret_cast<const float*> (spectrum[c].data());
            int k = band.lo, end = band.hi;
            if (k == 0)
            {
                ordered[0] = y[0] * weights[0];  // DC: real part only
                ++k;
            }
            if (end > k && 2 * (end - 1) == size)
            {
                --end;
                ordered[1] = y[2 * end] * weights[end - band.lo];  // Nyquist of this size: real part only
            }
#if GSS_HAVE_AVX2
            for (; ! foursOnly && k + 4 <= end; k += 4)
            {
                const __m128 g4 = _mm_loadu_ps (weights + (k - band.lo));
                const __m256 g = _mm256_set_m128 (_mm_unpackhi_ps (g4, g4), _mm_unpacklo_ps (g4, g4));
                _mm256_storeu_ps (ordered + 2 * k, _mm256_mul_ps (_mm256_loadu_ps (y + 2 * k), g));
            }
#endif
#if GSS_HAVE_SIMD4_OPS
            if (foursOnly || ! GSS_HAVE_AVX2)
                for (; k + 4 <= end; k += 4)
                {
                    namespace s4 = dsp::simd4;
                    const s4::f4 g4 = s4::load (weights + (k - band.lo));
                    s4::store (ordered + 2 * k, s4::mul (s4::load (y + 2 * k), s4::doubledLow (g4)));
                    s4::store (ordered + 2 * k + 4, s4::mul (s4::load (y + 2 * k + 4), s4::doubledHigh (g4)));
                }
#endif
            for (; k < end; ++k)
            {
                const float g = weights[k - band.lo];
                ordered[2 * k] = y[2 * k] * g;
                ordered[2 * k + 1] = y[2 * k + 1] * g;
            }
            bandFft.inverseOrderedUnscaled (ordered, bandTime->data());
            if (again)
                accumulateAgain (c, r, bandStart, fresh, hop, bandTime->data(), w, held, frame - 1 - againFirst);
            else
                accumulate (c, r, bandStart, fresh, hop, bandTime->data(), w);
        }
    }
    writeEnd = std::max (writeEnd, start + n);
}

void LayerStream::overlapAdd (int m) noexcept
{
    const int n = asset->fftSize;
    const std::int64_t start = static_cast<std::int64_t> (frame - 1) * asset->hop - n / 2;
    const std::int64_t fresh = std::max (writeEnd, start);
    // (rendered again, renderAgainFrom: over the finished samples the ring holds up to there)
    const bool again = frame - 1 < againEnd;
    const std::int64_t held = static_cast<std::int64_t> (againEnd) * asset->hop - n / 2;
    for (int c = 0; c < 2; ++c)
    {
        if (m < 0)
        {
            if (again)  // outside the source: silence
                accumulateAgain (c, fullRing, start, fresh, asset->hop, nullptr, window.data(), held, frame - 1 - againFirst);
            else
                accumulate (c, fullRing, start, fresh, asset->hop, nullptr, nullptr);
            continue;
        }
        // The spectrum array is pffft's ordered layout once the Nyquist real part sits in the
        // (ignored) imaginary part of DC.
        float* ordered = reinterpret_cast<float*> (spectrum[c].data());
        ordered[1] = ordered[n];
        fft->inverseOrderedUnscaled (ordered, timeBuffer.data());
        if (again)
            accumulateAgain (c, fullRing, start, fresh, asset->hop, timeBuffer.data(), window.data(), held, frame - 1 - againFirst);
        else
            accumulate (c, fullRing, start, fresh, asset->hop, timeBuffer.data(), window.data());
    }
    writeEnd = std::max (writeEnd, start + n);
}

} // namespace gss
