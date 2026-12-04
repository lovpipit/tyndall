#include "plugin/GrainGlimpse.h"

#include "plugin/SpaceWidgets.h"  // mat::well, mat::glow
#include "plugin/Theme.h"

#include <algorithm>
#include <cmath>

namespace gssui
{

namespace
{
constexpr float beadStep = 4.0f;  // px between a line's beads

float uniform (std::minstd_rand& rng, float lo, float hi)
{
    return lo + (hi - lo) * static_cast<float> (rng() - std::minstd_rand::min()) / static_cast<float> (std::minstd_rand::max() - std::minstd_rand::min());
}

bool darkLook() noexcept
{
    return ! theme().isLight;
}

// A bead: unlit a faint mark; lit in the light (in the dark look with a little halo).
void bead (juce::Graphics& g, juce::Point<float> at, bool lit, juce::Colour light, float alpha, float d)
{
    if (! lit)
    {
        g.setColour (colours::dust.withAlpha (0.22f * alpha));
        g.fillEllipse (juce::Rectangle<float> (d * 0.85f, d * 0.85f).withCentre (at));
        return;
    }
    if (darkLook())
    {
        g.setColour (light.withAlpha (0.14f * alpha));
        g.fillEllipse (juce::Rectangle<float> (d * 2.4f, d * 2.4f).withCentre (at));
    }
    g.setColour (light.withAlpha (0.95f * alpha));
    g.fillEllipse (juce::Rectangle<float> (d, d).withCentre (at));
}
} // namespace

// ------------------------------------------------------------------------------------------ ENVELOPE

EnvelopeLine::EnvelopeLine()
{
    setInterceptsMouseClicks (false, false);
}

juce::Rectangle<float> EnvelopeLine::lineArea() const noexcept
{
    // (room at the left for Velocity's shadow)
    return getLocalBounds().toFloat().withTrimmedLeft (9.0f).withTrimmedRight (3.0f).reduced (0.0f, 3.0f);
}

EnvelopeLine::Widths EnvelopeLine::widths() const noexcept
{
    const auto logOf = [] (double s) { return static_cast<float> (std::log10 (1.0 + std::max (0.0, std::isfinite (s) ? s : 0.0) * 1000.0)); };
    const float a = logOf (shape.attack), d = logOf (shape.decay), r = logOf (shape.release), hold = 1.1f;
    const float sum = a + d + r + hold, w = lineArea().getWidth();
    return { w * a / sum, w * d / sum, w * hold / sum, w * r / sum };
}

float EnvelopeLine::levelAt (float x) const noexcept
{
    const auto w = widths();
    const float s = std::clamp (shape.sustain, 0.0f, 1.0f);
    if (x < w.attack)
        return x / std::max (1.0e-3f, w.attack);
    x -= w.attack;
    if (x < w.decay)
        return 1.0f - (1.0f - s) * x / std::max (1.0e-3f, w.decay);
    x -= w.decay;
    if (x < w.hold)
        return s;
    x -= w.hold;
    return std::max (0.0f, s * (1.0f - x / std::max (1.0e-3f, w.release)));
}

std::vector<juce::Point<float>> EnvelopeLine::points() const
{
    std::vector<juce::Point<float>> out;
    const auto area = lineArea();
    if (area.getWidth() < 8.0f || area.getHeight() < 2.0f)
        return out;
    for (float x = 0.0f; x <= area.getWidth() + 0.01f; x += beadStep)
        out.push_back ({ area.getX() + x, area.getBottom() - levelAt (x) * area.getHeight() });
    return out;
}

float EnvelopeLine::markAlong() const noexcept
{
    if (! note.sounding)
        return -1.0f;
    const auto w = widths();
    if (! note.released)
    {
        const double t = std::max (0.0, note.seconds), a = std::max (1.0e-4, shape.attack), d = std::max (0.0, shape.decay);
        if (t < a)
            return w.attack * static_cast<float> (t / a);
        if (d > 0.0 && t < a + d)
            return w.attack + w.decay * static_cast<float> ((t - a) / d);
        // (held: creeping a little way into the held stretch, so it reads as "on")
        return w.attack + w.decay + w.hold * static_cast<float> (std::min (0.35, (t - a - d) / 6.0));
    }
    if (note.level <= 0.001f)
        return -1.0f;
    // (let go: as far into Release as its level has fallen from where it was let go)
    const float fallen = std::clamp (1.0f - note.level / std::max (1.0e-3f, releasedFrom), 0.0f, 1.0f);
    return w.attack + w.decay + w.hold + w.release * fallen;
}

void EnvelopeLine::set (const Shape& s, const Note& n)
{
    const bool changed = ! (s == shape);
    shape = s;
    note = n;
    if (note.sounding && note.released && ! wasReleased)
        releasedFrom = std::max (1.0e-3f, note.level);
    wasReleased = note.sounding && note.released;
    const auto area = lineArea();
    const float along = markAlong();
    const juce::Point<float> next = along < 0.0f ? juce::Point<float> (-1.0f, -1.0f)
                                                 : juce::Point<float> (area.getX() + along, area.getBottom() - levelAt (along) * area.getHeight());
    if (changed || next.getDistanceFrom (mark) > 0.25f)
    {
        mark = next;
        repaint();
    }
}

void EnvelopeLine::paint (juce::Graphics& g)
{
    const auto area = lineArea();
    const auto light = colours::accent.get();
    const float along = markAlong();
    // Velocity: how high a soft press reaches (the depth's share taken off the top)
    const float reach = 1.0f - 0.8f * std::clamp (shape.velocity, 0.0f, 1.0f);
    for (float y = area.getBottom(); y >= area.getY() - 0.01f; y -= 3.0f)
    {
        const bool under = y >= area.getBottom() - reach * area.getHeight();
        g.setColour (colours::dust.withAlpha (under ? 0.32f : 0.1f));
        g.fillEllipse (juce::Rectangle<float> (1.4f, 1.4f).withCentre ({ area.getX() - 6.0f, y }));
    }
    for (const auto& p : points())
        bead (g, p, along >= 0.0f && p.x - area.getX() <= along + 0.01f, light, 1.0f, 1.8f);
    if (mark.x >= 0.0f)
    {
        if (darkLook())
            mat::glow (g, mark, light, 0.9f, 5.0f);
        g.setColour (darkLook() ? colours::core.get() : light);
        g.fillEllipse (juce::Rectangle<float> (3.2f, 3.2f).withCentre (mark));
    }
}

// ------------------------------------------------------------------------------------------ EACH GRAIN

GrainGlimpse::GrainGlimpse()
{
    setInterceptsMouseClicks (false, false);
}

void GrainGlimpse::set (const Look& l, bool sounding, double t)
{
    const bool changed = ! (l == look);
    const auto had = ghosts.size();
    look = l;
    now = t;
    ghosts.erase (std::remove_if (ghosts.begin(), ghosts.end(), [this] (const Ghost& g) { return now - g.born >= life; }), ghosts.end());
    if (! sounding)
        nextBirth = now;  // (the first grain of a note at once)
    else if (now >= nextBirth && ghosts.size() < 24)
    {
        Ghost q;
        q.born = now;
        q.skew = std::clamp (look.skew + uniform (rng, -1.0f, 1.0f) * look.skewRandom, -1.0f, 1.0f);
        q.length = 1.0f + uniform (rng, -1.0f, 1.0f) * std::clamp (look.lengthJitter, 0.0f, 0.9f);
        q.gain = std::pow (10.0f, uniform (rng, -1.0f, 1.0f) * std::max (0.0f, look.volumeDb) / 20.0f);
        q.reverse = uniform (rng, 0.0f, 1.0f) < look.reverse;
        q.octave = uniform (rng, 0.0f, 1.0f) < look.octave ? (uniform (rng, 0.0f, 1.0f) < 0.5f ? 1 : -1) : 0;
        q.pan = uniform (rng, -1.0f, 1.0f) * std::clamp (look.pan, 0.0f, 1.0f);
        q.place = uniform (rng, 0.0f, 1.0f);
        ghosts.push_back (q);
        nextBirth = now + 0.07 + 0.08 * static_cast<double> (uniform (rng, 0.0f, 1.0f));
    }
    if (changed || ! ghosts.empty() || ghosts.size() != had)
        repaint();
}

float GrainGlimpse::alphaOf (const Ghost& g) const noexcept
{
    const float a = static_cast<float> ((now - g.born) / life);
    return std::clamp (a < 0.12f ? a / 0.12f : 1.0f - (a - 0.12f) / 0.88f, 0.0f, 1.0f);
}

void GrainGlimpse::grainBeads (juce::Graphics& g, juce::Rectangle<float> area, float skew, bool cool, float alpha, float d) const
{
    if (alpha < 0.01f || area.getWidth() < 2.0f)
        return;
    const auto light = cool ? colours::trackB.get() : colours::accent.get();
    const int n = std::max (6, juce::roundToInt (area.getWidth() / 3.2f));
    const float peak = 0.5f + 0.4f * std::clamp (skew, -1.0f, 1.0f);
    for (int i = 0; i <= n; ++i)
    {
        const float u = static_cast<float> (i) / static_cast<float> (n), v = gss::GrainEngine::envelopeAt (look.shape, u, peak);
        const juce::Point<float> at (area.getX() + u * area.getWidth(), area.getBottom() - v * area.getHeight());
        if (darkLook() && v > 0.55f)
        {
            g.setColour (light.withAlpha (0.12f * alpha));
            g.fillEllipse (juce::Rectangle<float> (d * 2.4f, d * 2.4f).withCentre (at));
        }
        g.setColour (light.withAlpha (alpha * (0.35f + 0.6f * v)));
        g.fillEllipse (juce::Rectangle<float> (d, d).withCentre (at));
    }
}

void GrainGlimpse::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    mat::well (g, r, 10.0f);
    {
        // (what is drawn stays inside the window)
        juce::Path inside;
        inside.addRoundedRectangle (r.reduced (1.0f), 9.0f);
        g.reduceClipRegion (inside);
    }
    const float cx = r.getCentreX(), floor = r.getBottom() - 20.0f, h = std::max (4.0f, std::min (48.0f, r.getHeight() - 30.0f)), w = std::max (20.0f, std::min (150.0f, r.getWidth() - 40.0f));
    const juce::Rectangle<float> one (cx - 0.5f * w, floor - h, w, h);
    // Skew rnd: where the peak may be, a faint shadow
    if (look.skewRandom > 0.01f)
        for (float k = -1.0f; k <= 1.001f; k += 0.25f)
            grainBeads (g, one, look.skew + k * look.skewRandom, false, 0.1f, 0.9f);
    const float panY = r.getBottom() - 9.0f;
    for (const auto& q : ghosts)
    {
        const float a = alphaOf (q), gw = w * q.length, gh = std::max (2.0f, std::min (r.getHeight() - 36.0f, h * q.gain));
        grainBeads (g, { cx - 0.5f * gw + (q.place - 0.5f) * 30.0f, floor - gh - 9.0f * static_cast<float> (q.octave), gw, gh }, q.skew, q.reverse, 0.55f * a, 0.9f);
        g.setColour ((q.reverse ? colours::trackB.get() : colours::accent.get()).withAlpha (a));
        g.fillEllipse (juce::Rectangle<float> (3.6f, 3.6f).withCentre ({ cx + q.pan * (0.5f * r.getWidth() - 26.0f), panY }));
    }
    grainBeads (g, one, look.skew, false, 1.0f, 1.3f);
    for (float x = r.getX() + 16.0f; x <= r.getRight() - 16.0f; x += 6.0f)
    {
        g.setColour (colours::dust.withAlpha (0.2f));
        g.fillEllipse (juce::Rectangle<float> (1.6f, 1.6f).withCentre ({ x, panY }));
    }
}

void GrainGlimpse::paintLine (juce::Graphics& g, juce::Rectangle<float> line, float alpha) const
{
    if (line.getWidth() < 60.0f || alpha < 0.01f)
        return;
    for (const auto& q : ghosts)
    {
        const float gw = 22.0f * q.length, gh = 9.0f * std::min (1.3f, q.gain);
        const float x = line.getX() + 12.0f + q.place * std::max (0.0f, line.getWidth() - gw - 24.0f);
        grainBeads (g, { x, line.getCentreY() + 1.0f - gh - 2.0f * static_cast<float> (q.octave), gw, gh }, q.skew, q.reverse, alphaOf (q) * alpha, 0.85f);
    }
}

} // namespace gssui
