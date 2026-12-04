#include "core/engine/TimeBands.h"

#include "core/engine/Curves.h"
#include "core/engine/GrainShape.h"

#include <algorithm>
#include <cmath>

namespace gss
{

float timeBandSemitones (float shape) noexcept
{
    float durationMs, bandSemitones;
    shapeDims (shape, durationMs, bandSemitones);
    return bandSemitones;
}

double ClassicBands::centreHz (int i) const noexcept
{
    return lowestHz * std::exp2 (static_cast<double> (i) * static_cast<double> (semitones) / 12.0);
}

ClassicBands classicBands (float shape, double sampleRate) noexcept
{
    ClassicBands b;
    const double nyquist = 0.5 * (std::isfinite (sampleRate) && sampleRate > 0.0 ? sampleRate : 48000.0);
    const float s = std::isfinite (shape) ? std::clamp (shape, 0.0f, 1.0f) : 0.0f;
    if (s < 0.5f)
    {
        const float semitones = quantiseBandSemitones (timeBandSemitones (s));
        if (! (semitones < 120.0f))
            return b;  // one band: the whole sound
        b.semitones = semitones;
        b.count = std::max (2, static_cast<int> (std::ceil (12.0 * std::log2 (nyquist / ClassicBands::lowestHz) / semitones)) + 1);
        return b;
    }
    float durationMs, semitones;
    shapeDims (s, durationMs, semitones);
    const int whole = std::max (1, static_cast<int> (std::lround (semitones)));
    constexpr int mostTileBands = 160;  // (TileEngine::maxBands)
    b.semitones = static_cast<float> (whole);
    int count = 0;
    while (count < mostTileBands && b.centreHz (count) < nyquist)
        ++count;
    b.count = std::max (1, count);
    return b;
}

int bandSemitonesGridIndex (float semitones) noexcept
{
    if (! std::isfinite (semitones) || semitones >= 120.0f)
        return 0;
    const double clamped = std::max (0.5, static_cast<double> (semitones));
    return static_cast<int> (std::lround (std::log (120.0 / clamped) / std::log (1.02)));
}

float bandSemitonesFromGrid (int index) noexcept
{
    return static_cast<float> (120.0 / std::pow (1.02, std::max (0, index)));
}

void TimeBandLayout::build (int sampleRate, int fftSize, float requested)
{
    bands.clear();
    weights.clear();
    const float semitones = quantiseBandSemitones (requested);
    bandSemitones = semitones;
    const int numBins = fftSize / 2 + 1;
    if (! (semitones < 120.0f))
    {
        bands.push_back ({ 0, numBins, fftSize, 0, 0, 0.0f });
        return;
    }
    constexpr double fmin = 40.0, halfPi = 1.57079632679489661923;
    const double nyquist = 0.5 * sampleRate, binHz = static_cast<double> (sampleRate) / fftSize;
    const int count = std::max (2, static_cast<int> (std::ceil (12.0 * std::log2 (nyquist / fmin) / semitones)) + 1);
    std::vector<double> centres (static_cast<std::size_t> (count));
    for (int i = 0; i < count; ++i)
        centres[static_cast<std::size_t> (i)] = fmin * std::exp2 (i * static_cast<double> (semitones) / 12.0);
    // Each bin lies in one band (below the first centre, above the last) or crossfades between
    // two neighbours: band `first` gets weight w, band first + 1 gets 1 - w.
    std::vector<int> firstBand (static_cast<std::size_t> (numBins));
    std::vector<double> firstWeight (static_cast<std::size_t> (numBins));
    std::vector<int> lo (static_cast<std::size_t> (count), numBins), hi (static_cast<std::size_t> (count), 0);
    auto touch = [&] (int band, int k) {
        lo[static_cast<std::size_t> (band)] = std::min (lo[static_cast<std::size_t> (band)], k);
        hi[static_cast<std::size_t> (band)] = std::max (hi[static_cast<std::size_t> (band)], k + 1);
    };
    for (int k = 0; k < numBins; ++k)
    {
        const double f = k * binHz;
        int band = 0;
        double w = 1.0;
        if (f >= fmin)
        {
            band = static_cast<int> (std::upper_bound (centres.begin(), centres.end(), f) - centres.begin()) - 1;
            if (band < count - 1)
            {
                const double u = std::log (f / centres[static_cast<std::size_t> (band)])
                               / std::log (centres[static_cast<std::size_t> (band) + 1] / centres[static_cast<std::size_t> (band)]);
                w = std::cos (halfPi * u) * std::cos (halfPi * u);
            }
            else
                band = count - 1;
        }
        firstBand[static_cast<std::size_t> (k)] = band;
        firstWeight[static_cast<std::size_t> (k)] = w;
        if (w > 0.0)
            touch (band, k);
        if (w < 1.0)
            touch (band + 1, k);
    }
    std::vector<std::size_t> offsets (static_cast<std::size_t> (count), 0);
    for (int b = 0; b < count; ++b)
    {
        if (hi[static_cast<std::size_t> (b)] <= lo[static_cast<std::size_t> (b)])
            continue;  // a band no bin reaches (narrow bands at the low end)
        TimeBand band;
        band.lo = lo[static_cast<std::size_t> (b)];
        band.hi = hi[static_cast<std::size_t> (b)];
        band.index = b;
        band.centreHz = static_cast<float> (centres[static_cast<std::size_t> (b)]);
        band.weightOffset = weights.size();
        offsets[static_cast<std::size_t> (b)] = weights.size();
        weights.resize (weights.size() + static_cast<std::size_t> (band.hi - band.lo), 0.0f);
        band.fftSize = 32;
        while (band.fftSize < 4 * band.hi && band.fftSize < fftSize)
            band.fftSize *= 2;
        bands.push_back (band);
    }
    for (int k = 0; k < numBins; ++k)
    {
        const int band = firstBand[static_cast<std::size_t> (k)];
        const double w = firstWeight[static_cast<std::size_t> (k)];
        if (w > 0.0)
            weights[offsets[static_cast<std::size_t> (band)] + static_cast<std::size_t> (k - lo[static_cast<std::size_t> (band)])] = static_cast<float> (std::sqrt (w));
        if (w < 1.0)
            weights[offsets[static_cast<std::size_t> (band) + 1] + static_cast<std::size_t> (k - lo[static_cast<std::size_t> (band) + 1])] = static_cast<float> (std::sqrt (1.0 - w));
    }
    // Each band's place along the curves: the centroid of its crossfade weights (the squares
    // of the amplitude weights) in log frequency.
    std::vector<float> power;
    for (TimeBand& band : bands)
    {
        const auto n = static_cast<std::size_t> (band.hi - band.lo);
        power.assign (n, 0.0f);
        for (std::size_t i = 0; i < n; ++i)
            power[i] = weights[band.weightOffset + i] * weights[band.weightOffset + i];
        band.curveX = bandCurveX (power.data(), band.lo, static_cast<int> (n), binHz, band.centreHz);
    }
}

void TimeBandLayoutTable::build (int sampleRate, int fftSize, float narrowestBandSemitones)
{
    rate = sampleRate;
    streamSize = fftSize;
    const int last = narrowestBandSemitones > 0.0f ? bandSemitonesGridIndex (narrowestBandSemitones) : 0;
    layouts.assign (static_cast<std::size_t> (last) + 1, TimeBandLayout {});
    for (int index = 0; index <= last; ++index)
        layouts[static_cast<std::size_t> (index)].build (sampleRate, fftSize, bandSemitonesFromGrid (index));
}

const TimeBandLayout& TimeBandLayoutTable::forSemitones (float semitones) const noexcept
{
    static const TimeBandLayout none;  // an unbuilt table: no bands (streams take that as the full band)
    if (layouts.empty())
        return none;
    return layouts[static_cast<std::size_t> (std::min (bandSemitonesGridIndex (semitones), size() - 1))];
}

const TimeBandLayout& TimeBandLayoutTable::forShape (float shape) const noexcept
{
    return forSemitones (timeBandSemitones (shape));
}

std::size_t TimeBandLayoutTable::bytes() const noexcept
{
    std::size_t total = layouts.size() * sizeof (TimeBandLayout);
    for (const TimeBandLayout& layout : layouts)
        total += layout.bands.size() * sizeof (TimeBand) + layout.weights.size() * sizeof (float);
    return total;
}

} // namespace gss
