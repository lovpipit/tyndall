#include "plugin/VisualModel.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace gssvis
{
namespace
{
constexpr double twoPi = 6.283185307179586;
// The light's stops (ART_DIRECTION §4): 2400, 3200, 4500, 6500, 9000, 15000 K.
constexpr std::array<std::array<float, 3>, 6> stops { { { 255.0f, 200.0f, 148.0f },
                                                       { 255.0f, 216.0f, 183.0f },
                                                       { 255.0f, 235.0f, 218.0f },
                                                       { 255.0f, 254.0f, 250.0f },
                                                       { 224.0f, 233.0f, 255.0f },
                                                       { 203.0f, 220.0f, 255.0f } } };
// The approved sample's window (design px) and its beads at density d: 3000 + 17000 d.
constexpr float sampleArea = 582.0f * 190.0f;

float semitonePx (float heightPx) noexcept
{
    return heightPx / (noteTop - noteBottom);
}

std::uint32_t nextRandom (std::uint32_t& state) noexcept
{
    state = state * 1664525u + 1013904223u;
    return state;
}

float uniform (std::uint32_t& state) noexcept
{
    return static_cast<float> (nextRandom (state) >> 8) * (1.0f / 16777216.0f);
}
} // namespace

Rgb lightAt (float u) noexcept
{
    const float at = std::clamp (std::isfinite (u) ? u : 0.5f, 0.0f, 1.0f) * static_cast<float> (stops.size() - 1);
    const auto i = std::min (stops.size() - 2, static_cast<std::size_t> (at));
    const float v = at - static_cast<float> (i);
    const auto mixed = [&] (int c) {
        return (stops[i][static_cast<std::size_t> (c)] + (stops[i + 1][static_cast<std::size_t> (c)] - stops[i][static_cast<std::size_t> (c)]) * v) / 255.0f;
    };
    return { mixed (0), mixed (1), mixed (2) };
}

float layerLight (int k, int layers) noexcept
{
    return layers > 1 ? std::clamp (static_cast<float> (k) / static_cast<float> (layers - 1), 0.0f, 1.0f) : 0.5f;
}

float noteToY (float note) noexcept
{
    return (note - noteBottom) / (noteTop - noteBottom);
}

float yToNote (float y) noexcept
{
    return noteBottom + y * (noteTop - noteBottom);
}

float strandAt (const GssAudioProcessor::Overview& o, float x, float y, float heightPx) noexcept
{
    using O = GssAudioProcessor::Overview;
    if (o.spectrum.size() != static_cast<std::size_t> (O::noteRows) * O::columns || heightPx <= 0.0f)
        return 0.0f;
    const float note = yToNote (y);
    const float nearest = std::round (note);
    const int row = static_cast<int> (nearest) - O::noteLow;
    if (row < 0 || row >= O::noteRows)
        return 0.0f;
    const int column = std::clamp (static_cast<int> (x * O::columns), 0, O::columns - 1);
    const float level = o.spectrum[static_cast<std::size_t> (row) * O::columns + static_cast<std::size_t> (column)];
    const float shown = std::pow (std::clamp ((level - 0.45f) / 0.55f, 0.0f, 1.0f), 1.3f);  // the top 33 dB
    const float dy = (note - nearest) * semitonePx (heightPx);
    return shown * std::exp (-0.5f * dy * dy);
}

float keyLineAt (const gss::Key& key, float y, float heightPx) noexcept
{
    if (heightPx <= 0.0f)
        return 0.0f;
    const float note = yToNote (y);
    const float nearest = std::round (note);
    const int pc = ((static_cast<int> (nearest) % 12) + 12) % 12;
    if (! key.contains (pc))
        return 0.0f;
    const float dy = (note - nearest) * semitonePx (heightPx);
    return (pc == key.rootPc ? 1.0f : 0.45f) * std::exp (-dy * dy / 0.45f);
}

std::vector<Bead> layBeads (const GssAudioProcessor::Overview& o, float widthPx, float heightPx, float density, std::uint32_t seed,
                            const std::atomic<bool>* cancel)
{
    std::vector<Bead> beads;
    if (! (widthPx > 0.0f && heightPx > 0.0f))
        return beads;
    const float d = std::clamp (std::isfinite (density) ? density : 0.6f, 0.0f, 1.0f);
    const auto wanted = static_cast<std::size_t> (std::lround ((3000.0f + 17000.0f * d) * widthPx * heightPx / sampleArea));
    beads.reserve (wanted);
    std::uint32_t state = seed * 2654435761u + 1u;
    for (std::size_t tries = 0; beads.size() < wanted && tries < wanted * 20; ++tries)  // (a sparse spectrum: fewer beads)
    {
        if (cancel != nullptr && (tries & 4095) == 0 && cancel->load (std::memory_order_relaxed))
            break;
        const float x = uniform (state), y = uniform (state);
        const float strand = std::min (1.0f, strandAt (o, x, y, heightPx)), line = keyLineAt (o.keyShown, y, heightPx);
        if (uniform (state) > 0.012f + strand + 0.4f * line)
            continue;
        Bead b;
        b.x = x;
        b.y = y;
        b.strand = strand;
        b.keyLine = line;
        b.factor = 0.55f + 0.9f * uniform (state);
        b.phase = static_cast<float> (twoPi) * uniform (state);
        b.light = std::clamp (y, 0.0f, 1.0f);
        beads.push_back (b);
    }
    return beads;
}

WindowLight windowLight (int slot, bool bothLoaded, float share) noexcept
{
    WindowLight w;
    if (! bothLoaded)
        return w;  // (one sample: all its light)
    const float s = std::clamp (std::isfinite (share) ? share : 0.5f, 0.0f, 1.0f);
    const float rel = s / std::max ({ s, 1.0f - s, 1.0e-6f });  // against the larger share
    w.brightness = 0.14f + 0.86f * rel;
    w.saturation = std::pow (rel, 0.9f);
    w.tint = slot == 0 ? Rgb { 255.0f / 255.0f, 196.0f / 255.0f, 140.0f / 255.0f } : Rgb { 196.0f / 255.0f, 214.0f / 255.0f, 1.0f };
    w.tintAmount = 0.45f;
    return w;
}

Rgb shownLight (const Rgb& c, const WindowLight& w) noexcept
{
    const float l = 0.3f * c.r + 0.59f * c.g + 0.11f * c.b;
    Rgb q { l + (c.r - l) * w.saturation, l + (c.g - l) * w.saturation, l + (c.b - l) * w.saturation };
    q = { q.r + (w.tint.r - q.r) * w.tintAmount, q.g + (w.tint.g - q.g) * w.tintAmount, q.b + (w.tint.b - q.b) * w.tintAmount };
    return { q.r * w.brightness, q.g * w.brightness, q.b * w.brightness };
}

void QualityGovernor::reset (double nowSec) noexcept
{
    count = 0;
    calm = 0;
    windowStart = nowSec;
    judgedFrom = nowSec + 2.0;
}

std::array<GssAudioProcessor::Playheads, 2> shownPlayheads (const GssAudioProcessor::Playheads& heads, const GssAudioProcessor::Overview* a,
                                                            const GssAudioProcessor::Overview* b, double nowSec) noexcept
{
    // (The tracks: the playheads are on the shared timeline, the same over both windows.)
    std::array<GssAudioProcessor::Playheads, 2> shown { heads, heads };
    juce::ignoreUnused (a);
    auto& h = shown[1];
    if (b == nullptr)
        h.layers = h.bands = 0;
    for (auto& s : shown)
        if (s.stamp > 0.0 && nowSec - s.stamp > 0.3)
            s.layers = s.bands = 0;
    return shown;
}

int QualityGovernor::frame (double nowSec, float ms, float dueMs, bool byInterval) noexcept
{
    if (windowStart < 0.0)
        reset (nowSec);
    if (forced >= 0)
        return forced;
    if (count < static_cast<int> (samples.size()) && std::isfinite (ms))
        samples[static_cast<std::size_t> (count++)] = ms;
    if (nowSec - windowStart < 1.0)
        return current;
    const float due = std::max (1.0f, dueMs);
    bool over = false, quiet = false;
    if (count >= 20 && nowSec >= judgedFrom)
    {
        if (byInterval)
        {
            const auto late = [&] (float factor) {
                return static_cast<float> (std::count_if (samples.begin(), samples.begin() + count, [&] (float x) { return x > factor * due; }))
                       / static_cast<float> (count);
            };
            over = late (1.5f) > 0.2f;
            quiet = late (1.2f) < 0.02f;
        }
        else
        {
            const auto p90 = samples.begin() + (count * 9) / 10;
            std::nth_element (samples.begin(), p90, samples.begin() + count);
            over = *p90 > 0.5f * due;
            quiet = *p90 < 0.18f * due;
        }
    }
    if (over && current < lightest)
    {
        if (nowSec - steppedUp < 30.0)
            calmNeeded = std::min (calmNeeded * 2, 80);  // (the step up taken back)
        ++current;
        changed = nowSec;
        calm = 0;
    }
    else if (quiet)
    {
        if (++calm >= calmNeeded && current > 0 && nowSec - changed >= static_cast<double> (calmNeeded))
        {
            --current;
            changed = steppedUp = nowSec;
            calm = 0;
        }
    }
    else
        calm = 0;
    count = 0;
    windowStart = nowSec;
    return current;
}

void GlintBand::follow (double dt, bool mouseIn, float mouseX, float mouseY) noexcept
{
    if (! mouseIn || ! std::isfinite (mouseX) || ! std::isfinite (mouseY))
        return;  // (away: it stays)
    const float target = mouseX - mouseY * slope;  // the band through the mouse
    x0 += (target - x0) * std::min (1.0f, static_cast<float> (std::max (0.0, dt)) / 0.12f);
}

float GlintBand::across (float slabX, float slabY, float slabWidth) const noexcept
{
    return (x0 + slabY * slope - slabX) / std::max (1.0f, slabWidth);
}

float GlintBand::at (float xPx, float yPx) const noexcept
{
    const float d = xPx - (x0 + yPx * slope);
    return std::exp (-d * d / (2.0f * sigmaPx * sigmaPx));
}

float breathing (double seconds) noexcept
{
    return static_cast<float> (0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * seconds / 2.4));
}

