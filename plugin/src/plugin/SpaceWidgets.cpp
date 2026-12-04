#include "plugin/SpaceWidgets.h"

#include "plugin/Ui.h"

#include <algorithm>
#include <cmath>

namespace gssui
{
namespace
{
constexpr float pi = 3.14159265359f;

juce::Colour mixed (juce::Colour a, juce::Colour b, float t)
{
    return a.interpolatedWith (b, std::clamp (t, 0.0f, 1.0f));
}

// A soft shadow under a raised shape: a few rounded layers, each a little wider and lower (no
// blur: cheap enough to repaint a moving picture in a key every frame).
void softShadow (juce::Graphics& g, juce::Rectangle<float> r, float radius, float drop, float spread, float alpha)
{
    constexpr int layers = 5;
    for (int i = layers; i >= 1; --i)
    {
        const float k = static_cast<float> (i) / layers;
        g.setColour (colours::shade.withAlpha (alpha / layers * (1.2f - 0.6f * k)));
        g.fillRoundedRectangle (r.translated (0.0f, drop * k).expanded (spread * k), radius + spread * k);
    }
}

// A cut-in shape's inner shadow: dark along its top, a hairline round it inside.
void innerShadow (juce::Graphics& g, const juce::Path& p, juce::Rectangle<float> r, float depth, float topAlpha, float rimAlpha)
{
    g.saveState();
    g.reduceClipRegion (p);
    juce::ColourGradient top (colours::shade.withAlpha (topAlpha), 0.0f, r.getY(), colours::shade.withAlpha (0.0f), 0.0f, r.getY() + depth, false);
    g.setGradientFill (top);
    g.fillRect (r.withHeight (depth + 1.0f));
    g.setColour (colours::shade.withAlpha (rimAlpha));
    g.strokePath (p, juce::PathStrokeType (2.0f));
    g.restoreState();
}

// The material's grain: a tile of the theme's light and shadow, made again when the theme in use
// is another one. (The message thread's: whatever paints with it paints there.)
const juce::Image& noiseTile()
{
    static juce::Image tile;
    static const Theme* madeFor = nullptr;
    if (const Theme* now = &theme(); now != madeFor || ! tile.isValid())
    {
        juce::Image im (juce::Image::ARGB, 160, 160, true, juce::SoftwareImageType());
        juce::Random r (0x9e37);
        for (int y = 0; y < 160; ++y)
            for (int x = 0; x < 160; ++x)
            {
                const bool white = r.nextFloat() < 0.5f;
                im.setPixelAt (x, y, (white ? now->sheen : now->shade).withAlpha (r.nextFloat() * 0.55f));
            }
        tile = im;
        madeFor = now;
    }
    return tile;
}

// Letter-spaced words drawn one glyph run (JUCE's kerning factor: spacing / size).
void drawCaps (juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area, float size, float spacing, juce::Colour c,
               juce::Justification j = juce::Justification::centredLeft)
{
    g.setFont (mat::font (size, spacing));
    g.setColour (c);
    g.drawText (text, area, j, false);
}
} // namespace

namespace mat
{
juce::Font font (float size, float spacing, bool bold)
{
    return uiFont (size, bold).withExtraKerningFactor (spacing / std::max (1.0f, size));
}

float widthOf (const juce::Font& f, const juce::String& text)
{
    return juce::GlyphArrangement::getStringWidth (f, text);
}

void well (juce::Graphics& g, juce::Rectangle<float> r, float radius)
{
    // its lower lip catching the light, its floor, its inner shadow
    g.setColour (colours::sheen.withAlpha (0.05f));
    g.fillRoundedRectangle (r.translated (0.0f, 1.0f), radius);
    juce::Path p;
    p.addRoundedRectangle (r, radius);
    g.setGradientFill (juce::ColourGradient (colours::wellHi, 0.0f, r.getY(), colours::wellLo, 0.0f, r.getBottom(), false));
    g.fillPath (p);
    innerShadow (g, p, r, 5.0f, 0.95f, 0.6f);
    g.setColour (colours::sheen.withAlpha (0.02f));
    g.fillRect (r.getX() + radius, r.getBottom() - 1.0f, r.getWidth() - 2.0f * radius, 1.0f);
}

void bay (juce::Graphics& g, juce::Rectangle<float> r, float lit, juce::Colour light)
{
    constexpr float radius = 14.0f;
    g.setColour (colours::sheen.withAlpha (0.05f));
    g.fillRoundedRectangle (r.translated (0.0f, 1.0f), radius);
    juce::Path p;
    p.addRoundedRectangle (r, radius);
    g.setGradientFill (juce::ColourGradient (colours::bayHi, 0.0f, r.getY(), colours::bayLo, 0.0f, r.getBottom(), false));
    g.fillPath (p);
    if (lit > 0.01f)
    {
        // (on: its light rising from its foot, in its colour)
        g.saveState();
        g.reduceClipRegion (p);
        g.setGradientFill (juce::ColourGradient (light.withAlpha (0.12f * lit), 0.0f, r.getBottom(), light.withAlpha (0.0f), 0.0f, r.getBottom() - 56.0f, false));
        g.fillRect (r.withTop (r.getBottom() - 56.0f));
        g.restoreState();
    }
    innerShadow (g, p, r, 5.0f, 0.95f, 0.6f);
    grain (g, r, radius, 0.035f);
}

void aperture (juce::Graphics& g, juce::Rectangle<float> r, float on, float hot, juce::Colour light)
{
    constexpr float radius = 9.0f;
    g.setColour (colours::sheen.withAlpha (0.05f + 0.01f * std::max (on, hot)));
    g.fillRoundedRectangle (r.translated (0.0f, 1.0f), radius);
    juce::Path p;
    p.addRoundedRectangle (r, radius);
    juce::ColourGradient deep (colours::apertureHi, r.getCentreX(), r.getY(), colours::apertureLo, r.getCentreX(),
                               r.getY() + std::max (r.getWidth(), r.getHeight()) * 0.75f, true);
    g.setGradientFill (deep);
    g.fillPath (p);
    innerShadow (g, p, r, 8.0f, 0.95f * (1.0f - 0.3f * on), 0.75f);
    if (on > 0.01f)
    {
        // chosen: light at its edges (a hairline in its colour, a glow inside it)
        g.saveState();
        g.reduceClipRegion (p);
        for (int i = 6; i >= 1; --i)
        {
            const float k = static_cast<float> (i);
            g.setColour (light.withAlpha (0.24f * on * 0.32f * std::exp (-k / 2.6f)));
            g.drawRoundedRectangle (r.reduced (k * 1.6f), std::max (1.0f, radius - k * 1.6f), 3.2f);
        }
        g.setColour (light.withAlpha (0.34f * on));
        g.drawRoundedRectangle (r.reduced (0.5f), radius - 0.5f, 1.0f);
        g.restoreState();
    }
    else if (hot > 0.01f)
    {
        g.setColour (colours::sheen.withAlpha (0.07f * hot));
        g.drawRoundedRectangle (r.reduced (0.5f), radius - 0.5f, 1.0f);
    }
}

void key (juce::Graphics& g, juce::Rectangle<float> r, float radius, float lit, float hot, juce::Colour light, bool small)
{
    if (small)
        softShadow (g, r, radius, 1.5f, 1.0f, 0.55f);
    else
        softShadow (g, r, radius, 5.0f, 5.0f, 0.5f);
    juce::Path p;
    p.addRoundedRectangle (r, radius);
    juce::ColourGradient body (lit > 0.01f ? colours::keyLitHi : colours::keyHi, 0.0f, r.getY(), lit > 0.01f ? colours::keyLitLo : colours::keyLo, 0.0f,
                               r.getBottom(), false);
    body.addColour (0.46, lit > 0.01f ? colours::keyLitMid : colours::keyMid);
    g.setGradientFill (body);
    g.fillPath (p);
    g.saveState();
    g.reduceClipRegion (p);
    if (lit > 0.01f)
    {
        // lit: its light rising from inside, from below its foot
        const float rx = r.getWidth() * 0.85f, ry = r.getHeight() * 1.2f;
        const juce::Point<float> c (r.getCentreX(), r.getY() + 1.4f * r.getHeight());
        g.saveState();
        g.addTransform (juce::AffineTransform::scale (1.0f, ry / std::max (rx, 1.0f), c.x, c.y));
        juce::ColourGradient rise (light.withAlpha (0.24f * lit), c.x, c.y, light.withAlpha (0.0f), c.x + rx, c.y, true);
        rise.addColour (0.72, light.withAlpha (0.0f));
        g.setGradientFill (rise);
        g.fillEllipse (juce::Rectangle<float> (2.0f * rx, 2.0f * rx).withCentre (c));
        g.restoreState();
    }
    // its top edge catching the light; its foot
    g.setColour (colours::sheen.withAlpha (0.13f + 0.11f * hot));
    g.fillRect (r.getX() + radius * 0.6f, r.getY(), r.getWidth() - radius * 1.2f, 1.0f);
    g.setColour (colours::shade.withAlpha (0.6f));
    g.fillRect (r.getX() + radius * 0.6f, r.getBottom() - 1.0f, r.getWidth() - radius * 1.2f, 1.0f);
    g.restoreState();
    grain (g, r, radius, 0.035f);
    if (lit > 0.01f)
    {
        // a line of its light at its foot
        const float x0 = r.getX() + r.getWidth() * 0.18f, x1 = r.getRight() - r.getWidth() * 0.18f, y = r.getBottom() - 2.0f;
        juce::ColourGradient haze (light.withAlpha (0.0f), x0, 0.0f, light.withAlpha (0.0f), x1, 0.0f, false);
        haze.addColour (0.5, light.withAlpha (0.24f * lit));
        g.setGradientFill (haze);
        g.fillRect (x0, y - 3.0f, x1 - x0, 7.0f);
        juce::ColourGradient line (light.withAlpha (0.0f), x0, 0.0f, light.withAlpha (0.0f), x1, 0.0f, false);
        line.addColour (0.5, light.withAlpha (0.9f * lit));
        g.setGradientFill (line);
        g.fillRect (x0, y, x1 - x0, 1.0f);
    }
}

void grain (juce::Graphics& g, juce::Rectangle<float> r, float radius, float opacity)
{
    if (opacity <= 0.0f)
        return;
    juce::Path p;
    p.addRoundedRectangle (r, radius);
    g.setTiledImageFill (noiseTile(), 0, 0, opacity);
    g.fillPath (p);
}

void glow (juce::Graphics& g, juce::Point<float> at, juce::Colour light, float alpha, float r)
{
    if (alpha < 0.01f)
        return;
    // (a sprite a colour, its channels to 32 steps: a few dozen at most)
    struct Sprite
    {
        std::uint32_t key;
        juce::Image image;
    };
    static std::vector<Sprite> sprites;
    const std::uint32_t key = (static_cast<std::uint32_t> (light.getRed() >> 3) << 10) | (static_cast<std::uint32_t> (light.getGreen() >> 3) << 5)
                            | static_cast<std::uint32_t> (light.getBlue() >> 3);
    const juce::Image* image = nullptr;
    for (const auto& s : sprites)
        if (s.key == key)
            image = &s.image;
    if (image == nullptr)
    {
        if (sprites.size() > 200)
            sprites.clear();
        juce::Image im (juce::Image::ARGB, 32, 32, true);
        {
            juce::Graphics sg (im);
            const auto c = juce::Colour::fromRGB (static_cast<juce::uint8> ((key >> 10 & 31u) * 8u + 4u), static_cast<juce::uint8> ((key >> 5 & 31u) * 8u + 4u),
                                                  static_cast<juce::uint8> ((key & 31u) * 8u + 4u));
            juce::ColourGradient s (c, 16.0f, 16.0f, c.withAlpha (0.0f), 32.0f, 16.0f, true);
            s.addColour (0.3, c.withAlpha (0.35f));
            sg.setGradientFill (s);
            sg.fillEllipse (0.0f, 0.0f, 32.0f, 32.0f);
        }
        sprites.push_back ({ key, im });
        image = &sprites.back().image;
    }
    const float R = r * 1.6f;
    g.setOpacity (std::min (1.0f, alpha));
    g.drawImage (*image, juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (at));
    g.setOpacity (1.0f);
}

void bead (juce::Graphics& g, juce::Point<float> at, juce::Colour light, float lit, bool off, bool solo, float R)
{
    const float x = at.x, y = at.y;
    // its socket
    {
        juce::ColourGradient s (colours::shade.withAlpha (0.9f), x, y - 0.5f, colours::shade.withAlpha (0.0f), x + R * 2.1f, y - 0.5f, true);
        s.addColour (0.333, colours::shade.withAlpha (0.9f));
        s.addColour (0.8, colours::shade.withAlpha (0.45f));
        g.setGradientFill (s);
        g.fillEllipse (juce::Rectangle<float> (R * 4.2f, R * 4.2f).withCentre ({ x, y - 0.5f }));
        juce::Path rim;
        rim.addCentredArc (x, y, R * 1.55f, R * 1.55f, 0.0f, 0.2f * pi + 0.5f * pi, 0.8f * pi + 0.5f * pi, true);
        g.setColour (colours::sheen.withAlpha (0.06f));
        g.strokePath (rim, juce::PathStrokeType (0.8f));
    }
    if (! off && lit > 0.02f)
    {
        glow (g, at, light, 0.42f * lit, R * 2.1f);
        juce::ColourGradient b (mixed (light, colours::core, 0.55f).withAlpha (std::min (1.0f, 0.35f + lit)), x - R * 0.12f, y - R * 0.15f,
                                mixed (light, colours::beadDeep, 0.5f).withAlpha (std::min (1.0f, 0.5f + 0.4f * lit)), x - R * 0.12f + R * 1.15f, y - R * 0.15f, true);
        b.addColour (0.6, light.withAlpha (std::min (1.0f, 0.35f + 0.6f * lit)));
        g.setGradientFill (b);
        g.fillEllipse (juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (at));
    }
    else
    {
        juce::ColourGradient b (colours::beadHi, x - R * 0.3f, y - R * 0.35f, colours::beadLo, x - R * 0.3f + R * 1.3f, y - R * 0.35f, true);
        g.setGradientFill (b);
        g.fillEllipse (juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (at));
    }
    g.setColour (colours::sheen.withAlpha (off || lit < 0.02f ? 0.16f : 0.55f));
    g.fillEllipse (juce::Rectangle<float> (R * 0.52f, R * 0.52f).withCentre ({ x - R * 0.33f, y - R * 0.4f }));
    if (solo && ! off)
    {
        g.setColour (tungsten.withAlpha (0.85f));
        g.drawEllipse (juce::Rectangle<float> (R * 4.6f, R * 4.6f).withCentre (at), 0.8f);
    }
}

void bar (juce::Graphics& g, float x0, float x1, float y, float u, juce::Colour light, bool bipolar, float dim, float hot)
{
    const float xv = x0 + (x1 - x0) * std::clamp (u, 0.0f, 1.0f), xc = bipolar ? 0.5f * (x0 + x1) : x0;
    const float a = std::min (xc, xv), b = std::max (xc, xv);
    // its groove
    g.setColour (colours::shade.withAlpha (0.78f));
    g.fillRoundedRectangle (x0 - 5.0f, y - 3.0f, x1 - x0 + 10.0f, 6.0f, 3.0f);
    g.setColour (colours::sheen.withAlpha (0.045f));
    g.fillRect (x0 - 3.0f, y + 3.0f, x1 - x0 + 6.0f, 1.0f);
    if (b - a > 0.5f)
    {
        g.setColour (light.withAlpha (std::min (1.0f, 0.11f * (1.0f + 0.5f * hot) * dim)));
        g.fillRect (a, y - 2.0f, b - a, 4.0f);
    }
    // its beads, every 3 px
    juce::RectangleList<float> litBeads, rest;
    std::array<juce::RectangleList<float>, 3> litLevels, restLevels;
    int i = 0;
    for (float x = x0; x <= x1 + 0.01f; x += 3.0f, ++i)
    {
        const bool on = x >= a - 0.01f && x <= b + 0.01f;
        const float k = 0.6f + 0.8f * std::abs (std::sin (static_cast<float> (i) * 12.9898f + x0));
        const auto level = static_cast<std::size_t> (std::clamp (static_cast<int> ((k - 0.6f) / 0.8f * 3.0f), 0, 2));
        (on ? litLevels : restLevels)[level].addWithoutMerging ({ x - 0.6f, y - 0.6f, 1.2f, 1.2f });
    }
    for (std::size_t l = 0; l < 3; ++l)
    {
        const float k = 0.6f + 0.8f * (static_cast<float> (l) + 0.5f) / 3.0f;
        if (! litLevels[l].isEmpty())
        {
            g.setColour (light.withAlpha (std::min (1.0f, 0.82f * (1.0f + 0.25f * hot) * k * dim)));
            g.fillRectList (litLevels[l]);
        }
        if (! restLevels[l].isEmpty())
        {
            g.setColour (colours::dust.withAlpha (std::min (1.0f, 0.07f * (1.0f + hot) * k * dim)));
            g.fillRectList (restLevels[l]);
        }
    }
    if (bipolar)
    {
        g.setColour (smoke.withAlpha (0.5f * dim));
        g.fillRect (xc - 0.5f, y - 5.0f, 1.0f, 10.0f);
    }
    // its cap
    const float cx = std::round (xv), cw = 8.0f, ch = 15.0f;
    const juce::Rectangle<float> cap (cx - cw * 0.5f, y - ch * 0.5f, cw, ch);
    softShadow (g, cap, 3.0f, 2.0f, 1.5f, 0.85f);
    juce::ColourGradient body (colours::capHi, 0.0f, cap.getY(), colours::capLo, 0.0f, cap.getBottom(), false);
    body.addColour (0.5, colours::capMid);
    g.setGradientFill (body);
    g.fillRoundedRectangle (cap, 3.0f);
    g.setColour (colours::sheen.withAlpha (0.17f + 0.15f * hot));
    g.fillRect (cap.getX() + 1.5f, cap.getY(), cw - 3.0f, 1.0f);
    juce::ColourGradient line (light.withAlpha (0.0f), 0.0f, y - 5.0f, light.withAlpha (0.0f), 0.0f, y + 5.0f, false);
    line.addColour (0.5, light.withAlpha (0.95f * dim));
    g.setGradientFill (line);
    g.fillRect (cx - 0.7f, y - 5.0f, 1.4f, 10.0f);
}

void knob (juce::Graphics& g, juce::Point<float> c, float r, float u, juce::Colour light, bool bipolar, float dim, float hot)
{
    const float cx = c.x, cy = c.y;
    // its collar, cut in
    {
        juce::ColourGradient s (colours::shade.withAlpha (0.88f), cx, cy, colours::shade.withAlpha (0.0f), cx + r * 1.16f, cy, true);
        s.addColour (0.655, colours::shade.withAlpha (0.88f));
        s.addColour (0.897, colours::shade.withAlpha (0.5f));
        g.setGradientFill (s);
        g.fillEllipse (juce::Rectangle<float> (r * 2.32f, r * 2.32f).withCentre (c));
        juce::Path lip;
        lip.addCentredArc (cx, cy, r * 1.1f, r * 1.1f, 0.0f, 0.18f * pi + 0.5f * pi, 0.82f * pi + 0.5f * pi, true);
        g.setColour (colours::sheen.withAlpha (0.05f));
        g.strokePath (lip, juce::PathStrokeType (1.0f));
    }
    // its beads in the groove (the lit arc from its start, or from its middle)
    const float a0 = 0.75f * pi, sw = 1.5f * pi, av = a0 + sw * std::clamp (u, 0.0f, 1.0f), ac = bipolar ? a0 + sw * 0.5f : a0;
    const float lo = std::min (ac, av), hi = std::max (ac, av), rr = r * 0.95f;
    if (hi - lo > 0.01f)
    {
        juce::Path arc;
        arc.addCentredArc (cx, cy, rr, rr, 0.0f, lo + 0.5f * pi, hi + 0.5f * pi, true);
        g.setColour (light.withAlpha (std::min (1.0f, 0.12f * dim * (1.0f + 0.6f * hot))));
        g.strokePath (arc, juce::PathStrokeType (4.0f));
    }
    const int n = std::max (8, juce::roundToInt (sw * rr / 3.1f));
    std::array<juce::RectangleList<float>, 3> litLevels, restLevels;
    for (int i = 0; i <= n; ++i)
    {
        const float a = a0 + sw * static_cast<float> (i) / static_cast<float> (n);
        const bool on = a >= lo - 1.0e-4f && a <= hi + 1.0e-4f;
        const float k = 0.6f + 0.8f * std::abs (std::sin (static_cast<float> (i) * 12.9898f + r));
        const auto level = static_cast<std::size_t> (std::clamp (static_cast<int> ((k - 0.6f) / 0.8f * 3.0f), 0, 2));
        (on ? litLevels : restLevels)[level].addWithoutMerging ({ cx + std::cos (a) * rr - 0.75f, cy + std::sin (a) * rr - 0.75f, 1.5f, 1.5f });
    }
    for (std::size_t l = 0; l < 3; ++l)
    {
        const float k = 0.6f + 0.8f * (static_cast<float> (l) + 0.5f) / 3.0f;
        if (! litLevels[l].isEmpty())
        {
            g.setColour (light.withAlpha (std::min (1.0f, (0.62f + 0.35f * hot) * k * dim)));
            g.fillRectList (litLevels[l]);
        }
        if (! restLevels[l].isEmpty())
        {
            g.setColour (colours::dust.withAlpha (std::min (1.0f, 0.07f * k * dim * (1.0f + hot))));
            g.fillRectList (restLevels[l]);
        }
    }
    if (bipolar)
    {
        g.setColour (smoke.withAlpha (0.5f * dim));
        g.fillRect (cx - 0.5f, cy - rr - 4.0f, 1.0f, 4.0f);
    }
    // its body, cast out of the resin
    const float R = r * 0.72f;
    const auto disc = juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (c);
    for (int i = 4; i >= 1; --i)
    {
        const float k = static_cast<float> (i) / 4.0f;
        g.setColour (colours::shade.withAlpha (0.9f / 4.0f * (1.2f - 0.6f * k)));
        g.fillEllipse (disc.translated (0.0f, 3.0f * k).expanded (4.5f * k));
    }
    juce::ColourGradient body (colours::castHi, 0.0f, cy - R, colours::castLo, 0.0f, cy + R, false);
    body.addColour (0.5, colours::castMid);
    g.setGradientFill (body);
    g.fillEllipse (disc);
    {
        juce::Path rim;
        rim.addCentredArc (cx, cy, R - 0.6f, R - 0.6f, 0.0f, 1.12f * pi + 0.5f * pi, 1.88f * pi + 0.5f * pi, true);
        juce::ColourGradient rg (colours::sheen.withAlpha (0.0f), cx - R, 0.0f, colours::sheen.withAlpha (0.0f), cx + R, 0.0f, false);
        rg.addColour (0.5, colours::sheen.withAlpha (0.17f + 0.12f * hot));
        g.setGradientFill (rg);
        g.strokePath (rim, juce::PathStrokeType (1.0f));
    }
    {
        const juce::Point<float> h (cx - R * 0.35f, cy - R * 0.45f);
        g.setGradientFill (juce::ColourGradient (colours::sheen.withAlpha (0.055f), h.x, h.y, colours::sheen.withAlpha (0.0f), h.x + R * 0.75f, h.y, true));
        g.fillEllipse (disc);
    }
    {
        const juce::Point<float> p1 (cx + std::cos (av) * R * 0.3f, cy + std::sin (av) * R * 0.3f), p2 (cx + std::cos (av) * R * 0.86f, cy + std::sin (av) * R * 0.86f);
        g.setGradientFill (juce::ColourGradient (light.withAlpha (0.0f), p1, mixed (light, colours::core, 0.35f).withAlpha (0.95f * dim), p2, false));
        g.drawLine ({ p1, p2 }, 1.6f);
    }
    glow (g, { cx + std::cos (av) * rr, cy + std::sin (av) * rr }, light, 0.9f * dim, 2.6f);
}

void etchV (juce::Graphics& g, float x, float y0, float y1)
{
    g.setColour (colours::shade.withAlpha (0.85f));
    g.fillRect (x, y0, 1.0f, y1 - y0);
    g.setColour (colours::sheen.withAlpha (0.05f));
    g.fillRect (x + 1.0f, y0, 1.0f, y1 - y0);
}

void section (juce::Graphics& g, juce::Rectangle<float> row, const juce::String& label, const juce::String& right)
{
    const auto f = font (type::head, 2.0f);
    const juce::String l = label.toUpperCase(), rt = right;  // (2026-11-14: the type's sizes, Ui.h)
    const float lw = widthOf (f, l);
    const auto fr = font (type::least, 0.0f);
    const float rw = rt.isEmpty() ? 0.0f : widthOf (fr, rt);
    drawCaps (g, l, row.withWidth (lw + 4.0f), type::head, 2.0f, sect);
    if (rt.isNotEmpty())
        drawCaps (g, rt, row.withTrimmedLeft (row.getWidth() - rw - 2.0f), type::least, 0.0f, ash, juce::Justification::centredRight);
    const float x0 = row.getX() + lw + 12.0f, x1 = row.getRight() - (rt.isEmpty() ? 0.0f : rw + 12.0f), y = std::round (row.getCentreY());
    if (x1 > x0)
    {
        g.setColour (colours::shade.withAlpha (0.85f));
        g.fillRect (x0, y - 1.0f, x1 - x0, 1.0f);
        g.setColour (colours::sheen.withAlpha (0.05f));
        g.fillRect (x0, y, x1 - x0, 1.0f);
    }
}

juce::String pct (float v, bool signedToo)
{
    const int n = juce::roundToInt (v * 100.0f);
    if (n == 0)
        return "0 %";
    return juce::String (n < 0 ? juce::CharPointer_UTF8 ("\xe2\x88\x92") : signedToo ? juce::CharPointer_UTF8 ("+") : juce::CharPointer_UTF8 (""))
         + juce::String (std::abs (n)) + " %";
}

juce::String panText (float v)
{
    if (std::abs (v) < 0.005f)
        return "Centre";
    return (v < 0.0f ? "L " : "R ") + juce::String (juce::roundToInt (std::abs (v) * 100.0f)) + " %";
}
} // namespace mat

namespace
{
// A held value's words: its macro's number before them; its tag in what a widget shows.
int holderOf (const Value& v)
{
    return v.heldBy ? v.heldBy() : -1;
}
juce::String wordsOf (const Value& v, float u)
{
    const int m = holderOf (v);
    return (m >= 0 ? "M" + juce::String (m + 1) + "  " : juce::String()) + (v.text ? v.text (u) : juce::String());
}
juce::String heldTag (const Value& v)
{
    const int m = holderOf (v);
    return m >= 0 ? " M" + juce::String (m + 1) : juce::String();
}
} // namespace

Value valueOf (juce::RangedAudioParameter& p, std::function<juce::String (float)> words)
{
    Value v;
    auto* param = &p;
    if (auto* named = dynamic_cast<juce::AudioProcessorParameterWithID*> (param))
        v.id = named->paramID;
    v.get = [param] { return param->getValue(); };
    v.set = [param] (float x) { param->setValueNotifyingHost (std::clamp (x, 0.0f, 1.0f)); };
    v.begin = [param] { param->beginChangeGesture(); };
    v.end = [param] { param->endChangeGesture(); };
    v.fallback = p.getDefaultValue();
    const auto range = p.getNormalisableRange();
    v.bipolar = range.start < 0.0f && std::abs (range.start + range.end) < 1.0e-3f;
    if (words)
        v.text = [param, words] (float x) { return words (param->convertFrom0to1 (x)); };
    else
        v.text = [param] (float x) { return param->getText (x, 32) + (param->getLabel().isNotEmpty() ? " " + param->getLabel() : juce::String()); };
    return v;
}

void setOnce (juce::RangedAudioParameter& p, float real)
{
    const float to = p.convertTo0to1 (real);
    if (std::abs (p.getValue() - to) < 1.0e-6f)
        return;
    p.beginChangeGesture();
    p.setValueNotifyingHost (to);
    p.endChangeGesture();
}

void Widget::sync (double, bool, bool states)
{
    const float target = (isMouseOverOrDragging() || dragging) && isEnabled() ? 1.0f : 0.0f;
    if (std::abs (target - hot) > 0.01f)
    {
        hot += (target - hot) * 0.35f;
        if (std::abs (target - hot) < 0.02f)
            hot = target;
        repaint();
    }
    if (! states && ! dragging)
        return;
    const auto s = state() + (isLive() ? "1" : "0");
    if (s != shown)
    {
        shown = s;
        repaint();
    }
}

// ---------------------------------------------------------------------------------------------- the knob
KnobWidget::KnobWidget (Value v, juce::Point<float> centre, float radius, const juce::String& name_, std::function<juce::String()> sub_, float subWidth)
    : value (std::move (v)), c (centre), r (radius), subW (subWidth), name (name_), sub (std::move (sub_))
{
    const float half = std::max ({ r + 10.0f, 72.0f, subW * 0.5f + 2.0f });
    setBounds (juce::Rectangle<float> (c.x - half, c.y - r - 10.0f, 2.0f * half, 2.0f * r + 10.0f + (sub ? 96.0f : 50.0f)).getSmallestIntegerContainer());
    setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
}

KnobWidget::~KnobWidget()
{
    if (dragging && value.end)
        value.end();
}

juce::String KnobWidget::state() const
{
    return juce::String (value.get(), 5) + (sub ? sub() : juce::String()) + light().toString() + heldTag (value);
}

bool KnobWidget::hitTest (int x, int y)
{
    const auto p = juce::Point<float> (static_cast<float> (x), static_cast<float> (y)) + getPosition().toFloat();
    return p.getDistanceFrom (c) <= r + 6.0f;
}

void KnobWidget::paint (juce::Graphics& g)
{
    g.addTransform (juce::AffineTransform::translation (-getPosition().toFloat()));
    const float u = value.get();
    mat::knob (g, c, r, u, light(), value.bipolar, holderOf (value) >= 0 ? 0.34f : dim(), hot);
    const float a = isLive() ? 1.0f : 0.4f;
    g.setFont (uiFont (type::name));
    g.setColour (mat::smoke.withMultipliedAlpha (a));
    g.drawText (name, juce::Rectangle<float> (c.x - 80.0f, c.y + r + 8.0f, 160.0f, 14.0f), juce::Justification::centred, false);
    g.setFont (uiFont (type::value));
    g.setColour (mat::paper.withMultipliedAlpha (a));
    g.drawText (wordsOf (value, u), juce::Rectangle<float> (c.x - 80.0f, c.y + r + 24.0f, 160.0f, 17.0f), juce::Justification::centred, false);
    if (sub)
    {
        juce::AttributedString as;
        as.setJustification (juce::Justification::centredTop);
        as.setWordWrap (juce::AttributedString::byWord);
        as.setLineSpacing (2.0f);
        as.append (sub(), uiFont (type::least), mat::ash.withMultipliedAlpha (a));
        as.draw (g, juce::Rectangle<float> (c.x - subW * 0.5f, c.y + r + 45.0f, subW, 48.0f));
    }
}

void KnobWidget::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown())
        return;
    if (onTouch)
        onTouch();
    dragging = true;
    from = value.get();
    startY = e.position.y;
    if (value.begin)
        value.begin();
}

