#include "core/asset/KeyDetect.h"

#include "core/asset/Parallel.h"
#include "core/dsp/RealFft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <memory>
#include <vector>

namespace gss
{
namespace
{
// Krumhansl-Kessler key profiles, tonic first.
constexpr double majorProfile[12] { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
constexpr double minorProfile[12] { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
constexpr int fftSize = 16384, hop = 4096;
constexpr double fminHz = 60.0, fmaxHz = 4000.0, relThreshold = 0.05;
constexpr int framesPerChunk = 32;  // the profile is summed chunk by chunk, in order: the same with any thread count

// The key's pitch classes as a 12-bit set.
unsigned noteSet (const Key& key) noexcept
{
    unsigned set = 0;
    for (int interval : key.intervals())
        set |= 1u << ((key.rootPc + interval) % 12);
    return set;
}

double correlation (const std::array<double, 12>& p, const double* profile, int root) noexcept
{
    double mp = 0.0, mq = 0.0;
    for (int i = 0; i < 12; ++i)
    {
        mp += p[static_cast<std::size_t> (i)];
        mq += profile[(i - root + 12) % 12];
    }
    mp /= 12.0;
    mq /= 12.0;
    double sxy = 0.0, sxx = 0.0, syy = 0.0;
    for (int i = 0; i < 12; ++i)
    {
        const double x = p[static_cast<std::size_t> (i)] - mp, y = profile[(i - root + 12) % 12] - mq;
        sxy += x * y;
        sxx += x * x;
        syy += y * y;
    }
    return sxx > 0.0 && syy > 0.0 ? sxy / std::sqrt (sxx * syy) : 0.0;
}
} // namespace

std::array<double, 12> pitchClassProfile (const float* const* channels, int numChannels, int numSamples, int sampleRate, int threads,
                                          const std::atomic<bool>* cancel)
{
    std::array<double, 12> profile {};
    if (channels == nullptr || numChannels < 1 || numSamples <= 0 || sampleRate <= 0)
        return profile;
    numChannels = std::min (numChannels, 2);
    const int half = fftSize / 2, bins = half + 1;
    // Frames centred on m x hop, the signal padded with half a window of zeros at the start (prototype stft).
    const int frames = (numSamples + hop - 1) / hop + 1;
    const int kLo = std::max (1, static_cast<int> (std::ceil (fminHz * fftSize / sampleRate)));
    const int kHi = std::min (bins - 2, static_cast<int> (std::floor (fmaxHz * fftSize / sampleRate)));
    if (kHi < kLo)
        return profile;
    std::vector<float> window (static_cast<std::size_t> (fftSize));
    for (int i = 0; i < fftSize; ++i)
        window[static_cast<std::size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / fftSize));  // periodic Hann
    const int chunks = (frames + framesPerChunk - 1) / framesPerChunk;
    std::vector<std::array<double, 12>> partial (static_cast<std::size_t> (chunks));
    parallelFor (chunks, std::max (1, threads), [&] (int begin, int end, int) {
        dsp::RealFft fft (fftSize);
        std::vector<float> frame (static_cast<std::size_t> (fftSize));
        std::vector<std::complex<float>> spectrum (static_cast<std::size_t> (bins));
        std::vector<double> mag (static_cast<std::size_t> (bins));
        for (int chunk = begin; chunk < end; ++chunk)
        {
            throwIfCancelled (cancel);
            std::array<double, 12>& sum = partial[static_cast<std::size_t> (chunk)];
            sum = {};
            for (int m = chunk * framesPerChunk; m < std::min (frames, (chunk + 1) * framesPerChunk); ++m)
            {
                std::fill (mag.begin(), mag.end(), 0.0);
                const long long start = static_cast<long long> (m) * hop - half;
                for (int c = 0; c < numChannels; ++c)
                {
                    for (int i = 0; i < fftSize; ++i)
                    {
                        const long long at = start + i;
                        frame[static_cast<std::size_t> (i)] = at >= 0 && at < numSamples ? channels[c][at] * window[static_cast<std::size_t> (i)] : 0.0f;
                    }
                    fft.forward (frame.data(), spectrum.data());
                    for (int k = 0; k < bins; ++k)
                        mag[static_cast<std::size_t> (k)] += std::norm (std::complex<double> (spectrum[static_cast<std::size_t> (k)]));
                }
                for (double& v : mag)
                    v = std::sqrt (v);
                double frameMax = 0.0;
                for (int k = kLo; k <= kHi; ++k)
                    frameMax = std::max (frameMax, mag[static_cast<std::size_t> (k)]);
                for (int k = kLo; k <= kHi; ++k)
                {
                    const double v = mag[static_cast<std::size_t> (k)];
                    if (! (v > mag[static_cast<std::size_t> (k) - 1] && v >= mag[static_cast<std::size_t> (k) + 1] && v >= relThreshold * frameMax && v > 0.0))
                        continue;
                    const double tiny = 1e-30;
                    const double a = std::log (std::max (mag[static_cast<std::size_t> (k) - 1], tiny));
                    const double b = std::log (std::max (v, tiny));
                    const double c = std::log (std::max (mag[static_cast<std::size_t> (k) + 1], tiny));
                    const double den = a - 2.0 * b + c;
                    const double delta = den < 0.0 ? std::clamp (0.5 * (a - c) / den, -0.5, 0.5) : 0.0;
                    const double hz = (k + delta) * sampleRate / fftSize;
                    const double midi = 69.0 + 12.0 * std::log2 (hz / 440.0);
                    const auto note = static_cast<long long> (std::nearbyint (midi));  // half to even, as numpy's rint
                    sum[static_cast<std::size_t> (((note % 12) + 12) % 12)] += v * v;
                }
            }
        }
    });
    for (const auto& p : partial)
        for (std::size_t i = 0; i < 12; ++i)
            profile[i] += p[i];
    double total = 0.0;
    for (double v : profile)
        total += v;
    if (total > 0.0)
        for (double& v : profile)
            v /= total;
    return profile;
}

KeyGuess guessKey (const std::array<double, 12>& profile) noexcept
{
    KeyGuess guess;
    bool any = false;
    for (double v : profile)
    {
        if (! std::isfinite (v) || v < 0.0)
            return guess;
        any = any || v > 0.0;
    }
    if (! any || *std::max_element (profile.begin(), profile.end()) - *std::min_element (profile.begin(), profile.end())
                     <= 1e-9 * *std::max_element (profile.begin(), profile.end()))
        return guess;  // none, or flat: every key alike (the correlation means nothing)
    // All 24 keys, C major, C minor, C# major ... (the prototype's order, which settles ties).
    struct Score
    {
        double r;
        Key key;
    };
    std::array<Score, 24> scores {};
    for (int root = 0; root < 12; ++root)
    {
        scores[static_cast<std::size_t> (2 * root)] = { correlation (profile, majorProfile, root), Key { root, Mode::major } };
        scores[static_cast<std::size_t> (2 * root + 1)] = { correlation (profile, minorProfile, root), Key { root, Mode::minor } };
    }
    std::stable_sort (scores.begin(), scores.end(), [] (const Score& a, const Score& b) { return a.r > b.r; });
    guess.key = scores[0].key;
    guess.r = scores[0].r;
    guess.runnerUp = scores[0].key;
    guess.runnerUpR = scores[0].r;
    const unsigned best = noteSet (scores[0].key);
    for (std::size_t i = 1; i < scores.size(); ++i)
        if (noteSet (scores[i].key) != best)
        {
            guess.runnerUp = scores[i].key;
            guess.runnerUpR = scores[i].r;
            break;
        }
    return guess;
}

KeyGuess detectKey (const float* const* channels, int numChannels, int numSamples, int sampleRate, int threads,
                    const std::atomic<bool>* cancel)
{
    return guessKey (pitchClassProfile (channels, numChannels, numSamples, sampleRate, threads, cancel));
}

int alignShift (const Key& source, const Key& target, AlignMode mode) noexcept
{
    const auto signedShift = [] (int semitones) { return ((semitones + 6) % 12 + 12) % 12 - 6; };
    if (mode == AlignMode::none)
        return 0;
    if (mode == AlignMode::relative)
    {
        const unsigned want = noteSet (target), have = noteSet (source);
        for (int shift : { 0, -1, 1, -2, 2, -3, 3, -4, 4, -5, 5, -6 })  // nearest first (the prototype's order)
        {
            unsigned moved = 0;
            for (int pc = 0; pc < 12; ++pc)
                if (have & (1u << pc))
                    moved |= 1u << ((pc + shift + 12) % 12);
            if (moved == want)
                return shift;
        }
    }
    return signedShift (target.rootPc - source.rootPc);
}

} // namespace gss