float bandStrength (const GssAudioProcessor::Overview& o, int layer, float loHz, float hiHz, double atSec) noexcept
{
    using O = GssAudioProcessor::Overview;
    if (! (o.seconds > 0.0) || ! std::isfinite (loHz) || ! std::isfinite (hiHz) || ! (hiHz > loHz) || ! (loHz > 0.0f) || ! std::isfinite (atSec))
        return 1.0f;
    const auto column = static_cast<std::size_t> (std::clamp (atSec / o.seconds, 0.0, 1.0) * (O::columns - 1));
    const auto cubed = [] (float v) { return v * v * v; };
    if (layer >= 0)
    {
        // Its layer's spectrum: rows evenly in log frequency.
        if (layer >= o.layers || o.layerSpectrum.size() != static_cast<std::size_t> (o.layers) * O::spectrumRows * O::columns)
            return 1.0f;
        const float span = std::log (O::spectrumHighHz / O::spectrumLowHz);
        const auto rowOf = [&] (float hz) { return std::log (std::max (hz, 1.0f) / O::spectrumLowHz) / span * static_cast<float> (O::spectrumRows); };
        const int r0 = std::clamp (static_cast<int> (std::floor (rowOf (loHz))), 0, O::spectrumRows - 1);
        const int r1 = std::clamp (static_cast<int> (std::ceil (rowOf (hiHz))) - 1, r0, O::spectrumRows - 1);
        float sum = 0.0f;
        for (int r = r0; r <= r1; ++r)
            sum += cubed (o.layerSpectrum[(static_cast<std::size_t> (layer) * O::spectrumRows + static_cast<std::size_t> (r)) * O::columns + column]);
        return sum / static_cast<float> (r1 - r0 + 1);
    }
    // No layer (Classic's bands): the whole sample's spectrum, a semitone a row.
    if (o.spectrum.size() != static_cast<std::size_t> (O::noteRows) * O::columns)
        return 1.0f;
    const auto midiOf = [] (float hz) { return 69.0f + 12.0f * std::log2 (std::max (hz, 1.0f) / 440.0f); };
    const int r0 = std::clamp (static_cast<int> (std::floor (midiOf (loHz))) - O::noteLow, 0, O::noteRows - 1);
    const int r1 = std::clamp (static_cast<int> (std::ceil (midiOf (hiHz))) - O::noteLow - 1, r0, O::noteRows - 1);
    float sum = 0.0f;
    for (int r = r0; r <= r1; ++r)
        sum += cubed (o.spectrum[static_cast<std::size_t> (r) * O::columns + column]);
    return sum / static_cast<float> (r1 - r0 + 1);
}