void KnobWidget::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging)
        return;
    float v = from + (startY - e.position.y) / 170.0f * (e.mods.isShiftDown() ? 0.2f : 1.0f);
    v = std::clamp (v, 0.0f, 1.0f);
    if (value.bipolar && std::abs (v - 0.5f) < 0.012f)
        v = 0.5f;
    value.set (v);
    repaint();
}

void KnobWidget::mouseUp (const juce::MouseEvent&)
{
    if (! dragging)
        return;
    dragging = false;
    if (value.end)
        value.end();
}

void KnobWidget::mouseDoubleClick (const juce::MouseEvent&)
{
    if (value.begin)
        value.begin();
    value.set (value.fallback);
    if (value.end)
        value.end();
}

void KnobWidget::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const float step = (w.deltaY != 0.0f ? w.deltaY : w.deltaX) * (e.mods.isShiftDown() ? 0.01f : 0.05f) * (w.isReversed ? -1.0f : 1.0f);
    if (std::abs (step) < 1.0e-6f)
        return;
    if (onTouch)
        onTouch();
    if (value.begin)
        value.begin();
    value.set (std::clamp (value.get() + step, 0.0f, 1.0f));
    if (value.end)
        value.end();
}

// ---------------------------------------------------------------------------------------------- the bar
BarWidget::BarWidget (Value v, float x, float y, float width, const juce::String& name_, std::function<juce::String()> sub_)
    : value (std::move (v)), x0 (x), y0 (y), w (width), name (name_), sub (std::move (sub_))
{
    setBounds (juce::Rectangle<float> (x - 8.0f, y - (name.isEmpty() ? 26.0f : 28.0f), w + 16.0f, (name.isEmpty() ? 26.0f : 28.0f) + (sub ? 30.0f : 12.0f))
                   .getSmallestIntegerContainer());
    setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
}

