#include "core/engine/Curves.h"

#include <algorithm>
#include <cmath>

namespace gss
{

float Curve::at (float position) const noexcept
{
    const float p = std::isfinite (position) ? std::clamp (position, 0.0f, 1.0f) : 0.0f;
    float v = 0.0f;
    const int n = std::clamp (numPoints, 0, maxPoints);
    if (n > 0)
    {
        // np.interp: the nearest point's value outside them, straight lines between.
        if (p <= x[0])
            v = y[0];
        else if (p >= x[static_cast<std::size_t> (n - 1)])
            v = y[static_cast<std::size_t> (n - 1)];
        else
        {
            int i = 0;
            while (i + 2 < n && x[static_cast<std::size_t> (i + 1)] <= p)
                ++i;
            const float x0 = x[static_cast<std::size_t> (i)], x1 = x[static_cast<std::size_t> (i + 1)];
            const float y0 = y[static_cast<std::size_t> (i)], y1 = y[static_cast<std::size_t> (i + 1)];
            v = x1 > x0 ? y0 + (y1 - y0) * (p - x0) / (x1 - x0) : y1;
        }
    }
    else
    {
        const float t = std::isfinite (tilt) ? std::clamp (tilt, -1.0f, 1.0f) : 0.0f;
        if (t != 0.0f)
        {
            const float b = std::isfinite (bend) ? std::clamp (bend, -1.0f, 1.0f) : 0.0f;
            const float u = std::pow (p, std::exp2 (-2.0f * b));
            v = t * (2.0f * u - 1.0f);
        }
    }
    return std::isfinite (v) ? std::clamp (v, -1.0f, 1.0f) : 0.0f;
}

bool Curve::flat() const noexcept
{
    const int n = std::clamp (numPoints, 0, maxPoints);
    if (n == 0)
        return ! (std::isfinite (tilt) && tilt != 0.0f);
    for (int i = 0; i < n; ++i)
        if (std::isfinite (y[static_cast<std::size_t> (i)]) && y[static_cast<std::size_t> (i)] != 0.0f)
            return false;
    return true;
}

bool PlayheadCurves::flat() const noexcept
{
    for (int i = 0; i < count; ++i)
        if (! (*this)[i].flat())
            return false;
    return true;
}

const Curve& PlayheadCurves::operator[] (int i) const noexcept
{
    switch (i)
    {
        case 0: return offset;
        case 1: return speed;
        case 2: return freeze;
        case 3: return spray;
        case 4: return volume;
        default: return mixB;
    }
}

Curve& PlayheadCurves::operator[] (int i) noexcept
{
    return const_cast<Curve&> (static_cast<const PlayheadCurves&> (*this)[i]);
}

float frequencyToCurveX (double hz) noexcept
{
    if (! (hz > 0.0) || ! std::isfinite (hz))
        return 0.0f;
    const double x = std::log (hz / curveLowHz) / std::log (static_cast<double> (curveHighHz) / curveLowHz);
    return static_cast<float> (std::clamp (x, 0.0, 1.0));
}

float bandCurveX (const float* w, int lo, int count, double binHz, double centreHz) noexcept
{
    double mass = 0.0, sum = 0.0;
    for (int i = 0; i < count; ++i)
    {
        const double hz = (lo + i) * binHz;
        if (hz < curveLowHz || hz > curveHighHz || ! (w[i] > 0.0f))
            continue;
        mass += w[i];
        sum += w[i] * std::log (hz);
    }
    return mass > 0.0 ? frequencyToCurveX (std::exp (sum / mass)) : frequencyToCurveX (centreHz);
}

GrainProgram BandCurves::at (float x) const noexcept
{
    GrainProgram p;
    p.keep = std::isfinite (keep) ? std::clamp (keep, 0.0f, 1.0f) : 1.0f;
    if (curves == nullptr)
        return p;
    const PlayheadCurves& c = *curves;
    const double range = std::isfinite (c.offsetRangeSec) ? std::clamp (c.offsetRangeSec, 0.0, 10.0) : 2.0;
    p.offsetSec = 0.0 - static_cast<double> (c.offset.at (x)) * range * (std::isfinite (offsetScale) ? offsetScale : 1.0);  // heard later: reads earlier
    double speedScale = c.freeze.at (x) > 0.0f ? 0.0 : std::exp2 (2.0 * static_cast<double> (c.speed.at (x)));
    if (speedScale > 1.0 && speed * speedScale > maxSpeed)
        speedScale = std::max (1.0, maxSpeed / speed);
    double sprayScale = std::exp2 (2.0 * static_cast<double> (c.spray.at (x)));
    if (sprayScale > 1.0 && spraySec * sprayScale > maxSpraySec)
        sprayScale = std::max (1.0, maxSpraySec / spraySec);
    p.speedScale = speedScale;
    p.sprayScale = sprayScale;
    p.gain = static_cast<float> (std::pow (10.0, 12.0 * static_cast<double> (c.volume.at (x)) / 20.0));
    if (mixSign != 0.0f)
        p.keep = std::clamp (p.keep + mixSign * c.mixB.at (x), 0.0f, 1.0f);
    return p;
}

float largestMixB (const PlayheadCurves& curves, float mixB) noexcept
{
    const float main = std::isfinite (mixB) ? std::clamp (mixB, 0.0f, 1.0f) : 0.0f;
    const Curve& c = curves.mixB;
    float most = c.at (0.0f);
    for (int i = 1; i <= 128; ++i)
        most = std::max (most, c.at (static_cast<float> (i) / 128.0f));
    for (int i = 0; i < std::clamp (c.numPoints, 0, Curve::maxPoints); ++i)
        most = std::max (most, c.at (c.x[static_cast<std::size_t> (i)]));
    return std::clamp (main + most, 0.0f, 1.0f);
}

} // namespace gss
