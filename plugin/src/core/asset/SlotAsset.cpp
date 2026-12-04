#include "core/asset/SlotAsset.h"

#include "core/asset/Nmf.h"
#include "core/asset/Parallel.h"
#include "core/dsp/RealFft.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <random>
#include <stdexcept>

namespace gss
{
namespace
{
constexpr double twoPi = 6.283185307179586476925286766559;
constexpr float maxHalf = 65000.0f;

double princarg (double phase) noexcept
{
    return phase - twoPi * std::floor ((phase + 0.5 * twoPi) / twoPi);
}

// Periodic Hann window, as the prototype's STFT.
std::vector<float> hann (int n)
{
    std::vector<float> w (static_cast<std::size_t> (n));
    for (int i = 0; i < n; ++i)
        w[static_cast<std::size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (twoPi * i / n));
    return w;
}

// Smooth positive spectral bumps (W) and slowly varying activations (H) that follow the
// frame's level, as real NMF output does: same shapes and cost profile, for the engine
// benchmarks until the NMF port lands. `level` is the mean linked magnitude of each frame.
void standInNmf (SlotAsset& a, const std::vector<float>& level, std::uint64_t seed)
{
    const int k = a.numLayers;
    std::mt19937_64 rng (seed);
    std::uniform_real_distribution<float> uni (0.0f, 1.0f);
    a.W.assign (static_cast<std::size_t> (a.numBins) * static_cast<std::size_t> (k), 0.0f);
    a.H.assign (static_cast<std::size_t> (k) * static_cast<std::size_t> (a.numFrames), 0.0f);
    const double fLo = std::log (40.0), fHi = std::log (0.45 * a.sampleRate);
    for (int j = 0; j < k; ++j)
    {
        const double centre = fLo + (fHi - fLo) * (j + 0.5) / k;
        const double width = (fHi - fLo) / k;
        for (int b = 1; b < a.numBins; ++b)
        {
            const double f = std::log (static_cast<double> (b) * a.sampleRate / a.fftSize);
            const double z = (f - centre) / width;
            a.W[static_cast<std::size_t> (b) * static_cast<std::size_t> (k) + static_cast<std::size_t> (j)]
                = static_cast<float> (0.02 + std::exp (-0.5 * z * z));
        }
        a.W[static_cast<std::size_t> (j)] = 0.02f;
        float drift = 0.5f + uni (rng);
        for (int m = 0; m < a.numFrames; ++m)
        {
            drift = std::clamp (drift + 0.15f * (uni (rng) - 0.5f), 0.05f, 2.0f);
            a.H[static_cast<std::size_t> (j) * static_cast<std::size_t> (a.numFrames) + static_cast<std::size_t> (m)]
                = drift * std::max (level[static_cast<std::size_t> (m)], 1e-6f);
        }
    }
}

// The transient part's layer activations (SlotAsset::transientH): per frame, the linked
// magnitude of a transientSpectrumSize Hann frame centred on it, fitted by KL multiplicative
// updates of H alone, W held fixed (folded to those bins by taking the mean of the bins each
// covers, as restSpectrum folds), from the rest's activations. Frames without transient energy
// keep the rest's. Each frame on its own: the same for any thread count.
void fitTransientActivations (SlotAsset& a, int threads, const std::atomic<bool>* cancel)
{
    constexpr int iterations = 40;
    const int size = SlotAsset::transientSpectrumSize, bins = size / 2 + 1, half = size / 2;
    const int ratio = a.fftSize / size;
    const auto k = static_cast<std::size_t> (a.numLayers), frames = static_cast<std::size_t> (a.numFrames);
    std::vector<double> w (static_cast<std::size_t> (bins) * k, 0.0), columns (k, 0.0);
    std::vector<int> taken (static_cast<std::size_t> (bins), 0);
    for (int b = 0; b < a.numBins; ++b)
    {
        const auto c = static_cast<std::size_t> (std::min (bins - 1, (b + ratio / 2) / ratio));
        ++taken[c];
        for (std::size_t j = 0; j < k; ++j)
            w[c * k + j] += a.W[static_cast<std::size_t> (b) * k + j];
    }
    for (std::size_t c = 0; c < static_cast<std::size_t> (bins); ++c)
        for (std::size_t j = 0; j < k; ++j)
        {
            w[c * k + j] = w[c * k + j] / std::max (1, taken[c]) + 1e-12;
            columns[j] += w[c * k + j];
        }
    a.transientH = a.H;
    const auto window = hann (size);
    parallelFor (a.numFrames, threads, [&] (int begin, int end, int) {
        dsp::RealFft fft (size);
        std::vector<float> frame (static_cast<std::size_t> (size));
        std::vector<std::complex<float>> spec (static_cast<std::size_t> (bins));
        std::vector<double> v (static_cast<std::size_t> (bins)), quotient (static_cast<std::size_t> (bins)), h (k);
        for (int m = begin; m < end; ++m)
        {
            if ((m - begin) % 32 == 0)
                throwIfCancelled (cancel);
            std::fill (v.begin(), v.end(), 0.0);
            for (int c = 0; c < 2; ++c)
            {
                const dsp::half* x = a.transientChannel (c);
                for (int j = 0; j < size; ++j)
                {
                    const int s = m * a.hop - half + j;
                    frame[static_cast<std::size_t> (j)] = s >= 0 && s < a.numSamples ? dsp::halfToFloat (x[s]) * window[static_cast<std::size_t> (j)] : 0.0f;
                }
                fft.forward (frame.data(), spec.data());
                for (int b = 0; b < bins; ++b)
                    v[static_cast<std::size_t> (b)] += std::norm (spec[static_cast<std::size_t> (b)]);
            }
            double energy = 0.0;
            for (double& value : v)
            {
                energy += value;
                value = std::sqrt (value);
            }
            if (energy < 1e-12)
                continue;
            double total = 0.0;
            for (std::size_t j = 0; j < k; ++j)
                total += a.H[j * frames + static_cast<std::size_t> (m)];
            for (std::size_t j = 0; j < k; ++j)  // every layer may take part (a zero never grows)
                h[j] = a.H[j * frames + static_cast<std::size_t> (m)] + 1e-3 * total / static_cast<double> (k) + 1e-30;
            for (int it = 0; it < iterations; ++it)
            {
                for (std::size_t b = 0; b < static_cast<std::size_t> (bins); ++b)
                {
                    double model = 1e-30;
                    for (std::size_t j = 0; j < k; ++j)
                        model += w[b * k + j] * h[j];
                    quotient[b] = v[b] / model;
                }
                for (std::size_t j = 0; j < k; ++j)
                {
                    double sum = 0.0;
                    for (std::size_t b = 0; b < static_cast<std::size_t> (bins); ++b)
                        sum += w[b * k + j] * quotient[b];
                    h[j] *= sum / columns[j];
                }
            }
            for (std::size_t j = 0; j < k; ++j)
                a.transientH[j * frames + static_cast<std::size_t> (m)] = static_cast<float> (std::isfinite (h[j]) ? h[j] : 0.0);
        }
    });
}

// Mirrored index, as scipy's median_filter mode 'reflect' (d c b a | a b c d | d c b a).
int reflectIndex (int i, int count) noexcept
{
    while (i < 0 || i >= count)
        i = i < 0 ? -i - 1 : 2 * count - 1 - i;
    return i;
}
} // namespace

void matchPeaks (const int* previous, int numPrevious, const int* peaks, int numPeaks, int tolerance, int* out)
{
    for (int i = 0; i < numPeaks; ++i)
    {
        const int pk = peaks[i];
        const int* it = std::lower_bound (previous, previous + numPrevious, pk - tolerance);
        int best = -1, bestDistance = tolerance + 1;
        for (; it != previous + numPrevious && *it <= pk + tolerance; ++it)
            if (std::abs (*it - pk) < bestDistance)
            {
                bestDistance = std::abs (*it - pk);
                best = static_cast<int> (it - previous);
            }
        out[i] = best;
    }
}

void computePitchedShareFrame (const float* const* frames, int timeFrames, int numBins, int freqBins,
                               float loDb, float hiDb, std::uint8_t* out)
{
    const int timeHalf = timeFrames / 2, freqHalf = freqBins / 2;
    const float* here = frames[timeHalf];
    std::vector<float> column (static_cast<std::size_t> (timeFrames)), held (static_cast<std::size_t> (numBins));
    for (int b = 0; b < numBins; ++b)
    {
        for (int t = 0; t < timeFrames; ++t)
            column[static_cast<std::size_t> (t)] = frames[t][b];
        std::nth_element (column.begin(), column.begin() + timeHalf, column.end());
        held[static_cast<std::size_t> (b)] = column[static_cast<std::size_t> (timeHalf)];
    }
    // Sliding median across frequency: a sorted window, one value out and one in per bin.
    std::vector<float> sorted;
    sorted.reserve (static_cast<std::size_t> (2 * freqHalf + 2));
    for (int i = -freqHalf; i <= freqHalf; ++i)
        sorted.push_back (here[reflectIndex (i, numBins)]);
    std::sort (sorted.begin(), sorted.end());
    const double spanDb = std::max (1e-6, static_cast<double> (hiDb) - loDb);
    for (int b = 0; b < numBins; ++b)
    {
        const double around = sorted[static_cast<std::size_t> (freqHalf)];
        const double peakDb = 20.0 * std::log10 ((held[static_cast<std::size_t> (b)] + 1e-12) / (around + 1e-12));
        out[b] = static_cast<std::uint8_t> (std::lround (255.0 * std::clamp ((peakDb - loDb) / spanDb, 0.0, 1.0)));
        const float leaving = here[reflectIndex (b - freqHalf, numBins)];
        const float entering = here[reflectIndex (b + freqHalf + 1, numBins)];
        sorted.erase (std::lower_bound (sorted.begin(), sorted.end(), leaving));
        sorted.insert (std::upper_bound (sorted.begin(), sorted.end(), entering), entering);
    }
}

std::string validateSlotAsset (const SlotAsset& a)
{
    const int n = a.fftSize;
    if (n < SlotAsset::transientSpectrumSize || n > 32768 || (n & (n - 1)) != 0 || a.numBins != n / 2 + 1)
        return "FFT size or bin count";
    if (a.hop <= 0 || n % a.hop != 0 || n / a.hop < 4 || a.sampleRate <= 0 || a.numFrames < 1 || a.numLayers < 1 || a.numLayers > 16)
        return "hop, sample rate, frame or layer count";
    if (a.numSamples < 1 || a.numFrames != (a.numSamples + a.hop - 1) / a.hop + 1)
        return "sample count";
    const auto nb = static_cast<std::size_t> (a.numBins), frames = static_cast<std::size_t> (a.numFrames);
    const auto layers = static_cast<std::size_t> (a.numLayers);
    if (a.magnitude.size() != 2 * frames * nb || a.phase.size() != a.magnitude.size() || a.pitchedShare.size() != frames * nb)
        return "plane sizes";
    if (a.W.size() != nb * layers || a.H.size() != layers * frames)
        return "layer data sizes";
    if (! a.transient.empty() && a.transient.size() != 2 * a.transientStride())
        return "transient size";
    for (dsp::half v : a.transient)
        if (! std::isfinite (dsp::halfToFloat (v)))
            return "transient values";
    if (a.frameEnergy.size() != frames || a.layerEnergy.size() != layers * frames || a.movedEnergy.size() != frames
        || a.restSpectrum.size() != static_cast<std::size_t> (SlotAsset::transientSpectrumSize / 2 + 1))
        return "level table sizes";
    for (const auto* table : { &a.frameEnergy, &a.layerEnergy, &a.movedEnergy, &a.restSpectrum })
        for (float v : *table)
            if (! std::isfinite (v) || v < 0.0f)
                return "level table values";
    if (a.transientSpectrum.size() != (a.transient.empty() ? 0u : static_cast<std::size_t> (SlotAsset::transientSpectrumSize / 2 + 1)))
        return "transient spectrum size";
    for (float v : a.transientSpectrum)
        if (! std::isfinite (v) || v < 0.0f)
            return "transient spectrum values";
    if (a.transientH.size() != (a.transient.empty() ? 0u : layers * frames))
        return "transient activation size";
    for (float v : a.transientH)
        if (! std::isfinite (v) || v < 0.0f)
            return "transient activation values";
    if (! a.transient.empty())
        for (int c = 0; c < 2; ++c)
            for (int i = -SlotAsset::transientLead; i < a.numSamples + SlotAsset::transientTrail; i += (i == -1 ? a.numSamples + 1 : 1))
                if (dsp::halfToFloat (a.transientChannel (c)[i]) != 0.0f)
                    return "transient padding";
    for (float v : a.W)
        if (! std::isfinite (v) || v < 0.0f)
            return "W values";
    for (float v : a.H)
        if (! std::isfinite (v) || v < 0.0f)
            return "H values";
    const std::size_t regions = a.regionLo.size();
    if (a.regionStart.size() != frames + 1 || a.regionStart.front() != 0 || a.regionStart.back() != regions
        || a.regionPc.size() != regions || a.regionCorrection.size() != regions || a.regionHz.size() != regions
        || a.regionNoiseCorrection.size() != regions
        || a.regionPrev.size() != regions)
        return "region table sizes";
    int largest = 0;
    for (std::size_t m = 0; m < frames; ++m)
    {
        const std::uint32_t first = a.regionStart[m], last = a.regionStart[m + 1];
        if (last <= first || last > regions || a.regionLo[first] != 0)
            return "regions of frame " + std::to_string (m);
        const int previousCount = m == 0 ? 0 : static_cast<int> (a.regionStart[m] - a.regionStart[m - 1]);
        for (std::uint32_t r = first; r < last; ++r)
        {
            if ((r > first && a.regionLo[r] <= a.regionLo[r - 1]) || a.regionLo[r] >= a.numBins)
                return "region bounds in frame " + std::to_string (m);
            if (a.regionPc[r] < -1 || a.regionPc[r] > 11 || ! std::isfinite (a.regionHz[r]) || a.regionHz[r] < 0.0f
                || ! std::isfinite (dsp::halfToFloat (a.regionCorrection[r])) || ! std::isfinite (dsp::halfToFloat (a.regionNoiseCorrection[r])))
                return "region values in frame " + std::to_string (m);
            if (a.regionPrev[r] < -1 || a.regionPrev[r] >= previousCount)
                return "region links in frame " + std::to_string (m);
            if (a.regionPc[r] < 0)
            {
                // An unsnapped region has no pitched share (the engines skip it).
                const std::uint8_t* share = a.pitchedShare.data() + m * static_cast<std::size_t> (a.numBins);
                const int hi = r + 1 < last ? std::min<int> (a.regionLo[r + 1], a.numBins) : a.numBins;  // bounds checked next
                for (int b = a.regionLo[r]; b < hi; ++b)
                    if (share[b] != 0)
                        return "pitched share in an unsnapped region, frame " + std::to_string (m);
            }
        }
        largest = std::max (largest, static_cast<int> (last - first));
    }
    if (largest != a.maxRegionsPerFrame)
        return "maxRegionsPerFrame";
    return {};
}

std::size_t SlotAsset::bytes() const noexcept
{
    return magnitude.size() * sizeof (dsp::half) + phase.size() * sizeof (std::uint16_t)
         + (W.size() + H.size()) * sizeof (float) + regionStart.size() * sizeof (std::uint32_t)
         + regionLo.size() * sizeof (std::uint16_t) + regionPc.size() * sizeof (std::int8_t)
         + regionCorrection.size() * sizeof (dsp::half) + regionNoiseCorrection.size() * sizeof (dsp::half) + regionHz.size() * sizeof (float)
         + regionPrev.size() * sizeof (std::int16_t) + pitchedShare.size() * sizeof (std::uint8_t)
         + transient.size() * sizeof (dsp::half) + (transientSpectrum.size() + transientH.size()) * sizeof (float)
         + (frameEnergy.size() + layerEnergy.size() + movedEnergy.size() + restSpectrum.size()) * sizeof (float);
}
namespace
{
// Snap speed (prototype snap._retune_step): along each tracked peak (regionPrev), its pitch
// centre follows its pitch with a 150 ms time constant (vibrato averages out), its target note
// is the centre's (held while the centre has settled, unless another note is 50 cents closer),
// and the correction applied follows the needed one with the retune time constant. A peak
// that jumps a semitone or more from its centre (a new note, a leap) starts over from no
// correction. The frames' rate is the asset's hop (the prototype's retune used shorter frames).
void retuneRegions (SlotAsset& a, const AssetBuildOptions& options, const Key& key, double fmin, double fmax)
{
    const double frameSec = static_cast<double> (a.hop) / a.sampleRate;
    const double ar = 1.0 - std::exp (-frameSec / (options.retuneMs / 1000.0));
    const double ac = 1.0 - std::exp (-frameSec / 0.150);
    constexpr double jump = 1.0, hysteresis = 0.5, settled = 0.25;
    const auto targetOf = [&] (double midi) {
        return options.alignSource ? snapMidi (snapMidi (midi, options.sourceKey) + options.alignShift, key) : snapMidi (midi, key);
    };
    struct State
    {
        double centre = 0.0, correction = 0.0, target = 0.0, lag = 0.0;
        bool inRange = false, hasTarget = false;
    };
    std::vector<State> previous, current;
    for (int m = 0; m < a.numFrames; ++m)
    {
        const std::uint32_t first = a.regionStart[static_cast<std::size_t> (m)], last = a.regionStart[static_cast<std::size_t> (m) + 1];
        current.assign (last - first, State {});
        for (std::uint32_t r = first; r < last; ++r)
        {
            State& s = current[r - first];
            const double hz = a.regionHz[r];
            s.inRange = a.regionPc[r] >= 0 && hz >= fmin && hz <= fmax;
            if (! s.inRange)
                continue;
            const double midi = 69.0 + 12.0 * std::log2 (hz / 440.0);
            double correctionBefore = 0.0, lagBefore = 0.0, targetBefore = 0.0;
            bool hadTarget = false;
            s.centre = midi;
            const int p = a.regionPrev[r];
            if (p >= 0 && static_cast<std::size_t> (p) < previous.size() && previous[static_cast<std::size_t> (p)].inRange)
            {
                const State& o = previous[static_cast<std::size_t> (p)];
                if (std::abs (midi - o.centre) <= jump)
                {
                    s.centre = o.centre + ac * (midi - o.centre);
                    correctionBefore = o.correction;
                    targetBefore = o.target;
                    hadTarget = o.hasTarget;
                    lagBefore = o.lag;
                }
            }
            s.lag = lagBefore + ac * ((midi - s.centre) - lagBefore);
            const double fresh = targetOf (s.centre);
            const bool closer = std::abs (s.centre - fresh) + hysteresis < std::abs (s.centre - targetBefore);
            s.target = hadTarget && std::abs (s.lag) < settled && ! closer ? targetBefore : fresh;
            s.hasTarget = true;
            s.correction = correctionBefore + ar * ((s.target - midi) - correctionBefore);
            const int target = static_cast<int> (std::lround (s.target));
            a.regionPc[r] = static_cast<std::int8_t> (((target % 12) + 12) % 12);
            a.regionCorrection[r] = dsp::floatToHalf (static_cast<float> (s.correction));
        }
        previous.swap (current);
    }
}
} // namespace

// A sample's loudness for level matching (PRODUCT_SPEC §3): its frames' mean energy, the
// transients' included (the stored STFT is of the rest: a plucked sample's attacks carry much of
// what is heard), over the frames within 50 dB of the loudest (long silences do not pull it
// down), and then, as loudness meters gate (EBU R128's relative gate), within 10 dB of that mean
// (nor do the decays between notes). The rest's and the attacks' energies are added as if
// unrelated (the cross term of |R + T|^2 left out: within a dB or so where a held tone and an
// attack share a frame).
double soundingRmsDb (const float* const* channels, int numChannels, int numSamples, int sampleRate)
{
    if (numChannels <= 0 || numSamples <= 0 || sampleRate <= 0)
        return -200.0;
    const int frame = std::max (1, sampleRate / 20);
    std::vector<double> power;
    for (int from = 0; from < numSamples; from += frame)
    {
        const int to = std::min (numSamples, from + frame);
        double sum = 0.0;
        for (int c = 0; c < numChannels; ++c)
            for (int i = from; i < to; ++i)
                sum += static_cast<double> (channels[c][i]) * channels[c][i];
        power.push_back (sum / (static_cast<double> (numChannels) * (to - from)));
    }
    const double loudest = *std::max_element (power.begin(), power.end());
    if (! (loudest > 0.0))
        return -200.0;
    double sum = 0.0;
    int count = 0;
    for (const double p : power)
        if (p > loudest * 1e-5)
        {
            sum += p;
            ++count;
        }
    const double gate = 0.1 * sum / count;
    double gated = 0.0;
    int kept = 0;
    for (const double p : power)
        if (p > loudest * 1e-5 && p > gate)
        {
            gated += p;
            ++kept;
        }
    return 10.0 * std::log10 (kept > 0 ? gated / kept : sum / count);
}

std::vector<float> findHits (const SlotAsset& a)
{
    std::vector<float> hits;
    if (a.sampleRate <= 0.0 || a.numSamples <= 0)
        return hits;
    const auto keep = [&hits] (double sec, double level, std::vector<double>& levels, double apart) {
        // (two closer than `apart`: the louder)
        if (! hits.empty() && sec - hits.back() < apart)
        {
            if (level > levels.back())
            {
                hits.back() = static_cast<float> (sec);
                levels.back() = level;
            }
            return;
        }
        hits.push_back (static_cast<float> (sec));
        levels.push_back (level);
    };
    std::vector<double> levels;
    const std::size_t stride = a.transientStride();
    const int channels = stride > 0 ? static_cast<int> (a.transient.size() / stride) : 0;
    if (channels > 0)
    {
        const int block = std::max (1, static_cast<int> (std::lround (a.sampleRate * 0.005)));
        const int n = (a.numSamples + block - 1) / block;
        std::vector<double> e (static_cast<std::size_t> (n), 0.0);
        for (int c = 0; c < channels; ++c)
        {
            const dsp::half* t = a.transientChannel (c);
            for (int i = 0; i < a.numSamples; ++i)
            {
                const double v = dsp::halfToFloat (t[i]);
                e[static_cast<std::size_t> (i / block)] += v * v;
            }
        }
        const double loudest = *std::max_element (e.begin(), e.end());
        // (40 dB under the loudest, and over -50 dBFS: a pad's faint remainder of attacks is no hit)
        const double floor = std::max (loudest * 1e-4, 1e-5 * block * channels);
        const int around = 8, before = 10, back = 6;
        for (int i = 0; i < n && loudest > 0.0; ++i)
        {
            const double x = e[static_cast<std::size_t> (i)];
            if (x < floor)
                continue;
            bool top = true;
            for (int j = std::max (0, i - around); j <= std::min (n - 1, i + around) && top; ++j)
                top = j == i || e[static_cast<std::size_t> (j)] < x || (e[static_cast<std::size_t> (j)] == x && j > i);
            if (! top)
                continue;
            double mean = 0.0;
            for (int j = std::max (0, i - before); j < i; ++j)
                mean += e[static_cast<std::size_t> (j)];
            mean /= std::max (1, i - std::max (0, i - before));
            if (x < 4.0 * mean)
                continue;
            int start = i;
            while (start > 0 && start > i - back && e[static_cast<std::size_t> (start - 1)] > 0.1 * x)
                --start;
            keep (static_cast<double> (start) * block / a.sampleRate, x, levels, 0.06);
        }
    }
    if (hits.empty() && ! a.frameEnergy.empty() && a.hop > 0)
    {
        const auto& e = a.frameEnergy;
        const double loudest = *std::max_element (e.begin(), e.end());
        for (std::size_t m = 0; m < e.size() && loudest > 0.0; ++m)
        {
            const double x = e[m], was = m > 0 ? e[m - 1] : 0.0;
            if (x >= loudest * 1e-4 && x > 4.0 * was)
                keep (std::max (0.0, (static_cast<double> (m) - 0.5) * a.hop) / a.sampleRate, x, levels, 0.06);
        }
    }
    return hits;
}

void measureSpectrumRange (SlotAsset& a)
{
    // Its layers' spectra (W), each by its mean power over the sample (H squared), added up per bin.
    a.spectrumLowHz = a.spectrumHighHz = 0.0f;
    const int bins = a.numBins, layers = a.numLayers, frames = a.numFrames;
    if (bins <= 1 || layers <= 0 || frames <= 0 || a.W.size() < static_cast<std::size_t> (bins) * static_cast<std::size_t> (layers)
        || a.H.size() < static_cast<std::size_t> (layers) * static_cast<std::size_t> (frames) || a.fftSize <= 0)
        return;
    std::vector<double> power (static_cast<std::size_t> (layers), 0.0);
    for (int k = 0; k < layers; ++k)
    {
        double sum = 0.0;
        for (int m = 0; m < frames; ++m)
        {
            const double h = a.H[static_cast<std::size_t> (k) * static_cast<std::size_t> (frames) + static_cast<std::size_t> (m)];
            sum += h * h;
        }
        power[static_cast<std::size_t> (k)] = sum / frames;
    }
    std::vector<double> e (static_cast<std::size_t> (bins), 0.0);
    double total = 0.0;
    for (int b = 1; b < bins; ++b)
    {
        double s = 0.0;
        for (int k = 0; k < layers; ++k)
        {
            const double w = a.W[static_cast<std::size_t> (b) * static_cast<std::size_t> (layers) + static_cast<std::size_t> (k)];
            s += w * w * power[static_cast<std::size_t> (k)];
        }
        e[static_cast<std::size_t> (b)] = s;
        total += s;
    }
    if (! (total > 0.0))
        return;
    const double binHz = static_cast<double> (a.sampleRate) / a.fftSize;
    double run = 0.0;
    for (int b = 1; b < bins; ++b)
    {
        const double before = run;
        run += e[static_cast<std::size_t> (b)];
        if (before < 0.1 * total && run >= 0.1 * total)
            a.spectrumLowHz = static_cast<float> (std::max (20.0, b * binHz));
        if (before < 0.9 * total && run >= 0.9 * total)
        {
            a.spectrumHighHz = static_cast<float> (b * binHz);
            break;
        }
    }
}

double measureLoudness (const SlotAsset& a)
{
    const auto frames = a.frameEnergy.size();
    std::vector<double> e (a.frameEnergy.begin(), a.frameEnergy.end());
    if (! a.transient.empty() && a.numSamples > 0 && a.fftSize > 0)
    {
        // Each frame's transient energy, as the STFT's: a periodic Hann frame of fftSize centred
        // on m x hop, its FFT's power over the stored bins, both channels.
        const int n = a.fftSize;
        dsp::RealFft fft (n);
        const auto window = hann (n);
        std::vector<float> frame (static_cast<std::size_t> (n));
        std::vector<std::complex<float>> spectrum (static_cast<std::size_t> (fft.numBins()));
        for (std::size_t m = 0; m < frames; ++m)
        {
            const std::int64_t first = static_cast<std::int64_t> (m) * a.hop - n / 2;
            if (first + n <= 0 || first >= a.numSamples)
                continue;
            for (int c = 0; c < 2; ++c)
            {
                const dsp::half* t = a.transientChannel (c);
                bool any = false;
                for (int i = 0; i < n; ++i)
                {
                    const std::int64_t s = first + i;
                    const float v = s >= 0 && s < a.numSamples ? dsp::halfToFloat (t[s]) : 0.0f;
                    frame[static_cast<std::size_t> (i)] = v * window[static_cast<std::size_t> (i)];
                    any = any || v != 0.0f;
                }
                if (! any)
                    continue;
                fft.forward (frame.data(), spectrum.data());
                double sum = 0.0;
                for (int k = 0; k < std::min (a.numBins, fft.numBins()); ++k)
                    sum += std::norm (spectrum[static_cast<std::size_t> (k)]);
                e[m] += sum;
            }
        }
    }
    double loudest = 0.0;
    for (double x : e)
        loudest = std::max (loudest, x);
    double sum = 0.0;
    int count = 0;
    for (double x : e)
        if (x > loudest * 1e-5)
        {
            sum += x;
            ++count;
        }
    if (count == 0)
        return 0.0;
    const double gate = 0.1 * sum / count;
    double gated = 0.0;
    int kept = 0;
    for (double x : e)
        if (x > loudest * 1e-5 && x > gate)
        {
            gated += x;
            ++kept;
        }
    return kept > 0 ? gated / kept : sum / count;
}

SlotAsset buildSlotAsset (const float* const* inputChannels, int numChannels, int numSamples,
                          int sampleRate, const Key& key, const AssetBuildOptions& options, AssetBuildTimes* times)
{
    using Clock = std::chrono::steady_clock;
    const auto began = Clock::now();
    auto lap = [last = began] () mutable {
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double> (now - last).count();
        last = now;
        return seconds;
    };
    AssetBuildTimes spent;
    const int threads = std::clamp (options.threads, 1, 64);
    if (numChannels < 1 || numSamples <= 0)
        throw std::invalid_argument ("buildSlotAsset needs at least one channel and one sample");
    // Region bins are uint16 and region moves int16, so numBins must stay below 32768.
    const int n0 = options.fftSize;
    if (n0 < SlotAsset::transientSpectrumSize || n0 > 32768 || (n0 & (n0 - 1)) != 0)
        throw std::invalid_argument ("buildSlotAsset needs a power-of-two FFT size of 2048..32768");
    // The Hann analysis / synthesis pair overlap-adds to a constant only at 75 % overlap or more.
    if (options.hop <= 0 || n0 % options.hop != 0 || n0 / options.hop < 4)
        throw std::invalid_argument ("buildSlotAsset needs a hop that divides the FFT size at least 4 times");
    if (options.numLayers < 1 || options.numLayers > 16)
        throw std::invalid_argument ("buildSlotAsset needs 1 to 16 layers");
    for (int c = 0; c < std::min (numChannels, 2); ++c)
        for (int i = 0; i < numSamples; ++i)
            if (! std::isfinite (inputChannels[c][i]))
                throw std::invalid_argument ("buildSlotAsset needs finite samples");
    SlotAsset a;
    a.sampleRate = sampleRate;
    a.fftSize = options.fftSize;
    a.hop = options.hop;
    a.numBins = a.fftSize / 2 + 1;
    a.numChannels = 2;
    a.key = key;
    a.numLayers = options.numLayers;
    // Centred frames: frame m covers samples [m * hop - N / 2, m * hop + N / 2).
    a.numFrames = (numSamples + a.hop - 1) / a.hop + 1;
    a.numSamples = numSamples;
    const auto nb = static_cast<std::size_t> (a.numBins);

    // 0. Transients apart: they are stored as PCM, the rest goes on.
    std::vector<float> rest;
    const float* channels[2] = { inputChannels[0], inputChannels[std::min (1, numChannels - 1)] };
    if (options.splitTransients)
    {
        const auto length = static_cast<std::size_t> (numSamples);
        rest.assign (2 * length, 0.0f);
        float* parts[2] = { rest.data(), rest.data() + length };  // the transient part first
        splitTransients (channels, 2, numSamples, parts, threads, options.transients, options.cancel);
        a.transient.assign (2 * a.transientStride(), dsp::floatToHalf (0.0f));
        for (int c = 0; c < 2; ++c)
        {
            dsp::half* out = a.transient.data() + c * a.transientStride() + SlotAsset::transientLead;
            for (std::size_t i = 0; i < length; ++i)
            {
                const dsp::half stored = dsp::floatToHalf (std::clamp (parts[c][i], -maxHalf, maxHalf));
                out[i] = stored;
                parts[c][i] = channels[c][i] - dsp::halfToFloat (stored);  // then the rest (of what is stored), in place
            }
        }
        channels[0] = parts[0];
        channels[1] = parts[1];
        // Its mean power spectrum, frames in fixed blocks summed in order (any thread count
        // gives the same).
        const int size = SlotAsset::transientSpectrumSize, bins = size / 2 + 1, step = size / 2;
        const int frames = std::max (1, (numSamples + step - 1) / step), perBlock = 64;
        const int blocks = (frames + perBlock - 1) / perBlock;
        std::vector<double> partial (static_cast<std::size_t> (blocks) * static_cast<std::size_t> (bins), 0.0);
        const auto analysisWindow = hann (size);
        parallelFor (blocks, threads, [&] (int begin, int end, int) {
            dsp::RealFft fft (size);
            std::vector<float> frame (static_cast<std::size_t> (size));
            std::vector<std::complex<float>> spec (static_cast<std::size_t> (bins));
            for (int blk = begin; blk < end; ++blk)
            {
                double* sum = partial.data() + static_cast<std::size_t> (blk) * static_cast<std::size_t> (bins);
                for (int m = blk * perBlock; m < std::min (frames, (blk + 1) * perBlock); ++m)
                    for (int c = 0; c < 2; ++c)
                    {
                        const dsp::half* x = a.transientChannel (c);
                        for (int j = 0; j < size; ++j)
                        {
                            const int s = m * step - step + j;
                            frame[static_cast<std::size_t> (j)] = s >= 0 && s < numSamples ? dsp::halfToFloat (x[s]) * analysisWindow[static_cast<std::size_t> (j)] : 0.0f;
                        }
                        fft.forward (frame.data(), spec.data());
                        for (int b = 0; b < bins; ++b)
                            sum[b] += std::norm (spec[static_cast<std::size_t> (b)]);
                    }
            }
        });
        a.transientSpectrum.assign (static_cast<std::size_t> (bins), 0.0f);
        for (int b = 0; b < bins; ++b)
        {
            double total = 0.0;
            for (int blk = 0; blk < blocks; ++blk)
                total += partial[static_cast<std::size_t> (blk) * static_cast<std::size_t> (bins) + static_cast<std::size_t> (b)];
            a.transientSpectrum[static_cast<std::size_t> (b)] = static_cast<float> (total / (2.0 * frames));
        }
    }
    spent.transients = lap();
    throwIfCancelled (options.cancel);

    // 1. STFT into the magnitude (|X| for now) and phase planes.
    const int n = a.fftSize, half = n / 2;
    const auto window = hann (n);
    const std::size_t planeSize = static_cast<std::size_t> (2) * static_cast<std::size_t> (a.numFrames) * nb;
    a.magnitude.assign (planeSize, 0);
    a.phase.assign (planeSize, 0);
    parallelFor (2 * a.numFrames, threads, [&] (int begin, int end, int) {
        dsp::RealFft fft (n);
        std::vector<float> frame (static_cast<std::size_t> (n));
        std::vector<std::complex<float>> spec (nb);
        for (int i = begin; i < end; ++i)
        {
            const int c = i / a.numFrames, m = i % a.numFrames;
            const float* src = channels[c];
            const int first = m * a.hop - half;
            for (int j = 0; j < n; ++j)
            {
                const int s = first + j;
                frame[static_cast<std::size_t> (j)] = (s >= 0 && s < numSamples) ? src[s] * window[static_cast<std::size_t> (j)] : 0.0f;
            }
            fft.forward (frame.data(), spec.data());
            const std::size_t at = a.frameOffset (c, m);
            for (std::size_t b = 0; b < nb; ++b)
            {
                a.magnitude[at + b] = dsp::floatToHalf (std::min (std::abs (spec[b]), maxHalf));
                a.phase[at + b] = phaseToU16 (std::arg (spec[b]));
            }
        }
    });
    rest.clear();
    rest.shrink_to_fit();
    spent.stft = lap();
    throwIfCancelled (options.cancel);

    // 2. Region table, as the prototype's _snap_core: peaks of the linked magnitude inside the
    // analysis band [kLo, kHi] (not on its edge bins, at least peakRelDb below the band's
    // maximum), boundaries at the lowest bin between neighbouring peaks (the boundary bin
    // belongs to the right region), the band's edges outside the first / last peak region. The
    // bins below and above the band are one stay-put region each.
    const double binHz = static_cast<double> (sampleRate) / n;
    const int kLo = std::max (1, static_cast<int> (std::ceil (options.fminHz / binHz)));
    const int kHi = std::min (a.numBins - 2, static_cast<int> (std::floor (options.fmaxFraction * sampleRate / binHz)));
    if (kHi - kLo < 2)
        throw std::invalid_argument ("buildSlotAsset: the analysis band is too narrow");
    const double thrRel = std::pow (10.0, options.peakRelDb / 20.0);
    std::vector<float> mag (nb), level (static_cast<std::size_t> (a.numFrames));
    std::vector<int> peaks, previousPeaks, matches;
    a.regionStart.assign (static_cast<std::size_t> (a.numFrames) + 1, 0);
    auto addRegion = [&a] (int lo, int pc, double correction, double hz, int previous, double noiseCorrection = 0.0) {
        a.regionLo.push_back (static_cast<std::uint16_t> (lo));
        a.regionPc.push_back (static_cast<std::int8_t> (pc));
        a.regionCorrection.push_back (dsp::floatToHalf (static_cast<float> (correction)));
        a.regionHz.push_back (static_cast<float> (hz));
        a.regionPrev.push_back (static_cast<std::int16_t> (previous));
        a.regionNoiseCorrection.push_back (dsp::floatToHalf (static_cast<float> (noiseCorrection)));
    };
    const double fmin = options.fminHz, fmax = options.fmaxFraction * sampleRate;
    for (int m = 0; m < a.numFrames; ++m)
    {
        a.regionStart[static_cast<std::size_t> (m)] = static_cast<std::uint32_t> (a.regionLo.size());
        const dsp::half* l = a.magnitudeFrame (0, m);
        const dsp::half* r = a.magnitudeFrame (1, m);
        double sum = 0.0;
        for (std::size_t b = 0; b < nb; ++b)
        {
            const float ml = dsp::halfToFloat (l[b]), mr = dsp::halfToFloat (r[b]);
            mag[b] = std::sqrt (ml * ml + mr * mr);
            sum += mag[b];
        }
        level[static_cast<std::size_t> (m)] = static_cast<float> (sum / static_cast<double> (nb));
        const float top = *std::max_element (mag.begin() + kLo, mag.begin() + kHi + 1);
        const float thr = std::max (1e-7f, static_cast<float> (top * thrRel));
        peaks.clear();
        for (int b = kLo + 1; b < kHi; ++b)
        {
            const float v = mag[static_cast<std::size_t> (b)];
            if (v >= thr && v > mag[static_cast<std::size_t> (b - 1)] && v >= mag[static_cast<std::size_t> (b + 1)])
                peaks.push_back (b);
        }
        if (peaks.empty())
        {
            addRegion (0, -1, 0.0, 0.0, -1);
            previousPeaks.clear();
            continue;
        }
        matches.resize (peaks.size());
        matchPeaks (previousPeaks.data(), static_cast<int> (previousPeaks.size()), peaks.data(), static_cast<int> (peaks.size()),
                    options.trackToleranceBins, matches.data());
        addRegion (0, -1, 0.0, 0.0, -1);  // below the band
        int start = kLo;
        for (std::size_t p = 0; p < peaks.size(); ++p)
        {
            const int pk = peaks[p];
            int end = kHi + 1;
            if (p + 1 < peaks.size())
            {
                end = pk + 1;
                for (int b = pk + 1; b <= peaks[p + 1]; ++b)
                    if (mag[static_cast<std::size_t> (b)] < mag[static_cast<std::size_t> (end)])
                        end = b;
            }
            // Instantaneous frequency from the phase advance of the louder channel (the bin
            // centre in the first frame).
            double hz = pk * binHz;
            if (m > 0)
            {
                const int c = dsp::halfToFloat (l[pk]) >= dsp::halfToFloat (r[pk]) ? 0 : 1;
                const double ph1 = a.phaseFrame (c, m)[pk] * (twoPi / 65536.0);
                const double ph0 = a.phaseFrame (c, m - 1)[pk] * (twoPi / 65536.0);
                const double omega = twoPi * pk / n;
                hz = (omega + princarg (ph1 - ph0 - omega * a.hop) / a.hop) * sampleRate / twoPi;
            }
            // Region index in the previous frame: its first region is the one below the band.
            const int previous = matches[p] >= 0 ? matches[p] + 1 : -1;
            // Peaks measured outside [fmin, fmax] stay put, as the prototype's in_rng.
            if (hz >= fmin && hz <= fmax)
            {
                const double midi = 69.0 + 12.0 * std::log2 (hz / 440.0);
                const int target = options.alignSource ? snapMidi (snapMidi (midi, options.sourceKey) + options.alignShift, key) : snapMidi (midi, key);
                addRegion (start, ((target % 12) + 12) % 12, target - midi, hz, previous, snapMidi (midi, key) - midi);
            }
            else
                addRegion (start, -1, 0.0, hz > 0.0 ? hz : pk * binHz, previous);
            start = end;
        }
        addRegion (kHi + 1, -1, 0.0, 0.0, -1);  // above the band
        previousPeaks.swap (peaks);
    }
    a.regionStart[static_cast<std::size_t> (a.numFrames)] = static_cast<std::uint32_t> (a.regionLo.size());
    if (options.retuneMs > 0.0 && std::isfinite (options.retuneMs))
        retuneRegions (a, options, key, fmin, fmax);
    for (int m = 0; m < a.numFrames; ++m)
        a.maxRegionsPerFrame = std::max (a.maxRegionsPerFrame, static_cast<int> (a.regionStart[static_cast<std::size_t> (m) + 1]
                                                                                 - a.regionStart[static_cast<std::size_t> (m)]));
    spent.regions = lap();
    throwIfCancelled (options.cancel);

    // 2b. Pitched share (prototype transient.harmonic_mask); unsnapped regions are static.
    {
        a.pitchedShare.assign (static_cast<std::size_t> (a.numFrames) * nb, 0);
        const int timeHalf = std::max (0, options.pitchedTimeFrames / 2), timeFrames = 2 * timeHalf + 1;
        const int freqBins = 2 * std::max (0, options.pitchedFreqBins / 2) + 1;
        parallelFor (a.numFrames, threads, [&] (int frameBegin, int frameEnd, int) {
        std::vector<std::vector<float>> linked (static_cast<std::size_t> (timeFrames), std::vector<float> (nb));
        std::vector<const float*> pointers (static_cast<std::size_t> (timeFrames));
        for (int m = frameBegin; m < frameEnd; ++m)
        {
            for (int t = 0; t < timeFrames; ++t)
            {
                const int source = reflectIndex (m + t - timeHalf, a.numFrames);
                const dsp::half* l = a.magnitudeFrame (0, source);
                const dsp::half* r = a.magnitudeFrame (1, source);
                auto& out = linked[static_cast<std::size_t> (t)];
                for (std::size_t b = 0; b < nb; ++b)
                {
                    const float ml = dsp::halfToFloat (l[b]), mr = dsp::halfToFloat (r[b]);
                    out[b] = std::sqrt (ml * ml + mr * mr);
                }
                pointers[static_cast<std::size_t> (t)] = out.data();
            }
            std::uint8_t* share = a.pitchedShare.data() + static_cast<std::size_t> (m) * nb;
            computePitchedShareFrame (pointers.data(), timeFrames, a.numBins, freqBins, options.pitchedLoDb, options.pitchedHiDb, share);
            // A region with (next to) no pitched content anywhere is static as a whole: it stays
            // put, which spares the engines moving nothing (and splitting their runs).
            const std::uint32_t first = a.regionStart[static_cast<std::size_t> (m)], last = a.regionStart[static_cast<std::size_t> (m) + 1];
            for (std::uint32_t reg = first; reg < last; ++reg)
            {
                const int lo = a.regionLo[reg], hi = reg + 1 < last ? a.regionLo[reg + 1] : a.numBins;
                if (a.regionPc[reg] >= 0 && *std::max_element (share + lo, share + hi) < options.staticShareBelow)
                {
                    a.regionPc[reg] = -1;
                    a.regionCorrection[reg] = dsp::floatToHalf (0.0f);
                }
                if (a.regionPc[reg] < 0)
                    std::fill (share + lo, share + hi, std::uint8_t { 0 });
            }
        }
        });
    }
    spent.share = lap();
    throwIfCancelled (options.cancel);

    // 3. NMF of the linked magnitude, then fold its per-cell normaliser into the magnitude plane.
    if (options.realNmf)
    {
        std::vector<float> linked (static_cast<std::size_t> (a.numFrames) * nb);
        parallelFor (a.numFrames, threads, [&] (int begin, int end, int) {
            for (int m = begin; m < end; ++m)
            {
                const dsp::half* l = a.magnitudeFrame (0, m);
                const dsp::half* r = a.magnitudeFrame (1, m);
                float* v = linked.data() + static_cast<std::size_t> (m) * nb;
                for (std::size_t b = 0; b < nb; ++b)
                {
                    const float ml = dsp::halfToFloat (l[b]), mr = dsp::halfToFloat (r[b]);
                    v[b] = std::sqrt (ml * ml + mr * mr) + 1e-10f;
                }
            }
        });
        NmfResult nmf = factorise (linked.data(), a.numFrames, a.numBins, a.numLayers, options.nmfIterations, static_cast<double> (sampleRate) / n,
                                   options.seed, threads, false, options.cancel);
        a.W = std::move (nmf.W);
        a.H = std::move (nmf.H);
    }
    else
        standInNmf (a, level, options.seed);
    spent.nmf = lap();
    throwIfCancelled (options.cancel);
    // ... and the level tables on the way (frames in fixed blocks, the spectrum's partial sums
    // added in block order: the same for any thread count).
    const auto k = static_cast<std::size_t> (a.numLayers);
    const auto frames = static_cast<std::size_t> (a.numFrames);
    const int restBins = SlotAsset::transientSpectrumSize / 2 + 1, ratio = n / SlotAsset::transientSpectrumSize, perBlock = 64;
    const int blocks = (a.numFrames + perBlock - 1) / perBlock;
    a.frameEnergy.assign (frames, 0.0f);
    a.layerEnergy.assign (k * frames, 0.0f);
    a.movedEnergy.assign (frames, 0.0f);
    std::vector<double> spectrumParts (static_cast<std::size_t> (blocks) * static_cast<std::size_t> (restBins), 0.0);
    parallelFor (blocks, threads, [&] (int blockBegin, int blockEnd, int) {
        std::vector<float> invTotal (nb);
        std::vector<double> share (nb * k), layerSum (k), cellShare (nb);
        for (int blk = blockBegin; blk < blockEnd; ++blk)
            for (int m = blk * perBlock; m < std::min (a.numFrames, (blk + 1) * perBlock); ++m)
            {
                for (std::size_t b = 0; b < nb; ++b)
                {
                    double total = 0.0;
                    for (std::size_t j = 0; j < k; ++j)
                        total += static_cast<double> (a.W[b * k + j]) * a.H[j * frames + static_cast<std::size_t> (m)];
                    invTotal[b] = static_cast<float> (1.0 / std::max (total, 1e-12));
                    cellShare[b] = 0.0;
                    for (std::size_t j = 0; j < k; ++j)
                    {
                        const double s = static_cast<double> (a.W[b * k + j]) * a.H[j * frames + static_cast<std::size_t> (m)] / std::max (total, 1e-12);
                        share[b * k + j] = s * s;
                        cellShare[b] += s * s;
                    }
                }
                double energy = 0.0, moved = 0.0;
                std::fill (layerSum.begin(), layerSum.end(), 0.0);
                const std::uint8_t* pitched = a.pitchedShareFrame (m);
                double* spectrum = spectrumParts.data() + static_cast<std::size_t> (blk) * static_cast<std::size_t> (restBins);
                for (int c = 0; c < 2; ++c)
                {
                    dsp::half* out = a.magnitude.data() + a.frameOffset (c, m);
                    for (std::size_t b = 0; b < nb; ++b)
                    {
                        const double mag = dsp::halfToFloat (out[b]), power = mag * mag;
                        const double s = pitched[b] / 255.0;
                        energy += power;
                        moved += power * cellShare[b] * (s * s + (1.0 - s) * (1.0 - s));
                        for (std::size_t j = 0; j < k; ++j)
                            layerSum[j] += power * share[b * k + j];
                        spectrum[std::min (static_cast<std::size_t> (restBins - 1), (b + static_cast<std::size_t> (ratio / 2)) / static_cast<std::size_t> (ratio))] += power;
                        out[b] = dsp::floatToHalf (std::min (static_cast<float> (mag) * invTotal[b], maxHalf));
                    }
                }
                a.frameEnergy[static_cast<std::size_t> (m)] = static_cast<float> (energy);
                a.movedEnergy[static_cast<std::size_t> (m)] = static_cast<float> (moved);
                for (std::size_t j = 0; j < k; ++j)
                    a.layerEnergy[j * frames + static_cast<std::size_t> (m)] = static_cast<float> (layerSum[j]);
            }
    });
    a.restSpectrum.assign (static_cast<std::size_t> (restBins), 0.0f);
    for (int b = 0; b < restBins; ++b)
    {
        double total = 0.0;
        for (int blk = 0; blk < blocks; ++blk)
            total += spectrumParts[static_cast<std::size_t> (blk) * static_cast<std::size_t> (restBins) + static_cast<std::size_t> (b)];
        a.restSpectrum[static_cast<std::size_t> (b)] = static_cast<float> (total / (2.0 * a.numFrames));
    }
    // 4. The transient part's layer activations (each layer's share of the attacks).
    if (! a.transient.empty())
        fitTransientActivations (a, threads, options.cancel);
    a.loudness = measureLoudness (a);
    a.hits = findHits (a);
    measureSpectrumRange (a);
    spent.fold = lap();
    spent.total = std::chrono::duration<double> (Clock::now() - began).count();
    if (times != nullptr)
        *times = spent;
    return a;
}

} // namespace gss