void BarWidget::asRow (float nameWidth, float noteWidth)
{
    rowName = std::max (1.0f, nameWidth);
    rowNote = noteWidth;
    valueBeside = true;
    setBounds (juce::Rectangle<float> (x0 - rowName - 2.0f, y0 - 13.0f, rowName + w + 76.0f + rowNote, 26.0f).getSmallestIntegerContainer());
}

BarWidget::~BarWidget()
{
    if (dragging && value.end)
        value.end();
}

juce::String BarWidget::state() const
{
    return juce::String (value.get(), 5) + (sub ? sub() : juce::String()) + light().toString() + heldTag (value);
}

bool BarWidget::hitTest (int x, int y)
{
    if (readOnly)
        return false;
    const auto p = juce::Point<float> (static_cast<float> (x), static_cast<float> (y)) + getPosition().toFloat();
    return juce::Rectangle<float> (x0 - 6.0f, y0 - 12.0f, w + 12.0f, 24.0f).contains (p);
}

void BarWidget::paint (juce::Graphics& g)
{
    g.addTransform (juce::AffineTransform::translation (-getPosition().toFloat()));
    const float u = value.get();
    const float a = isLive() ? 1.0f : 0.4f;
    mat::bar (g, x0, x0 + w, y0, u, light(), value.bipolar, isLive() && holderOf (value) < 0 ? 1.0f : 0.3f, readOnly ? 0.0f : hot);
    if (rowName > 0.0f)
    {
        // In a row: its name before the groove, its value after it, its line after that.
        g.setFont (uiFont (type::name));
        g.setColour (mat::smoke.withMultipliedAlpha (a));
        g.drawText (name, juce::Rectangle<float> (x0 - rowName, y0 - 8.0f, rowName - 8.0f, 16.0f), juce::Justification::centredLeft, false);
        g.setFont (uiFont (type::value));
        g.setColour (mat::paper.withMultipliedAlpha (a));
        g.drawText (wordsOf (value, u), juce::Rectangle<float> (x0 + w + 8.0f, y0 - 8.0f, 58.0f, 16.0f), juce::Justification::centredRight, false);
        if (sub && rowNote > 0.0f)
        {
            g.setFont (uiFont (type::least));
            g.setColour (mat::ash.withMultipliedAlpha (a));
            g.drawText (sub(), juce::Rectangle<float> (x0 + w + 74.0f, y0 - 7.0f, rowNote, 14.0f), juce::Justification::centredLeft, true);
        }
        return;
    }
    if (name.isNotEmpty())
    {
        g.setFont (uiFont (type::name));
        g.setColour (mat::smoke.withMultipliedAlpha (a));
        g.drawText (name, juce::Rectangle<float> (x0, y0 - 27.0f, w * 0.6f, 14.0f), juce::Justification::centredLeft, false);
    }
    g.setFont (uiFont (type::value));
    g.setColour (mat::paper.withMultipliedAlpha (a));
    if (valueBeside)
        g.drawText (wordsOf (value, u), juce::Rectangle<float> (x0 + w + 14.0f, y0 - 8.0f, 56.0f, 16.0f), juce::Justification::centredRight,
                    false);
    else
        g.drawText (wordsOf (value, u), juce::Rectangle<float> (x0 + w - 140.0f, y0 - 28.0f, 140.0f, 16.0f), juce::Justification::centredRight,
                    false);
    if (sub)
    {
        g.setFont (uiFont (type::least));
        g.setColour (mat::ash.withMultipliedAlpha (a));
        g.drawText (sub(), juce::Rectangle<float> (x0, y0 + 9.0f, w + 6.0f, 14.0f), juce::Justification::centredLeft, true);
    }
}