bool footprintOf (const gss::Particle& p, double now, const GssAudioProcessor::Overview& o, float widthPx, float heightPx, float snap,
                  Footprint& out, float x0, float pxPerSecond, float clipX0, float clipX1) noexcept
{
    if (! (o.seconds > 0.0) || ! (widthPx > 0.0f && heightPx > 0.0f))
        return false;
    const double age = now - p.stamp;
    if (! (age >= 0.0))
        return false;
    const double perSecond = pxPerSecond > 0.0f ? pxPerSecond : widthPx / o.seconds;
    const auto xOf = [&] (double seconds) { return static_cast<float> (x0 + seconds * perSecond); };
    out = Footprint {};
    out.layer = p.layer;
    if (p.kind == gss::Particle::Kind::attack)
    {
        if (age > 0.6)
            return false;
        out.attack = true;
        out.cx = xOf (p.sourceSec);
        out.hw = 1.5f;
        if (out.cx < clipX0 || out.cx > clipX1)
            return false;
        out.cy = heightPx * 0.5f;
        out.hh = heightPx * 0.5f;
        out.light = 0.5f;
        out.level = static_cast<float> (std::exp (-age / 0.12)) * std::clamp (p.gain, 0.0f, 1.0f);
        return out.cx >= -out.hw && out.cx <= widthPx + out.hw;
    }
    const double length = std::max (0.01, static_cast<double> (p.lengthSec));
    if (age > length)
        return false;
    const double span = std::max (0.0, static_cast<double> (p.spanSec));
    out.cx = xOf (p.sourceSec + span * 0.5);
    out.hw = std::max (1.5f, static_cast<float> (span * 0.5 * perSecond));
    if (out.cx < clipX0 || out.cx > clipX1)
        return false;
    if (out.cx + out.hw < 0.0f || out.cx - out.hw > widthPx)
        return false;
    // Its pitch range: its band, else its layer's, else all.
    float lo = noteBottom, hi = noteTop;
    const auto midiOf = [] (float hz) { return 69.0f + 12.0f * std::log2 (hz / 440.0f); };
    if (p.loHz > 0.0f && p.hiHz > p.loHz)
    {
        lo = midiOf (p.loHz);
        hi = midiOf (p.hiHz);
    }
    else if (p.layer >= 0 && static_cast<std::size_t> (p.layer) < o.layerLowNote.size() && o.layerLowNote.size() == o.layerHighNote.size())
    {
        lo = o.layerLowNote[static_cast<std::size_t> (p.layer)];
        hi = o.layerHighNote[static_cast<std::size_t> (p.layer)];
    }
    float centre = 0.5f * (lo + hi);
    const float half = std::max (0.0f, 0.5f * (hi - lo));
    if (hi - lo < 2.0f && snap > 0.0f)
    {
        const double u = std::min (1.0, age / (0.4 * length));
        const auto eased = static_cast<float> (1.0 - (1.0 - u) * (1.0 - u) * (1.0 - u));
        centre += (static_cast<float> (gss::snapMidi (centre, o.keyShown)) - centre) * std::clamp (snap, 0.0f, 1.0f) * eased;
    }
    out.cy = heightPx * (1.0f - noteToY (centre));
    out.hh = std::max (2.0f, half * semitonePx (heightPx));
    if (out.cy + out.hh < 0.0f || out.cy - out.hh > heightPx)
        return false;
    out.light = p.layer >= 0 && o.layers > 0 ? layerLight (p.layer, o.layers) : std::clamp (noteToY (centre), 0.0f, 1.0f);
    // Its light as its power (gain squared): the engines' gains fall as grains overlap (one over
    // the square root of how many), so many overlapping grains light about as much as a few.
    const float gain = std::clamp (p.gain, 0.0f, 2.0f);
    out.level = static_cast<float> (std::sin (3.141592653589793 * age / length)) * gain * gain;
    // A grain or tile in a band: as bright as the sound its layer has there when it reads
    // (2026-11-07: every layer has every band; a soloed bass layer's high bands, nearly empty,
    // lit the whole column).
    if (p.loHz > 0.0f && p.hiHz > p.loHz)
        out.strength = bandStrength (o, p.layer, p.loHz, p.hiHz, p.sourceSec + span * 0.5);
    return true;
}

