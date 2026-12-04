#include "core/engine/GrainLevel.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace gss
{
namespace
{
constexpr double pi = 3.14159265358979323846;

// Running integrals, from 0 over 0 .. 64 in steps of 1/8, of each envelope shape's |F (x)|^2 /
// F (0)^2 (F its Fourier transform over the grain, x in cycles per grain length: how much of a
// frequency two grains whose reads drift apart while they overlap still share) and of sinc^2
// (pi y) (the same for reads apart by a uniform spray). Their differences give the mean over a
// spectrum bin, exactly, however wide the bin is against the lobes.
struct CoherenceTables
{
    static constexpr int points = 513;
    static constexpr double step = 0.125;
    std::array<std::array<double, points>, 5> envelope {};
    std::array<double, points> spray {};
};

const CoherenceTables& coherenceTables (const GrainEngine& engine)
{
    // The envelope tables are the same in every engine: computed once, on first use (prepare).
    static const CoherenceTables tables = [&engine] {
        CoherenceTables t;
        const int n = GrainEngine::envelopePoints;
        for (std::size_t s = 0; s < t.envelope.size(); ++s)
        {
            const float* e = engine.envelopeTable (static_cast<GrainEnvelope> (s));
            double dc = 0.0;
            for (int i = 0; i <= n; ++i)
                dc += e[i];
            double previous = 1.0, total = 0.0;
            t.envelope[s][0] = 0.0;
            for (int j = 1; j < CoherenceTables::points; ++j)
            {
                const double x = j * CoherenceTables::step;
                double re = 0.0, im = 0.0;
                for (int i = 0; i <= n; ++i)
                {
                    const double angle = 2.0 * pi * x * i / n;
                    re += e[i] * std::cos (angle);
                    im += e[i] * std::sin (angle);
                }
                const double value = (re * re + im * im) / (dc * dc);
                total += 0.5 * (previous + value) * CoherenceTables::step;
                t.envelope[s][static_cast<std::size_t> (j)] = total;
                previous = value;
            }
        }
        double previous = 1.0, total = 0.0;
        for (int j = 1; j < CoherenceTables::points; ++j)
        {
            const double y = j * CoherenceTables::step, value = std::pow (std::sin (pi * y) / (pi * y), 2.0);
            total += 0.5 * (previous + value) * CoherenceTables::step;
            t.spray[static_cast<std::size_t> (j)] = total;
            previous = value;
        }
        return t;
    }();
    return tables;
}

// A running integral at x (beyond the table: the sinc^2 tail 1 / (2 pi^2 y^2), the envelopes'
// nothing worth counting).
double runningAt (const std::array<double, CoherenceTables::points>& c, double x, bool sincTail) noexcept
{
    if (! (x > 0.0))
        return 0.0;
    const double last = (CoherenceTables::points - 1) * CoherenceTables::step;
    if (x >= last)
        return c.back() + (sincTail ? (1.0 / last - 1.0 / x) / (2.0 * pi * pi) : 0.0);
    const double at = x / CoherenceTables::step;
    const auto i = static_cast<std::size_t> (at);
    return c[i] + (at - static_cast<double> (i)) * (c[i + 1] - c[i]);
}

// The mean over [a, b] (0 <= a < b) of the function the running integral c integrates (1 near 0).
double meanOver (const std::array<double, CoherenceTables::points>& c, double a, double b, bool sincTail) noexcept
{
    if (b - a < 1e-6)
        return 1.0;  // the whole bin within a millionth of a lobe of 0
    return (runningAt (c, b, sincTail) - runningAt (c, a, sincTail)) / (b - a);
}
} // namespace

void prepareGrainPower (const GrainEngine& engine)
{
    coherenceTables (engine);
}

GrainPower grainPower (const GrainEngine& engine, const float* spectrum, int bins, double binHz, double sprayScale,
                        const float* excess, double speedScale) noexcept
{
    const GrainSettings& s = engine.activeSettings();
    // Envelope mean and mean square after the engine's per-shape gain (which gives every shape
    // the smooth one's mean square).
    const float* table = engine.envelopeTable (s.envelope);
    double sum = 0.0, squares = 0.0;
    for (int i = 0; i <= GrainEngine::envelopePoints; ++i)
    {
        const double e = static_cast<double> (table[i]) * engine.envelopeGain (s.envelope);
        sum += e;
        squares += e * e;
    }
    const double m1 = sum / (GrainEngine::envelopePoints + 1), m2 = squares / (GrainEngine::envelopePoints + 1);
    // Per-grain volume, uniform in +-V dB.
    double v1 = 1.0, v2 = 1.0;
    if (s.volumeRandomDb > 0.0f)
    {
        const double V = s.volumeRandomDb, ln10 = std::log (10.0);
        v1 = (std::pow (10.0, V / 20.0) - std::pow (10.0, -V / 20.0)) / (2.0 * V * ln10 / 20.0);
        v2 = (std::pow (10.0, V / 10.0) - std::pow (10.0, -V / 10.0)) / (2.0 * V * ln10 / 10.0);
    }
    // Per-grain balance: the gains' mean (their mean square stays 1).
    double pan = 1.0;
    if (s.balanceRandom > 0.0f)
    {
        const double x = s.balanceRandom * pi / 4.0;
        pan = std::sin (x) / x;
    }
    // How alike two grains sounding together are (see the header), each bin's factors averaged
    // over the bin.
    const CoherenceTables& tables = coherenceTables (engine);
    const auto& envelope = tables.envelope[static_cast<std::size_t> (s.envelope)];
    const double plain = (1.0 - s.octaveProbability) * (1.0 - s.reverseProbability);
    const double speed = s.speed * (std::isfinite (speedScale) ? std::max (0.0, speedScale) : 1.0);
    const double drift = std::isfinite (speed) ? std::abs (1.0 - speed) * engine.grainSeconds() : 0.0;  // cycles per grain at 1 Hz
    const double spray = (std::isfinite (s.spraySec) ? std::max (0.0, s.spraySec) : 0.0)
                       * (std::isfinite (sprayScale) ? std::max (0.0, sprayScale) : 1.0);
    if (spectrum == nullptr)
    {
        bins = 1025;  // flat up to 24 kHz
        binHz = 24000.0 / 1024.0;
    }
    double inStep = 0.0, total = 0.0;
    for (int k = 0; k < bins; ++k)
    {
        const double p = spectrum != nullptr ? static_cast<double> (spectrum[k]) : 1.0;
        const double lo = std::max (0.0, (k - 0.5) * binHz), hi = (k + 0.5) * binHz;
        const double a = meanOver (tables.spray, 2.0 * lo * spray, 2.0 * hi * spray, true);
        const double b = meanOver (envelope, lo * drift, hi * drift, false);
        inStep += p * a * b * (excess != nullptr ? static_cast<double> (excess[k]) : 1.0);
        total += p;
    }
    const double alike = total > 0.0 ? plain * plain * inStep / total : 0.0;
    const double n = s.overlap;
    GrainPower power;
    power.apart = n * m2 * v2 / std::max (1.0, n);
    power.alike = alike * n * n * m1 * m1 * v1 * v1 * pan * pan / std::max (1.0, n);
    return power;
}

} // namespace gss