void BarWidget::mouseDown (const juce::MouseEvent& e)
{
    if (readOnly || ! e.mods.isLeftButtonDown())
        return;
    if (onTouch)
        onTouch();
    dragging = true;
    from = value.get();
    startX = e.position.x;
    if (value.begin)
        value.begin();
}

void BarWidget::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging)
        return;
    float v = std::clamp (from + (e.position.x - startX) / std::max (1.0f, w) * (e.mods.isShiftDown() ? 0.2f : 1.0f), 0.0f, 1.0f);
    if (value.bipolar && std::abs (v - 0.5f) < 0.012f)
        v = 0.5f;
    value.set (v);
    repaint();
}

void BarWidget::mouseUp (const juce::MouseEvent&)
{
    if (! dragging)
        return;
    dragging = false;
    if (value.end)
        value.end();
}

void BarWidget::mouseDoubleClick (const juce::MouseEvent&)
{
    if (readOnly)
        return;
    if (value.begin)
        value.begin();
    value.set (value.fallback);
    if (value.end)
        value.end();
}

// ---------------------------------------------------------------------------------------------- choices
SegWidget::SegWidget (juce::Point<float> at, std::vector<Item> items_, std::function<int()> get_, std::function<void (int)> set_, bool vertical, float width,
                      bool wrap)
    : items (std::move (items_)), get (std::move (get_)), set (std::move (set_))
{
    const auto f = uiFont (type::value);
    constexpr float h = 23.0f, gap = 2.0f, pad = 3.0f;
    // (2026-11-09) In a row with a width given: spread across it exactly (each label the same room
    // round it), so it never runs past what it sits in.
    float room = 22.0f;
    if (! vertical && ! wrap && width > 0.0f && ! items.empty())
    {
        float labels = 0.0f;
        for (const auto& item : items)
            labels += mat::widthOf (f, item.label);
        const float n = static_cast<float> (items.size());
        room = std::max (8.0f, (width - labels - gap * (n - 1.0f)) / n);
    }
    float x = 0.0f, y = 0.0f, right = 0.0f;
    for (const auto& item : items)
    {
        const float iw = vertical ? width : mat::widthOf (f, item.label) + room;
        if (! vertical && wrap && width > 0.0f && x > 0.0f && x + iw > width)
        {
            x = 0.0f;
            y += h + gap;
        }
        areas.push_back ({ pad + x, pad + y, iw, h });
        right = std::max (right, x + iw);
        if (vertical)
            y += h + gap;
        else
            x += iw + gap;
    }
    const float bottom = vertical ? y - gap : y + h;
    const float inner = wrap && width > 0.0f ? std::max (width, right) : right;
    setBounds (juce::Rectangle<float> (at.x - pad, at.y - pad, inner + 2.0f * pad, bottom + 2.0f * pad + 1.0f).getSmallestIntegerContainer());
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

juce::String SegWidget::state() const
{
    return juce::String (get ? get() : -1) + "/" + juce::String (over) + light().toString();
}

int SegWidget::itemAt (juce::Point<float> p) const
{
    for (std::size_t i = 0; i < areas.size(); ++i)
        if (areas[i].contains (p))
            return static_cast<int> (i);
    return -1;
}

juce::String SegWidget::getTooltip()
{
    const int i = itemAt (getMouseXYRelative().toFloat());
    return i >= 0 && items[static_cast<std::size_t> (i)].tip.isNotEmpty() ? items[static_cast<std::size_t> (i)].tip : SettableTooltipClient::getTooltip();
}

void SegWidget::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().withTrimmedBottom (1.0f);
    const bool live_ = isLive();
    if (! live_)
        g.beginTransparencyLayer (0.4f);
    mat::well (g, bounds, 10.0f);
    const int chosen = get ? get() : -1;
    const auto f = uiFont (type::value);
    g.setFont (f);
    for (std::size_t i = 0; i < areas.size(); ++i)
    {
        const bool on = static_cast<int> (i) == chosen;
        if (on && live_)
            mat::key (g, areas[i], 7.0f, 1.0f, 0.0f, light(), true);
        g.setColour (on ? mat::paper : static_cast<int> (i) == over ? mat::smoke : mat::ash);
        g.drawText (items[i].label, areas[i].translated (0.0f, 0.5f), juce::Justification::centred, false);
    }
    if (! live_)
        g.endTransparencyLayer();
}

