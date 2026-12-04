#include "core/asset/Transients.h"

#include "core/asset/Parallel.h"
#include "core/dsp/RealFft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace gss
{
namespace
{
constexpr double twoPi = 6.283185307179586476925286766559;
constexpr float tiny = 1e-20f;

int reflect (int i, int count) noexcept
{
    // scipy's mode 'reflect': d c b a | a b c d | d c b a
    while (i < 0 || i >= count)
        i = i < 0 ? -i - 1 : 2 * count - 1 - i;
    return i;
}

// Median of `window` values around each of `count` values of `in` (stride `stride`), with
// reflected edges, by a sorted window that drops one value and takes one per step.
void slidingMedian (const float* in, std::size_t stride, int count, int window, float* out, std::size_t outStride,
                    std::vector<float>& sorted)
{
    const int half = window / 2;
    sorted.clear();
    for (int i = -half; i <= half; ++i)
        sorted.push_back (in[static_cast<std::size_t> (reflect (i, count)) * stride]);
    std::sort (sorted.begin(), sorted.end());
    for (int i = 0; i < count; ++i)
    {
        out[static_cast<std::size_t> (i) * outStride] = sorted[static_cast<std::size_t> (half)];
        if (i + 1 == count)
            break;
        const float leaving = in[static_cast<std::size_t> (reflect (i - half, count)) * stride];
        const float entering = in[static_cast<std::size_t> (reflect (i + half + 1, count)) * stride];
        sorted.erase (std::lower_bound (sorted.begin(), sorted.end(), leaving));
        sorted.insert (std::upper_bound (sorted.begin(), sorted.end(), entering), entering);
    }
}

std::vector<float> periodicHann (int n)
{
    std::vector<float> w (static_cast<std::size_t> (n));
    for (int i = 0; i < n; ++i)
        w[static_cast<std::size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (twoPi * i / n));
    return w;
}
} // namespace

void splitTransients (const float* const* input, int numChannels, int numSamples, float* const* transient, int threads,
                      const TransientOptions& o, const std::atomic<bool>* cancel)
{
    const int n = o.fftSize, hop = o.hop, half = n / 2, numBins = n / 2 + 1;
    if (n < 32 || (n & (n - 1)) != 0 || hop <= 0 || hop > n / 2 || o.riseDb <= 0.0f || o.riseFrames < 1 || o.freqSmooth < 1
        || o.kernel < 1 || o.kernel % 2 == 0 || o.tonalKernel < 1 || o.tonalKernel % 2 == 0 || ! (o.vertHi > o.vertLo)
        || ! (o.tonalHiDb > o.tonalLoDb))
        throw std::invalid_argument ("splitTransients: bad options");
    if (numChannels < 1 || numChannels > 2)
        throw std::invalid_argument ("splitTransients needs one or two channels");
    if (numSamples <= 0)
        return;
    threads = std::clamp (threads, 1, 64);
    for (int c = 0; c < numChannels; ++c)
        for (int i = 0; i < numSamples; ++i)
            if (! std::isfinite (input[c][i]))
                throw std::invalid_argument ("splitTransients needs finite samples");
    const int numFrames = (numSamples + hop - 1) / hop + 1;
    const auto nb = static_cast<std::size_t> (numBins), frames = static_cast<std::size_t> (numFrames);
    const std::vector<float> window = periodicHann (n);
    auto frameSpectrum = [&] (dsp::RealFft& fft, std::vector<float>& buffer, const float* src, int m, std::complex<float>* out) {
        const int begin = m * hop - half;
        for (int i = 0; i < n; ++i)
        {
            const int s = begin + i;
            buffer[static_cast<std::size_t> (i)] = s >= 0 && s < numSamples ? src[s] * window[static_cast<std::size_t> (i)] : 0.0f;
        }
        fft.forward (buffer.data(), out);
    };

    // 1. Linked magnitude (the square root of the summed power) [frame][bin].
    std::vector<float> magnitude (frames * nb);
    parallelFor (numFrames, threads, [&] (int begin, int end, int) {
        dsp::RealFft fft (n);
        std::vector<float> buffer (static_cast<std::size_t> (n));
        std::vector<std::complex<float>> spec (nb);
        std::vector<double> power (nb);
        for (int m = begin; m < end; ++m)
        {
            std::fill (power.begin(), power.end(), 0.0);
            for (int c = 0; c < numChannels; ++c)
            {
                frameSpectrum (fft, buffer, input[c], m, spec.data());
                for (std::size_t b = 0; b < nb; ++b)
                    power[b] += std::norm (std::complex<double> (spec[b]));
            }
            float* out = magnitude.data() + static_cast<std::size_t> (m) * nb;
            for (std::size_t b = 0; b < nb; ++b)
                out[b] = static_cast<float> (std::sqrt (power[b]));
        }
    });

    throwIfCancelled (cancel);
    // 2. Level (5-bin mean, edges repeated) and the floor 100 dB under the loudest cell.
    std::vector<float> level (frames * nb);
    std::vector<float> loudest (static_cast<std::size_t> (threads), -std::numeric_limits<float>::infinity());
    parallelFor (numFrames, threads, [&] (int begin, int end, int worker) {
        const int halfSmooth = std::max (1, o.freqSmooth) / 2, size = std::max (1, o.freqSmooth);
        float top = -std::numeric_limits<float>::infinity();
        for (int m = begin; m < end; ++m)
        {
            const float* p = magnitude.data() + static_cast<std::size_t> (m) * nb;
            float* l = level.data() + static_cast<std::size_t> (m) * nb;
            for (int b = 0; b < numBins; ++b)
            {
                double sum = 0.0;
                for (int i = b - halfSmooth; i < b - halfSmooth + size; ++i)
                {
                    const double x = p[std::clamp (i, 0, numBins - 1)];
                    sum += x * x;
                }
                l[b] = static_cast<float> (10.0 * std::log10 (std::max (sum / size, 0.0) + tiny));
                top = std::max (top, l[b]);
            }
        }
        loudest[static_cast<std::size_t> (worker)] = top;
    });
    const float floorLevel = *std::max_element (loudest.begin(), loudest.end()) - o.floorDb;

    throwIfCancelled (cancel);
    // 3. Raw transientness per cell: rise x shape x (1 - tonal), cells under the floor left out.
    std::vector<float> raw (frames * nb);
    parallelFor (numFrames, threads, [&] (int begin, int end, int) {
        std::vector<float> vertical (nb), around (nb), horizontal (nb), sorted, column (static_cast<std::size_t> (o.kernel));
        std::vector<const float*> rows (static_cast<std::size_t> (o.kernel));
        const int timeHalf = o.kernel / 2;
        for (int m = begin; m < end; ++m)
        {
            const float* mag = magnitude.data() + static_cast<std::size_t> (m) * nb;
            const float* l = level.data() + static_cast<std::size_t> (m) * nb;
            slidingMedian (mag, 1, numBins, o.kernel, vertical.data(), 1, sorted);
            slidingMedian (mag, 1, numBins, o.tonalKernel, around.data(), 1, sorted);
            // Across time: the median of the bin's magnitude over the 17 frames around.
            for (int t = 0; t < o.kernel; ++t)
                rows[static_cast<std::size_t> (t)] = magnitude.data() + static_cast<std::size_t> (reflect (m + t - timeHalf, numFrames)) * nb;
            for (std::size_t b = 0; b < nb; ++b)
            {
                for (int t = 0; t < o.kernel; ++t)
                    column[static_cast<std::size_t> (t)] = rows[static_cast<std::size_t> (t)][b];
                std::nth_element (column.begin(), column.begin() + timeHalf, column.end());
                horizontal[b] = column[static_cast<std::size_t> (timeHalf)];
            }
            float* out = raw.data() + static_cast<std::size_t> (m) * nb;
            for (std::size_t b = 0; b < nb; ++b)
            {
                double before = 0.0;
                for (int lag = 1; lag <= o.riseFrames; ++lag)
                    before += m - lag >= 0 ? level[static_cast<std::size_t> (m - lag) * nb + b] : floorLevel;
                before /= o.riseFrames;
                const double rise = std::clamp ((l[b] - before) / o.riseDb, 0.0, 1.0);
                const double v2 = static_cast<double> (vertical[b]) * vertical[b];
                const double share = v2 / (v2 + static_cast<double> (horizontal[b]) * horizontal[b] + tiny);
                const double shape = std::clamp ((share - o.vertLo) / (o.vertHi - o.vertLo), 0.0, 1.0);
                const double peakDb = 20.0 * std::log10 ((mag[b] + 1e-12) / (around[b] + 1e-12));
                const double tonal = std::clamp ((peakDb - o.tonalLoDb) / (o.tonalHiDb - o.tonalLoDb), 0.0, 1.0);
                out[b] = l[b] < floorLevel ? 0.0f : static_cast<float> (rise * shape * (1.0 - tonal));
            }
        }
    });
    magnitude.clear();
    magnitude.shrink_to_fit();
    level.clear();
    level.shrink_to_fit();

    throwIfCancelled (cancel);
    // 4. The masked spectra back to time, the mask held over frames t-1 .. t+3. Frames go in
    // fixed chunks (at least n / hop frames, so chunks two apart never touch the same samples),
    // even chunks then odd ones: no two threads add to the same samples at once, and every
    // sample gets its frames in the same order whatever the thread count.
    constexpr float hold[5] = { 0.5f, 1.0f, 1.0f, 0.7f, 0.4f };  // raw of frame t+1, t, t-1, t-2, t-3
    for (int c = 0; c < numChannels; ++c)
        std::fill_n (transient[c], numSamples, 0.0f);
    const int chunk = std::max (32, n / hop);
    const int numChunks = (numFrames + chunk - 1) / chunk;
    for (int parity = 0; parity < 2; ++parity)
    {
        const int chunks = (numChunks - parity + 1) / 2;
        parallelFor (chunks, threads, [&] (int begin, int end, int) {
            dsp::RealFft fft (n);
            std::vector<float> buffer (static_cast<std::size_t> (n)), time (static_cast<std::size_t> (n)), mask (nb);
            std::vector<std::complex<float>> spec (nb);
            for (int i = begin; i < end; ++i)
            {
                const int k = 2 * i + parity;
                for (int m = k * chunk; m < std::min (numFrames, (k + 1) * chunk); ++m)
                {
                    for (std::size_t b = 0; b < nb; ++b)
                    {
                        float held = 0.0f;
                        for (int j = 0; j < 5; ++j)
                        {
                            const int source = m + 1 - j;
                            if (source >= 0 && source < numFrames)
                                held = std::max (held, hold[j] * raw[static_cast<std::size_t> (source) * nb + b]);
                        }
                        mask[b] = std::min (held, 1.0f);
                    }
                    const int start = m * hop - half;
                    for (int ch = 0; ch < numChannels; ++ch)
                    {
                        frameSpectrum (fft, buffer, input[ch], m, spec.data());
                        for (std::size_t b = 0; b < nb; ++b)
                            spec[b] *= mask[b];
                        fft.inverse (spec.data(), time.data());
                        for (int s = std::max (0, -start); s < n && start + s < numSamples; ++s)
                            transient[ch][start + s] += time[static_cast<std::size_t> (s)] * window[static_cast<std::size_t> (s)];
                    }
                }
            }
        });
    }
    // Normalise by the summed squared windows of the frames covering each sample.
    parallelFor (numSamples, threads, [&] (int begin, int end, int) {
        for (int s = begin; s < end; ++s)
        {
            double sum = 0.0;
            const int last = std::min (numFrames - 1, (s + half) / hop);
            for (int m = std::max (0, (s + half - n + hop) / hop); m <= last; ++m)
            {
                const int i = s - (m * hop - half);
                if (i >= 0 && i < n)
                    sum += static_cast<double> (window[static_cast<std::size_t> (i)]) * window[static_cast<std::size_t> (i)];
            }
            const float scale = sum > 1e-8 ? static_cast<float> (1.0 / sum) : 0.0f;
            for (int ch = 0; ch < numChannels; ++ch)
                transient[ch][s] *= scale;
        }
    });
}

} // namespace gss
