#include "core/asset/Nmf.h"

#include "core/asset/Parallel.h"
#include "core/dsp/FastMath.h"  // GSS_HAVE_AVX2

#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>
#include <stdexcept>

namespace gss
{
namespace
{
constexpr float eps = 1e-12f;
// Templates and activations that die out shrink by a factor each iteration; holding them at
// this floor keeps them out of float's denormal range (slow on many CPUs), far below V's 1e-10.
constexpr float smallest = 1e-30f;

// One frame: the model WH (from templates Wt [layer][bin] and this frame's activations h),
// the ratio V / WH, and what the updates need from it: for the activations, sum_b W[k][b] r[b]
// (into numer[k]); for the templates, r[b] h[k] added to acc[k][b] (if acc is set).
void frameRatio (const float* v, const float* wt, std::size_t stride, int bins, int layers, const float* h, double* numer, float* acc)
{
    int b = 0;
#if GSS_HAVE_AVX2
    __m256 sums[16];
    for (int k = 0; k < layers; ++k)
        sums[k] = _mm256_setzero_ps();
    const __m256 floor8 = _mm256_set1_ps (eps);
    for (; b + 8 <= bins; b += 8)
    {
        __m256 wh = _mm256_setzero_ps();
        for (int k = 0; k < layers; ++k)
            wh = _mm256_fmadd_ps (_mm256_loadu_ps (wt + static_cast<std::size_t> (k) * stride + static_cast<std::size_t> (b)), _mm256_set1_ps (h[k]), wh);
        const __m256 r = _mm256_div_ps (_mm256_loadu_ps (v + b), _mm256_max_ps (wh, floor8));
        if (numer != nullptr)
            for (int k = 0; k < layers; ++k)
                sums[k] = _mm256_fmadd_ps (_mm256_loadu_ps (wt + static_cast<std::size_t> (k) * stride + static_cast<std::size_t> (b)), r, sums[k]);
        if (acc != nullptr)
            for (int k = 0; k < layers; ++k)
            {
                float* a = acc + static_cast<std::size_t> (k) * stride + static_cast<std::size_t> (b);
                _mm256_storeu_ps (a, _mm256_fmadd_ps (r, _mm256_set1_ps (h[k]), _mm256_loadu_ps (a)));
            }
    }
    if (numer != nullptr)
        for (int k = 0; k < layers; ++k)
        {
            alignas (32) float lanes[8];
            _mm256_store_ps (lanes, sums[k]);
            for (float x : lanes)
                numer[k] += x;
        }
#endif
    for (; b < bins; ++b)
    {
        float wh = 0.0f;
        for (int k = 0; k < layers; ++k)
            wh += wt[static_cast<std::size_t> (k) * stride + static_cast<std::size_t> (b)] * h[k];
        const float r = v[b] / std::max (wh, eps);
        if (numer != nullptr)
            for (int k = 0; k < layers; ++k)
                numer[k] += static_cast<double> (wt[static_cast<std::size_t> (k) * stride + static_cast<std::size_t> (b)]) * r;
        if (acc != nullptr)
            for (int k = 0; k < layers; ++k)
                acc[static_cast<std::size_t> (k) * stride + static_cast<std::size_t> (b)] += r * h[k];
    }
}
} // namespace

NmfResult factorise (const float* V, int numFrames, int numBins, int layers, int iterations, double binHz, std::uint64_t seed,
                     int threads, bool trackDivergence, const std::atomic<bool>* cancel)
{
    if (numFrames < 1 || numBins < 1 || layers < 1 || layers > 16 || iterations < 0)
        throw std::invalid_argument ("factorise: needs frames, bins, 1 to 16 layers and iterations >= 0");
    threads = std::clamp (threads, 1, 64);
    const auto frames = static_cast<std::size_t> (numFrames), bins = static_cast<std::size_t> (numBins), k = static_cast<std::size_t> (layers);
    // Templates as [layer][bin] (eight bins at a time), activations [layer][frame].
    std::vector<float> wt (k * bins), h (k * frames);
    std::mt19937_64 rng (seed);
    std::uniform_real_distribution<double> uni (0.0, 1.0);
    for (std::size_t b = 0; b < bins; ++b)  // the prototype's draw order: W (bins x k), then H (k x frames)
        for (std::size_t j = 0; j < k; ++j)
            wt[j * bins + b] = static_cast<float> (uni (rng) + 0.1);
    for (auto& x : h)
        x = static_cast<float> (uni (rng) + 0.1);
    // Scale both so the model's mean matches V's.
    {
        double meanV = 0.0, meanWH = 0.0;
        for (std::size_t i = 0; i < frames * bins; ++i)
            meanV += V[i];
        meanV /= static_cast<double> (frames * bins);
        for (std::size_t j = 0; j < k; ++j)
            meanWH += std::accumulate (wt.begin() + static_cast<std::ptrdiff_t> (j * bins), wt.begin() + static_cast<std::ptrdiff_t> ((j + 1) * bins), 0.0)
                    * std::accumulate (h.begin() + static_cast<std::ptrdiff_t> (j * frames), h.begin() + static_cast<std::ptrdiff_t> ((j + 1) * frames), 0.0);
        meanWH /= static_cast<double> (frames * bins);
        const auto scale = static_cast<float> (std::sqrt (meanV / std::max (meanWH, 1e-300)));
        for (auto& x : wt)
            x *= scale;
        for (auto& x : h)
            x *= scale;
    }

    // Partial sums of the template update over fixed blocks of frames (at most 64 blocks, so
    // the scratch stays small; the block size depends on the length only, not on the threads).
    const int blockFrames = std::max (32, (numFrames + 63) / 64);
    const int numBlocks = (numFrames + blockFrames - 1) / blockFrames;
    std::vector<float> partial (static_cast<std::size_t> (numBlocks) * k * bins);
    std::vector<float> numerW (k * bins);
    NmfResult result;
    for (int iteration = 0; iteration < iterations; ++iteration)
    {
        throwIfCancelled (cancel);
        // Activations: H *= (W^T (V / WH)) / column sums of W.
        std::vector<double> colsum (k, 0.0);
        for (std::size_t j = 0; j < k; ++j)
            colsum[j] = std::accumulate (wt.begin() + static_cast<std::ptrdiff_t> (j * bins), wt.begin() + static_cast<std::ptrdiff_t> ((j + 1) * bins), 0.0);
        parallelFor (numFrames, threads, [&] (int begin, int end, int) {
            float hm[16];
            double numer[16];
            for (int m = begin; m < end; ++m)
            {
                for (std::size_t j = 0; j < k; ++j)
                {
                    hm[j] = h[j * frames + static_cast<std::size_t> (m)];
                    numer[j] = 0.0;
                }
                frameRatio (V + static_cast<std::size_t> (m) * bins, wt.data(), bins, numBins, layers, hm, numer, nullptr);
                for (std::size_t j = 0; j < k; ++j)
                    h[j * frames + static_cast<std::size_t> (m)] = std::max (static_cast<float> (hm[j] * numer[j] / std::max (colsum[j], 1e-300)), smallest);
            }
        });
        // Templates: W *= ((V / WH) H^T) / row sums of H, summed block by block in order.
        parallelFor (numBlocks, threads, [&] (int begin, int end, int) {
            float hm[16];
            for (int blk = begin; blk < end; ++blk)
            {
                float* acc = partial.data() + static_cast<std::size_t> (blk) * k * bins;
                std::fill_n (acc, k * bins, 0.0f);
                for (int m = blk * blockFrames; m < std::min (numFrames, (blk + 1) * blockFrames); ++m)
                {
                    for (std::size_t j = 0; j < k; ++j)
                        hm[j] = h[j * frames + static_cast<std::size_t> (m)];
                    frameRatio (V + static_cast<std::size_t> (m) * bins, wt.data(), bins, numBins, layers, hm, nullptr, acc);
                }
            }
        });
        std::vector<double> rowsum (k, 0.0);
        for (std::size_t j = 0; j < k; ++j)
            rowsum[j] = std::accumulate (h.begin() + static_cast<std::ptrdiff_t> (j * frames), h.begin() + static_cast<std::ptrdiff_t> ((j + 1) * frames), 0.0);
        parallelFor (static_cast<int> (k * bins), threads, [&] (int begin, int end, int) {
            for (int i = begin; i < end; ++i)
            {
                double sum = 0.0;
                for (int blk = 0; blk < numBlocks; ++blk)
                    sum += partial[static_cast<std::size_t> (blk) * k * bins + static_cast<std::size_t> (i)];
                numerW[static_cast<std::size_t> (i)] = static_cast<float> (sum);
            }
        });
        for (std::size_t j = 0; j < k; ++j)
        {
            const double inv = 1.0 / std::max (rowsum[j], 1e-300);
            double total = 0.0;
            for (std::size_t b = 0; b < bins; ++b)
            {
                float& w = wt[j * bins + b];
                w = std::max (static_cast<float> (static_cast<double> (w) * numerW[j * bins + b] * inv), smallest);
                total += w;
            }
            // Columns of W sum to 1; H takes the scale.
            const double norm = std::max (total, 1e-300);
            for (std::size_t b = 0; b < bins; ++b)
                wt[j * bins + b] = static_cast<float> (wt[j * bins + b] / norm);
            for (std::size_t m = 0; m < frames; ++m)
                h[j * frames + m] = static_cast<float> (h[j * frames + m] * norm);
        }
        if (trackDivergence)
        {
            double d = 0.0;
            for (std::size_t m = 0; m < frames; ++m)
                for (std::size_t b = 0; b < bins; ++b)
                {
                    double wh = 0.0;
                    for (std::size_t j = 0; j < k; ++j)
                        wh += static_cast<double> (wt[j * bins + b]) * h[j * frames + m];
                    wh = std::max (wh, 1e-12);
                    const double v = V[m * bins + b];
                    d += (v > 0.0 ? v * std::log (v / wh) : 0.0) - v + wh;
                }
            result.divergence.push_back (d);
        }
    }

    // Dark to bright: the log-frequency centroid of each template, bins from 50 Hz up.
    std::vector<double> centroid (k, 0.0);
    for (std::size_t j = 0; j < k; ++j)
    {
        double num = 0.0, den = 0.0;
        for (std::size_t b = 1; b < bins; ++b)
        {
            const double f = static_cast<double> (b) * binHz;
            if (f < 50.0)
                continue;
            num += std::log (f) * wt[j * bins + b];
            den += wt[j * bins + b];
        }
        centroid[j] = den > 0.0 ? num / den : 0.0;
    }
    std::vector<std::size_t> order (k);
    std::iota (order.begin(), order.end(), std::size_t { 0 });
    std::stable_sort (order.begin(), order.end(), [&] (std::size_t a, std::size_t b) { return centroid[a] < centroid[b]; });
    result.W.assign (bins * k, 0.0f);
    result.H.assign (k * frames, 0.0f);
    for (std::size_t j = 0; j < k; ++j)
    {
        const std::size_t from = order[j];
        for (std::size_t b = 0; b < bins; ++b)
            result.W[b * k + j] = wt[from * bins + b];
        std::copy_n (h.begin() + static_cast<std::ptrdiff_t> (from * frames), frames, result.H.begin() + static_cast<std::ptrdiff_t> (j * frames));
    }
    return result;
}

} // namespace gss