void SegWidget::mouseMove (const juce::MouseEvent& e)
{
    const int i = itemAt (e.position);
    if (i != over)
    {
        over = i;
        repaint();
    }
}

void SegWidget::mouseExit (const juce::MouseEvent&)
{
    if (over >= 0)
    {
        over = -1;
        repaint();
    }
}

void SegWidget::mouseUp (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown() && ! e.mouseWasClicked())
        return;
    const int i = itemAt (e.position);
    juce::Component::SafePointer<SegWidget> self (this);
    if (i >= 0 && set)
        set (i);
    if (self != nullptr)
        repaint();
}

// ---------------------------------------------------------------------------------------------- a switch
PowerWidget::PowerWidget (juce::Point<float> centre, std::function<bool()> get_, std::function<void (bool)> set_, bool big_)
    : get (std::move (get_)), set (std::move (set_)), big (big_)
{
    setBounds (juce::Rectangle<float> (24.0f, 24.0f).withCentre (centre).getSmallestIntegerContainer());
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTooltip ("On / off");
}

juce::String PowerWidget::state() const
{
    return juce::String (get && get() ? 1 : 0) + light().toString();
}

void PowerWidget::paint (juce::Graphics& g)
{
    const bool on = get && get();
    mat::bead (g, getLocalBounds().toFloat().getCentre(), light(), on ? 1.0f : 0.0f, ! on, false, big ? 4.4f : 3.4f);
}