void controlBeads (const ControlLight& c, std::vector<ControlBead>& out)
{
    const auto factorOf = [] (int i, float seed) { return 0.6f + 0.8f * std::abs (std::sin (static_cast<float> (i) * 12.9898f + seed)); };
    const float value = std::clamp (std::isfinite (c.value) ? c.value : 0.0f, 0.0f, 1.0f), from = std::clamp (c.from, 0.0f, 1.0f);
    const float lo = std::min (from, value), hi = std::max (from, value);
    if (c.kind == ControlLight::Kind::line)
    {
        const float length = std::max (0.0f, c.size);
        int i = 0;
        for (float px = 0.0f; px <= length + 0.01f; px += 3.0f, ++i)
        {
            const float u = length > 0.0f ? px / length : 0.0f;
            out.push_back ({ c.x + px, c.y, u >= lo - 1.0e-6f && u <= hi + 1.0e-6f, factorOf (i, c.x) });
        }
        return;
    }
    if (c.kind != ControlLight::Kind::knob && c.kind != ControlLight::Kind::hero && c.kind != ControlLight::Kind::tune)
        return;
    constexpr float a0 = 3.14159265f * 0.75f, a1 = 3.14159265f * 2.25f;
    const float r = std::max (2.0f, c.size), step = 1.5f / r;
    const float av = a0 + (a1 - a0) * value, af = a0 + (a1 - a0) * from;
    const float aLo = std::min (af, av), aHi = std::max (af, av);
    int i = 0;
    for (float a = a0; a <= a1 + 1.0e-6f; a += step, ++i)
        out.push_back ({ c.x + std::cos (a) * r, c.y + std::sin (a) * r, a >= aLo - 1.0e-6f && a <= aHi + 1.0e-6f, factorOf (i, c.x) });
}

} // namespace gssvis