void PowerWidget::switchTo (bool on)
{
    if (set && (get && get()) != on)
        set (on);
}

void PowerWidget::mouseDown (const juce::MouseEvent& e)
{
    stroking = false;  // (a stroke whose release never came: not carried into this press)
    if (! set || e.mods.isRightButtonDown() || e.mods.isMiddleButtonDown())
        return;  // (the left button's only)
    juce::Component::SafePointer<PowerWidget> self (this);
    const bool target = ! (get && get());
    const auto at = e.position + getPosition().toFloat();
    set (target);
    if (self == nullptr)
        return;
    stroking = true;
    strokeTarget = target;
    strokeLast = at;
    repaint();
}

void PowerWidget::mouseDrag (const juce::MouseEvent& e)
{
    auto* parent = getParentComponent();
    if (! stroking || parent == nullptr)
        return;
    // (every switch of its group the pointer passed since the last event: a fast stroke skips none)
    const auto from = strokeLast, to = e.position + getPosition().toFloat();
    strokeLast = to;
    const int steps = std::clamp (juce::roundToInt (from.getDistanceFrom (to) / 4.0f), 1, 400);
    std::vector<juce::Component::SafePointer<PowerWidget>> passed;
    for (auto* c : parent->getChildren())
    {
        auto* other = dynamic_cast<PowerWidget*> (c);
        if (other == nullptr || other == this || other->strokeGroup != strokeGroup || ! other->isVisible() || ! other->isEnabled())
            continue;
        const auto area = other->getBounds().toFloat();
        for (int i = 1; i <= steps; ++i)
            if (area.contains (from + (to - from) * (static_cast<float> (i) / static_cast<float> (steps))))
            {
                passed.emplace_back (other);
                break;
            }
    }
    const bool target = strokeTarget;
    for (auto& other : passed)
        if (other != nullptr)
        {
            other->switchTo (target);
            if (other != nullptr)
                other->repaint();
        }
}

void PowerWidget::mouseUp (const juce::MouseEvent& e)
{
    juce::Component::SafePointer<PowerWidget> self (this);
    if (stroking)
        stroking = false;  // (switched when pressed)
    else if (e.mouseWasClicked() && set)
        set (! (get && get()));
    if (self != nullptr)
        repaint();
}

// ---------------------------------------------------------------------------------------------- a key
KeyWidget::KeyWidget (juce::Rectangle<float> r, float radius_, std::function<juce::String()> words_, std::function<void()> click_)
    : radius (radius_), words (std::move (words_)), click (std::move (click_))
{
    setBounds (r.getSmallestIntegerContainer());
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setPaintingIsUnclipped (true);  // (its shadow below it)
}

juce::String KeyWidget::state() const
{
    return (words ? words() : juce::String()) + (isOn && isOn() ? "1" : "0") + (isDisabled && isDisabled() ? "d" : "") + (line ? line() : juce::String())
         + light().toString();
}

void KeyWidget::sync (double now, bool animate, bool states)
{
    Widget::sync (now, animate, states);
    if (animate && picture && isShowing() && ((moves && moves()) || hot > 0.01f))
        repaint();
}

void KeyWidget::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    const bool on = isOn && isOn(), off = isDisabled && isDisabled();
    if (! bare || on || hot > 0.01f)
    {
        const float a = off ? 0.45f : bare && ! on ? 0.5f * hot : 1.0f;
        if (a < 0.999f)
            g.beginTransparencyLayer (a);
        mat::key (g, r, radius, on ? 1.0f : 0.0f, off ? 0.0f : hot, light(), bare);
        if (a < 0.999f)
            g.endTransparencyLayer();
    }
    if (overlay)
    {
        overlay (g, r, on, hot > 0.5f);
        return;
    }
    const bool lit = on || (! off && hot > 0.5f);
    if (picture)
    {
        const auto window = juce::Rectangle<float> (r.getX() + 6.0f, r.getY() + 6.0f, 62.0f, r.getHeight() - 12.0f);
        mat::aperture (g, window, 0.0f, 0.0f, light());
        g.saveState();
        g.reduceClipRegion (window.toNearestInt());
        picture (g, window, on ? 1.0f : 0.55f + 0.3f * hot, on);
        g.restoreState();
        g.setFont (uiFont (type::name));
        g.setColour (lit ? mat::paper : mat::smoke);
        g.drawText (words ? words() : juce::String(), r.withTrimmedLeft (78.0f), juce::Justification::centredLeft, false);
        return;
    }
    if (line)
    {
        const bool tall = r.getHeight() > 36.0f;
        g.setFont (uiFont (type::name));
        g.setColour (lit ? mat::paper : mat::smoke);
        g.drawText (words ? words() : juce::String(), juce::Rectangle<float> (14.0f, tall ? 7.0f : 3.0f, r.getWidth() - 20.0f, 14.0f),
                    juce::Justification::centredLeft, false);
        g.setFont (uiFont (type::least));
        g.setColour (mat::ash);
        g.drawText (line(), juce::Rectangle<float> (14.0f, tall ? 22.0f : 17.0f, r.getWidth() - 20.0f, 13.0f), juce::Justification::centredLeft, true);
        return;
    }
    g.setFont (uiFont (type::value));
    g.setColour (off ? colours::off : on ? (soloStyle ? mat::tungsten : mat::paper) : hot > 0.5f ? mat::paper : mat::smoke);
    g.drawText (words ? words() : juce::String(), r, juce::Justification::centred, false);
}

void KeyWidget::mouseUp (const juce::MouseEvent& e)
{
    if (! e.mouseWasClicked() || (isDisabled && isDisabled()))
        return;
    juce::Component::SafePointer<KeyWidget> self (this);
    if (click)
        click();
    if (self != nullptr)
        repaint();
}

// ---------------------------------------------------------------------------------------------- an aperture
ApertureWidget::ApertureWidget (juce::Rectangle<float> r, std::function<void (juce::Graphics&, juce::Rectangle<float>, float, bool, bool)> picture_,
                                std::function<bool()> isOn_, std::function<void()> click_)
    : picture (std::move (picture_)), isOn (std::move (isOn_)), click (std::move (click_))
{
    setBounds (r.withHeight (r.getHeight() + 1.0f).getSmallestIntegerContainer());
    if (click)
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    else
        setInterceptsMouseClicks (false, false);
}

juce::String ApertureWidget::state() const
{
    return juce::String (isOn && isOn() ? "1" : "0") + (name ? name() : juce::String()) + light().toString();
}

void ApertureWidget::sync (double now, bool animate, bool states)
{
    Widget::sync (now, animate, states);
    if (animate && picture && isShowing() && ((moves && moves()) || hot > 0.01f))
        repaint();
}

void ApertureWidget::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat().withTrimmedBottom (1.0f);
    const bool on = isOn && isOn();
    mat::aperture (g, r, on ? 1.0f : 0.0f, click ? hot : 0.0f, light());
    if (picture)
    {
        g.saveState();
        juce::Path p;
        p.addRoundedRectangle (r, 9.0f);
        g.reduceClipRegion (p);
        picture (g, r, 1.0f, on, hot > 0.5f);
        g.restoreState();
    }
    if (name)
    {
        g.setFont (uiFont (type::least));
        g.setColour (on ? mat::paper : mat::ash);
        g.drawText (name(), juce::Rectangle<float> (0.0f, r.getBottom() - 19.0f, r.getWidth(), 14.0f), juce::Justification::centred, false);
    }
}

void ApertureWidget::mouseUp (const juce::MouseEvent& e)
{
    juce::Component::SafePointer<ApertureWidget> self (this);
    if (e.mouseWasClicked() && click)
        click();
    if (self != nullptr)
        repaint();
}

// ---------------------------------------------------------------------------------------------- a hand
HitWidget::HitWidget (juce::Rectangle<float> r, std::function<void()> click_) : click (std::move (click_))
{
    setBounds (r.getSmallestIntegerContainer());
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void HitWidget::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasClicked() && click)
        click();
}

// ---------------------------------------------------------------------------------------------- words
void drawWords (juce::Graphics& g, const Words& w)
{
    const juce::String text = w.text ? w.text() : juce::String();
    if (text.isEmpty())
        return;
    const float alpha = w.live && ! w.live() ? 0.4f : 1.0f;
    const juce::Colour base = (w.tint ? w.tint() : w.colour).withMultipliedAlpha (alpha);
    if (! w.wrap && ! text.contains ("**"))
    {
        g.setFont (w.font);
        g.setColour (base);
        g.drawText (text, w.area, w.just, true);
        return;
    }
    juce::AttributedString as;
    as.setJustification (w.just);
    as.setWordWrap (w.wrap ? juce::AttributedString::byWord : juce::AttributedString::none);
    as.setLineSpacing (w.lineSpacing);
    // ("**bold**": every other part of the text split at "**" in paper)
    int index = 0, from = 0;
    while (from <= text.length())
    {
        const int at = text.indexOf (from, "**");
        const juce::String piece = text.substring (from, at < 0 ? text.length() : at);
        if (piece.isNotEmpty())
            as.append (piece, w.font, (index % 2 == 1 ? mat::paper.withMultipliedAlpha (alpha) : base));
        if (at < 0)
            break;
        from = at + 2;
        ++index;
    }
    as.draw (g, w.area);
}

} // namespace gssui
