#include "plugin/Ui.h"
#include "plugin/Layout.h"
#include "plugin/VisualModel.h"

#include "core/engine/TimeBands.h"

#include <BinaryData.h>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace gssui
{

juce::Colour colours::layer (int k, int layers)
{
    if (theme().isLight)
    {
        // The light look: the layers in ink, warm black (ochre) to cool black (indigo).
        static constexpr juce::uint32 ink[] { 0xff5a2e12, 0xff5e4322, 0xff4a4334, 0xff33363b, 0xff27395c, 0xff1b2e5e };
        const float at = gssvis::layerLight (k, std::max (1, layers)) * 5.0f;
        const int i = std::clamp (static_cast<int> (at), 0, 4);
        return juce::Colour (ink[i]).interpolatedWith (juce::Colour (ink[i + 1]), std::clamp (at - static_cast<float> (i), 0.0f, 1.0f));
    }
    const auto c = gssvis::lightAt (gssvis::layerLight (k, std::max (1, layers)));
    return juce::Colour::fromFloatRGBA (c.r, c.g, c.b, 1.0f);
}

bool bipolar (const juce::Slider& s) noexcept
{
    const double lo = s.getMinimum(), hi = s.getMaximum();
    return lo < 0.0 && hi > 0.0 && std::abs (lo + hi) <= 1.0e-6 * (hi - lo);
}

KnobRing knobRing (juce::Rectangle<float> rotaryArea) noexcept
{
    return { rotaryArea.getCentre(), std::max (4.0f, std::min (rotaryArea.getWidth(), rotaryArea.getHeight()) * 0.5f - 6.0f) };
}

namespace
{
constexpr float ringStart = 3.14159265f * 0.75f, ringEnd = 3.14159265f * 2.25f;
constexpr float softwareGlint = 0.25f;  // (the software look: a still light, no band moving over the controls)

// The ring's beads as the software draws them: lit ones in the light, the rest a faint white.
void paintBeads (juce::Graphics& g, const std::vector<gssvis::ControlBead>& beads, juce::Colour light, float alpha, bool hot)
{
    const float amp = 0.5f + 0.65f * 2.2f;
    for (const auto& b : beads)
    {
        const float v = (b.lit ? (0.5f + 1.4f * softwareGlint) * (hot ? 1.3f : 1.0f) : 0.13f * (0.12f + amp * softwareGlint)) * b.factor;
        g.setColour ((b.lit ? light : colours::dust).withAlpha (std::clamp (v * alpha, 0.0f, 1.0f)));
        g.fillRect (b.x - 0.6f, b.y - 0.6f, 1.2f, 1.2f);
    }
}
} // namespace

namespace
{
// A control a macro holds (2026-11-14, docs/art/macro_link.html): where the knob stood, a well with
// its macro's number; its range lit along the ring, a bright bead where the macro has it now.
void paintHeldKnob (juce::Graphics& g, juce::Rectangle<float> area, const juce::Slider& slider)
{
    const auto ring = knobRing (area);
    const auto c = ring.centre;
    const float r = ring.radius, body = r + 5.0f;
    const auto& held = slider.getProperties();
    const float from = static_cast<float> (static_cast<double> (held["gssFrom"])), to = static_cast<float> (static_cast<double> (held["gssTo"]));
    const float at = static_cast<float> (static_cast<double> (held["gssHeldAt"])), lo = std::min (from, to), hi = std::max (from, to);
    g.setGradientFill (juce::ColourGradient (colours::wellHi, c.x, c.y - body, colours::wellLo, c.x, c.y + body, false));
    g.fillEllipse (c.x - body, c.y - body, 2.0f * body, 2.0f * body);
    g.setGradientFill (juce::ColourGradient (colours::shade.withAlpha (0.55f), c.x, c.y - body, colours::sheen.withAlpha (0.07f), c.x, c.y + body, false));
    g.drawEllipse (c.x - body + 0.5f, c.y - body + 0.5f, 2.0f * body - 1.0f, 2.0f * body - 1.0f, 1.0f);
    const auto light = slider.findColour (juce::Slider::rotarySliderFillColourId);
    const int n = std::max (14, juce::roundToInt (r * 1.5f));
    const auto beadAt = [&] (float u) { const float a = ringStart + (ringEnd - ringStart) * u; return juce::Point<float> (c.x + std::cos (a) * r, c.y + std::sin (a) * r); };
    for (int i = 0; i < n; ++i)
    {
        const float u = static_cast<float> (i) / static_cast<float> (n - 1);
        const bool in = u >= lo - 1.0e-3f && u <= hi + 1.0e-3f;
        const auto p = beadAt (u);
        g.setColour (in ? light.withAlpha (0.6f) : colours::dust.withAlpha (0.16f));
        g.fillRect (p.x - 0.7f, p.y - 0.7f, 1.4f, 1.4f);
    }
    const auto now = beadAt (std::clamp (at, 0.0f, 1.0f));
    g.setGradientFill (juce::ColourGradient (light.withAlpha (0.4f), now.x, now.y, light.withAlpha (0.0f), now.x + 6.0f, now.y, true));
    g.fillEllipse (now.x - 6.0f, now.y - 6.0f, 12.0f, 12.0f);
    g.setColour (light);
    g.fillEllipse (now.x - 2.2f, now.y - 2.2f, 4.4f, 4.4f);
    g.setColour (light);
    g.setFont (uiFont (r > 22.0f ? type::name : type::least, true));
    g.drawText ("M" + juce::String (static_cast<int> (held["gssMacro"])), juce::Rectangle<float> (c.x - body, c.y - 8.0f, 2.0f * body, 16.0f), juce::Justification::centred, false);
}

// A held line of beads: no thumb; its range lit, a bead where the macro has it now.
void paintHeldLine (juce::Graphics& g, float x, float cy, float width, const juce::Slider& slider)
{
    const auto& held = slider.getProperties();
    const float from = static_cast<float> (static_cast<double> (held["gssFrom"])), to = static_cast<float> (static_cast<double> (held["gssTo"]));
    const float at = static_cast<float> (static_cast<double> (held["gssHeldAt"])), lo = std::min (from, to), hi = std::max (from, to);
    const auto light = slider.findColour (juce::Slider::thumbColourId);
    for (float px = 0.0f; px <= width; px += 3.0f)
    {
        const float u = px / std::max (1.0f, width);
        g.setColour (u >= lo - 1.0e-3f && u <= hi + 1.0e-3f ? light.withAlpha (0.6f) : colours::dust.withAlpha (0.16f));
        g.fillRect (x + px - 0.6f, cy - 0.6f, 1.2f, 1.2f);
    }
    const float nx = x + std::clamp (at, 0.0f, 1.0f) * width;
    g.setGradientFill (juce::ColourGradient (light.withAlpha (0.4f), nx, cy, light.withAlpha (0.0f), nx + 6.0f, cy, true));
    g.fillEllipse (nx - 6.0f, cy - 6.0f, 12.0f, 12.0f);
    g.setColour (light);
    g.fillEllipse (nx - 2.2f, cy - 2.2f, 4.4f, 4.4f);
}
} // namespace

LookAndFeel::LookAndFeel()
{
    applyTheme();
}

void LookAndFeel::applyTheme()
{
    setColour (juce::ResizableWindow::backgroundColourId, colours::background);
    setColour (juce::Label::textColourId, colours::text);
    setColour (juce::Slider::textBoxTextColourId, colours::text);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxHighlightColourId, colours::accent.withAlpha (0.25f));
    setColour (juce::Slider::rotarySliderFillColourId, colours::accent);
    setColour (juce::Slider::rotarySliderOutlineColourId, colours::panelEdge);
    setColour (juce::ComboBox::backgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
    setColour (juce::ComboBox::textColourId, colours::text);
    setColour (juce::ComboBox::arrowColourId, colours::ash);
    setColour (juce::PopupMenu::backgroundColourId, juce::Colours::transparentBlack);  // (the tray is drawn: drawPopupMenuBackground)
    setColour (juce::PopupMenu::textColourId, colours::text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, colours::menuHighlight);
    setColour (juce::PopupMenu::highlightedTextColourId, colours::menuLit);
    setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    setColour (juce::TextButton::textColourOffId, colours::dim);
    setColour (juce::TextButton::textColourOnId, colours::text);
    setColour (juce::ToggleButton::textColourId, colours::text);
    setColour (juce::TooltipWindow::backgroundColourId, colours::menu);
    setColour (juce::TooltipWindow::textColourId, colours::text);
    setColour (juce::TooltipWindow::outlineColourId, colours::panelEdge);
    setColour (juce::TextEditor::backgroundColourId, colours::menu);
    setColour (juce::TextEditor::textColourId, colours::text);
    setColour (juce::TextEditor::outlineColourId, colours::panelEdge);
}

namespace
{
std::atomic<float> smallestAsked { 1000.0f };
} // namespace

float smallestTypeAsked (bool reset) noexcept
{
    return reset ? smallestAsked.exchange (1000.0f) : smallestAsked.load();
}

juce::Font uiFont (float height, bool bold)
{
    for (float seen = smallestAsked.load (std::memory_order_relaxed); height < seen && ! smallestAsked.compare_exchange_weak (seen, height);)
    {
    }
    static const juce::Typeface::Ptr regular = juce::Typeface::createSystemTypefaceFor (GssFonts::InterRegular_ttf, GssFonts::InterRegular_ttfSize);
    static const juce::Typeface::Ptr semiBold = juce::Typeface::createSystemTypefaceFor (GssFonts::InterSemiBold_ttf, GssFonts::InterSemiBold_ttfSize);
    const auto& face = bold ? semiBold : regular;
    if (face == nullptr)
        return juce::Font (juce::FontOptions (height).withStyle (bold ? "Bold" : "Regular"));
    return juce::Font (juce::FontOptions (face).withHeight (height));
}

juce::Font LookAndFeel::getPopupMenuFont()
{
    return uiFont (13.0f);
}

void LookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    const auto b = juce::Rectangle<float> (0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height)).reduced (0.5f);
    juce::ColourGradient body (colours::keyHi, 0.0f, b.getY(), colours::keyLo, 0.0f, b.getBottom(), false);
    body.addColour (0.6, colours::keyMid);
    g.setGradientFill (body);
    g.fillRoundedRectangle (b, 10.0f);
    g.setColour (colours::shade.withAlpha (0.45f));
    g.drawRoundedRectangle (b, 10.0f, 1.0f);
    g.setGradientFill (juce::ColourGradient (colours::sheen.withAlpha (0.16f), 0.0f, b.getY(), colours::sheen.withAlpha (0.02f), 0.0f, b.getY() + 14.0f, false));
    g.drawRoundedRectangle (b.reduced (1.0f), 9.0f, 1.0f);
}

void LookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator, bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                                     const juce::String& text, const juce::String& shortcutKeyText, const juce::Drawable*, const juce::Colour*)
{
    if (isSeparator)
    {
        g.setColour (colours::panelEdge);
        g.fillRect (area.getX() + 10, area.getCentreY(), area.getWidth() - 20, 1);
        return;
    }
    const auto r = area.toFloat().reduced (3.0f, 1.0f);
    if (isHighlighted && isActive)
    {
        g.setColour (colours::menuHighlight);
        g.fillRoundedRectangle (r, 7.0f);
    }
    if (isTicked)
        underline (g, { r.getX() + 9.0f, r.getBottom() - 2.0f, r.getWidth() - 18.0f, 1.0f }, colours::accent);
    g.setFont (uiFont (type::name));
    g.setColour (! isActive ? colours::quiet.get() : isTicked || isHighlighted ? colours::text.get() : colours::dim.get());
    g.drawText (text, r.withTrimmedLeft (9.0f).withTrimmedRight (hasSubMenu ? 18.0f : 9.0f), juce::Justification::centredLeft, true);
    if (shortcutKeyText.isNotEmpty())
    {
        g.setColour (colours::ash);
        g.drawText (shortcutKeyText, r.withTrimmedRight (9.0f), juce::Justification::centredRight, false);
    }
    if (hasSubMenu)
    {
        const float cx = r.getRight() - 10.0f, cy = r.getCentreY();
        juce::Path chevron;
        chevron.startNewSubPath (cx - 1.5f, cy - 3.0f);
        chevron.lineTo (cx + 1.5f, cy);
        chevron.lineTo (cx - 1.5f, cy + 3.0f);
        g.setColour (colours::ash);
        g.strokePath (chevron, juce::PathStrokeType (1.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
}

void LookAndFeel::drawPopupMenuUpDownArrow (juce::Graphics& g, int width, int height, bool isScrollUpArrow)
{
    // (a menu longer than its window: the arrow over the rows, on the tray's colour)
    g.setColour (colours::keyMid);
    g.fillRoundedRectangle (1.0f, 0.0f, static_cast<float> (width) - 2.0f, static_cast<float> (height), 6.0f);
    const float cx = static_cast<float> (width) * 0.5f, cy = static_cast<float> (height) * 0.5f, d = isScrollUpArrow ? -1.0f : 1.0f;
    juce::Path chevron;
    chevron.startNewSubPath (cx - 4.0f, cy - 2.0f * d);
    chevron.lineTo (cx, cy + 2.0f * d);
    chevron.lineTo (cx + 4.0f, cy - 2.0f * d);
    g.setColour (colours::dim);
    g.strokePath (chevron, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void LookAndFeel::drawPopupMenuSectionHeader (juce::Graphics& g, const juce::Rectangle<int>& area, const juce::String& sectionName)
{
    g.setFont (capsFont (type::least));
    g.setColour (colours::hint);
    g.drawText (sectionName.toUpperCase(), area.toFloat().withTrimmedLeft (12.0f), juce::Justification::centredLeft, true);
}

void LookAndFeel::getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int, int& idealWidth, int& idealHeight)
{
    idealHeight = isSeparator ? 9 : 26;
    idealWidth = isSeparator ? 50 : juce::roundToInt (std::ceil (juce::GlyphArrangement::getStringWidth (uiFont (type::name), text))) + 34;
}

juce::Font LookAndFeel::capsFont (float size, bool bold)
{
    return uiFont (size, bold).withExtraKerningFactor (0.13f);
}

void LookAndFeel::underline (juce::Graphics& g, juce::Rectangle<float> under, juce::Colour light)
{
    const juce::ColourGradient line (light.withAlpha (0.0f), under.getX(), 0.0f, light.withAlpha (0.0f), under.getRight(), 0.0f, false);
    auto glow = line;
    glow.addColour (0.5, light.withAlpha (0.9f));
    g.setGradientFill (glow);
    g.fillRect (under.withHeight (1.0f));
    auto haze = line;
    haze.addColour (0.5, light.withAlpha (0.27f));
    g.setGradientFill (haze);
    g.fillRect (under.withY (under.getY() - 1.5f).withHeight (4.0f));
}

void LookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float position, float, float, juce::Slider& slider)
{
    if (static_cast<int> (slider.getProperties()["gssMacro"]) > 0)
    {
        // (a macro holds it: the software's in both views; the GL leaves it out)
        paintHeldKnob (g, { static_cast<float> (x), static_cast<float> (y), static_cast<float> (width), static_cast<float> (height) }, slider);
        return;
    }
    if (gpuControls)
        return;  // (the GL draws it, with the glint over it)
    const auto ring = knobRing ({ static_cast<float> (x), static_cast<float> (y), static_cast<float> (width), static_cast<float> (height) });
    const auto c = ring.centre;
    const float r = ring.radius, body = r + 5.0f;
    const float alpha = slider.isEnabled() ? 1.0f : 0.32f;
    const bool hot = slider.isMouseOverOrDragging();
    const auto light = slider.findColour (juce::Slider::rotarySliderFillColourId);
    // Its shadow, the resin disc (lighter up and left), its rim.
    g.setGradientFill (juce::ColourGradient (colours::shade.withAlpha (0.6f * alpha), c.x + 2.0f, c.y + 5.0f, juce::Colours::transparentBlack,
                                             c.x + 2.0f + body + 8.0f, c.y + 5.0f, true));
    g.fillEllipse (c.x + 2.0f - body - 8.0f, c.y + 5.0f - body - 8.0f, 2.0f * (body + 8.0f), 2.0f * (body + 8.0f));
    g.setGradientFill (juce::ColourGradient (colours::discHi.withMultipliedAlpha (alpha), c.x - r * 0.3f, c.y - r * 0.4f,
                                             colours::discLo.withMultipliedAlpha (alpha), c.x + body, c.y, true));
    g.fillEllipse (c.x - body, c.y - body, 2.0f * body, 2.0f * body);
    // The lit arc's glow, its beads.
    const float from = bipolar (slider) ? static_cast<float> (slider.valueToProportionOfLength (0.0)) : 0.0f;
    const float a0 = ringStart + (ringEnd - ringStart) * std::min (from, position), a1 = ringStart + (ringEnd - ringStart) * std::max (from, position);
    if (a1 - a0 > 0.01f)
        for (const auto& [w, a] : { std::pair<float, float> { 7.0f, 0.05f }, { 4.0f, 0.09f }, { 1.8f, 0.17f } })
        {
            juce::Path arc;
            arc.addCentredArc (c.x, c.y, r - 1.0f, r - 1.0f, 0.0f, a0 + 1.5707963f, a1 + 1.5707963f, true);
            g.setColour (light.withAlpha (a * (hot ? 1.5f : 1.0f) * alpha));
            g.strokePath (arc, juce::PathStrokeType (w, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    gssvis::ControlLight control;
    control.x = c.x;
    control.y = c.y;
    control.size = r;
    control.value = position;
    control.from = from;
    std::vector<gssvis::ControlBead> beads;
    gssvis::controlBeads (control, beads);
    paintBeads (g, beads, light, alpha, hot);
    g.setGradientFill (juce::ColourGradient (colours::sheen.withAlpha (0.28f * alpha), c.x, c.y - body, colours::sheen.withAlpha (0.02f * alpha),
                                             c.x, c.y + body, false));
    g.drawEllipse (c.x - body + 0.5f, c.y - body + 0.5f, 2.0f * body - 1.0f, 2.0f * body - 1.0f, 1.0f);
    g.setGradientFill (juce::ColourGradient (colours::sheen.withAlpha (0.07f * alpha), c.x - r * 0.35f, c.y - r * 0.55f, juce::Colours::transparentWhite,
                                             c.x - r * 0.35f + r, c.y - r * 0.55f, true));
    g.fillEllipse (c.x - body, c.y - body, 2.0f * body, 2.0f * body);
    // Shape: a short line in the middle, upright (short grains) to flat (long tiles); Tune noise
    // (2026-11-30, in Follow's place): a comb, five teeth over a faint haze, growing with the value.
    const auto kind = slider.getProperties()["gssKind"].toString();
    if (kind == "hero")
    {
        const float len = r * 0.7f, angle = 1.5707963f * (1.0f - position);
        const juce::Point<float> d (std::cos (angle) * len * 0.5f, -std::sin (angle) * len * 0.5f);
        g.setColour (colours::spark.withAlpha (0.9f * alpha));
        g.drawLine (juce::Line<float> (c - d, c + d), 1.6f);
    }
    else if (kind == "tune")
    {
        const float y0 = c.y + 6.0f;
        g.setColour (colours::dim.withAlpha (0.5f * alpha));
        g.fillRect (c.x - 9.0f, y0 - 0.5f, 18.0f, 1.0f);
        for (int i = -2; i <= 2; ++i)
        {
            const float tx = c.x + 4.0f * static_cast<float> (i), h = 1.5f + 10.5f * position;
            g.setColour (colours::spark.withAlpha ((0.35f + 0.6f * position) * alpha));
            g.fillRect (tx - 0.6f, y0 - h, 1.2f, h);
        }
    }
}

void LookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float position, float, float,
                                    juce::Slider::SliderStyle style, juce::Slider& slider)
{
    if (style != juce::Slider::LinearHorizontal)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, position, 0.0f, 0.0f, style, slider);
        return;
    }
    if (static_cast<int> (slider.getProperties()["gssMacro"]) > 0)
    {
        paintHeldLine (g, static_cast<float> (x), static_cast<float> (y) + static_cast<float> (height) * 0.5f, static_cast<float> (width), slider);
        return;
    }
    if (gpuControls)
        return;  // (the GL draws the beads)
    const float alpha = slider.isEnabled() ? 1.0f : 0.35f, cy = static_cast<float> (y) + static_cast<float> (height) * 0.5f;
    const auto light = slider.findColour (juce::Slider::thumbColourId);
    const bool centred = bipolar (slider);
    gssvis::ControlLight control;
    control.kind = gssvis::ControlLight::Kind::line;
    control.x = static_cast<float> (x);
    control.y = cy;
    control.size = static_cast<float> (width);
    control.value = (position - static_cast<float> (x)) / std::max (1.0f, static_cast<float> (width));
    control.from = centred ? static_cast<float> (slider.valueToProportionOfLength (0.0)) : 0.0f;
    std::vector<gssvis::ControlBead> beads;
    gssvis::controlBeads (control, beads);
    paintBeads (g, beads, light, alpha, slider.isMouseOverOrDragging());
    // The thumb: a short upright light.
    g.setGradientFill (juce::ColourGradient (light.withAlpha (0.0f), position, cy - 7.0f, light.withAlpha (0.0f), position, cy + 7.0f, false));
    juce::ColourGradient tick (light.withAlpha (0.0f), position, cy - 7.0f, light.withAlpha (0.0f), position, cy + 7.0f, false);
    tick.addColour (0.5, light.withAlpha (0.9f * alpha));
    g.setGradientFill (tick);
    g.fillRect (position - 0.75f, cy - 7.0f, 1.5f, 14.0f);
}

void LookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button, bool highlighted, bool)
{
    // Lit text: on, paper with a warm underline; off, ash (smoke when the mouse is over it).
    const auto bounds = button.getLocalBounds().toFloat();
    const bool on = button.getToggleState();
    const float alpha = button.isEnabled() ? 1.0f : 0.4f;
    if (static_cast<bool> (button.getProperties()["gssLamp"]))
    {
        // A lamp alone (a table's cell): lit in its light, else a ring.
        const juce::Point<float> c (bounds.getX() + 8.0f, bounds.getCentreY());
        const auto light = button.findColour (juce::ToggleButton::tickColourId).withMultipliedAlpha (alpha);
        if (on)
        {
            g.setGradientFill (juce::ColourGradient (light.withMultipliedAlpha (0.5f), c.x, c.y, light.withAlpha (0.0f), c.x + 9.0f, c.y, true));
            g.fillEllipse (c.x - 9.0f, c.y - 9.0f, 18.0f, 18.0f);
            g.setColour (light);
            g.fillEllipse (c.x - 3.6f, c.y - 3.6f, 7.2f, 7.2f);
        }
        else
        {
            g.setColour ((highlighted ? colours::dim : colours::ash).withMultipliedAlpha (alpha));
            g.drawEllipse (c.x - 3.6f, c.y - 3.6f, 7.2f, 7.2f, 1.0f);
        }
        return;
    }
    const auto font = uiFont (type::name);
    const juce::String text = button.getButtonText();
    g.setFont (font);
    g.setColour ((on ? colours::text : highlighted ? colours::dim : colours::ash).withMultipliedAlpha (alpha));
    g.drawText (text, bounds, juce::Justification::centredLeft);
    if (on)
    {
        const float w = juce::GlyphArrangement::getStringWidth (font, text);
        underline (g, { bounds.getX() - 2.0f, bounds.getCentreY() + 9.0f, w + 4.0f, 1.0f },
                   button.findColour (juce::ToggleButton::tickColourId).withMultipliedAlpha (alpha));
    }
}

void LookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour&, bool highlighted, bool down)
{
    // (2026-11-30: inside what lies over the page, "gssSoftware" (the library, the top bar's list), drawn here on both views)
    bool software = false;
    for (auto* c = button.getParentComponent(); c != nullptr && ! software; c = c->getParentComponent())
        software = static_cast<bool> (c->getProperties()["gssSoftware"]);
    if (button.getClickingTogglesState() || (gpuControls && ! software) || dynamic_cast<juce::Slider*> (button.getParentComponent()) != nullptr
        || static_cast<bool> (button.getProperties()["gssText"]))
        return;  // (a tab, a stepper's - / +, a text button: text only; a key under the GL: its body is the GL's)
    paintKey (g, button.getLocalBounds().toFloat().reduced (1.0f, 2.0f), highlighted || down, down, static_cast<bool> (button.getProperties()["gssLit"]));
}

void LookAndFeel::paintKey (juce::Graphics& g, juce::Rectangle<float> b, bool hot, bool down, bool lit)
{
    // (2026-11-30, docs/art/buttons_v3.html, the user chose D) A thin plate of glass: a body hardly
    // there (white 4.5 % in the dark look; a pale frost in the light one), a line of light along its
    // top edge, a hairline round it; no shadow in the dark (a faint one in the light). The mouse on
    // it: the glass a little brighter; pressed: a little clearer. Lit (what is going on: a macro
    // being linked, the library open): the light rising inside it from its foot, a ring of it (in the
    // light look an ink line at its foot).
    const float radius = std::min (7.0f, b.getHeight() * 0.5f);
    const bool lightLook = theme().isLight;
    if (lightLook)
    {
        g.setColour (colours::shade.withAlpha (0.08f));
        g.fillRoundedRectangle (b.translated (0.0f, 1.0f), radius);
    }
    const float fill = lightLook ? (down ? 0.45f : hot ? 0.85f : 0.55f) : (down ? 0.03f : hot ? 0.08f : 0.045f);
    g.setColour (juce::Colours::white.withAlpha (fill));
    g.fillRoundedRectangle (b, radius);
    juce::Path p;
    p.addRoundedRectangle (b, radius);
    if (lit)
    {
        juce::Graphics::ScopedSaveState keep (g);
        g.reduceClipRegion (p);
        if (lightLook)
        {
            g.setColour (colours::accent.withAlpha (0.9f));
            g.fillRect (b.withTop (b.getBottom() - 2.0f));
        }
        else
        {
            g.setGradientFill (juce::ColourGradient (colours::accent.withAlpha (0.8f), 0.0f, b.getBottom(), colours::accent.withAlpha (0.0f), 0.0f, b.getBottom() - 10.0f, false));
            g.fillRect (b);
        }
    }
    g.setColour (lit && ! lightLook ? colours::accent.withAlpha (0.18f) : lightLook ? juce::Colour (0x1a3c3228) : juce::Colours::white.withAlpha (0.035f));
    g.drawRoundedRectangle (b.reduced (0.5f), radius - 0.5f, 1.0f);
    g.setColour (juce::Colours::white.withAlpha (lightLook ? 1.0f : 0.1f));
    g.fillRect (b.getX() + radius * 0.6f, b.getY() + 0.5f, b.getWidth() - radius * 1.2f, 1.0f);
}

void LookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& button, bool highlighted, bool)
{
    const auto bounds = button.getLocalBounds().toFloat();
    const bool caps = static_cast<bool> (button.getProperties()["gssCaps"]);  // (a page's tab)
    const auto font = caps ? capsFont (type::head) : uiFont (type::name);
    const juce::String text = caps ? button.getButtonText().toUpperCase() : button.getButtonText();
    const float alpha = button.isEnabled() ? 1.0f : 0.4f;
    g.setFont (font);
    if (button.getClickingTogglesState())
    {
        // A tab (A / B, the pages, the curves): lit text, its underline when on.
        const bool on = button.getToggleState();
        g.setColour ((on ? colours::text : highlighted ? colours::dim : colours::ash).withMultipliedAlpha (alpha));
        g.drawText (text, bounds, juce::Justification::centred);
        if (on)
        {
            const float w = juce::GlyphArrangement::getStringWidth (font, text);
            underline (g, { bounds.getCentreX() - w * 0.5f - 2.0f, bounds.getCentreY() + 9.0f, w + 4.0f, 1.0f }, colours::accent.withMultipliedAlpha (alpha));
        }
        return;
    }
    // (2026-11-30: a key's word in the text's colour; a quiet text button's dim until the mouse is on it)
    const bool quiet = static_cast<bool> (button.getProperties()["gssText"]);
    g.setColour ((highlighted || ! quiet ? colours::text : colours::dim).withMultipliedAlpha (alpha));
    g.drawText (text, bounds.translated (0.0f, button.isDown() && ! quiet ? 0.5f : 0.0f), juce::Justification::centred);
}

void LookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool, int, int, int, int, juce::ComboBox& box)
{
    // Its text (the label) over a hairline, a small chevron at the right.
    const bool hot = box.isMouseOver (true);
    const float alpha = box.isEnabled() ? 1.0f : 0.4f;
    g.setColour ((hot ? colours::ruleHot : colours::rule).withMultipliedAlpha (alpha));
    g.fillRect (0.0f, static_cast<float> (height) - 3.0f, static_cast<float> (width), 1.0f);
    const float cx = static_cast<float> (width) - 6.0f, cy = static_cast<float> (height) * 0.5f;
    juce::Path chevron;
    chevron.startNewSubPath (cx - 3.0f, cy - 1.5f);
    chevron.lineTo (cx, cy + 1.5f);
    chevron.lineTo (cx + 3.0f, cy - 1.5f);
    g.setColour ((hot ? colours::dim : colours::ash).withMultipliedAlpha (alpha));
    g.strokePath (chevron, juce::PathStrokeType (1.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

juce::Font LookAndFeel::getComboBoxFont (juce::ComboBox&)
{
    return uiFont (type::name);
}

void LookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (0, 0, box.getWidth() - 14, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
    label.setBorderSize (juce::BorderSize<int> (0));
    label.setJustificationType (juce::Justification::centredLeft);
}

juce::Slider::SliderLayout LookAndFeel::getSliderLayout (juce::Slider& slider)
{
    auto layout = LookAndFeel_V4::getSliderLayout (slider);
    const int gap = static_cast<int> (slider.getProperties()["gssLabelGap"]);
    if (gap > 0 && slider.isRotary())
        layout.sliderBounds.setHeight (std::max (0, layout.sliderBounds.getHeight() - gap));
    return layout;
}

int LookAndFeel::getSliderThumbRadius (juce::Slider& slider)
{
    return slider.isHorizontal() ? 4 : LookAndFeel_V4::getSliderThumbRadius (slider);
}

juce::Label* LookAndFeel::createSliderTextBox (juce::Slider& slider)
{
    auto* label = LookAndFeel_V4::createSliderTextBox (slider);
    const bool cell = static_cast<bool> (slider.getProperties()["gssCell"]);  // (a table's cell: its value at the fader's right)
    label->setFont (uiFont (cell ? type::note : type::value));
    label->setBorderSize (juce::BorderSize<int> (0));  // (the whole box for the value)
    if (cell)
    {
        // (close after its own fader, clear of the next column's)
        label->setBorderSize (juce::BorderSize<int> (0, 4, 0, 0));
        label->setJustificationType (juce::Justification::centredLeft);
    }
    label->setColour (juce::Label::textColourId, colours::text);
    label->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    label->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    label->setColour (juce::TextEditor::backgroundColourId, colours::menu);
    label->setColour (juce::TextEditor::textColourId, colours::text);
    label->setColour (juce::TextEditor::highlightColourId, colours::accent.withAlpha (0.25f));
    return label;
}


juce::Font LookAndFeel::getLabelFont (juce::Label& label)
{
    return label.getFont();  // as set (some are bold)
}

// --- Segmented ------------------------------------------------------------------------------

Segmented::Segmented (juce::RangedAudioParameter& parameter, const juce::StringArray& labels, bool isVertical, int itemStep, int itemGap)
    : items (labels), vertical (isVertical), step (itemStep), gap (itemGap),
      attachment (parameter, [this] (float v) {
          value = juce::roundToInt (v);
          repaint();
      })
{
    attachment.sendInitialUpdate();
}

int Segmented::preferredWidth() const
{
    const auto font = uiFont (type::name);
    float w = 0.0f;
    for (int i = 0; i < items.size(); ++i)
        w += juce::GlyphArrangement::getStringWidth (font, items[i]) + (i > 0 ? static_cast<float> (gap) : 0.0f);
    return juce::roundToInt (std::ceil (w)) + 4;
}

juce::Rectangle<float> Segmented::itemArea (int i) const
{
    const auto font = uiFont (type::name);
    if (vertical)
        return { 0.0f, static_cast<float> (i * step), static_cast<float> (getWidth()), static_cast<float> (step) };
    float x = 0.0f;
    for (int j = 0; j < i; ++j)
        x += juce::GlyphArrangement::getStringWidth (font, items[j]) + static_cast<float> (gap);
    return { x, 0.0f, juce::GlyphArrangement::getStringWidth (font, items[i]), static_cast<float> (getHeight()) };
}

int Segmented::itemAt (juce::Point<float> p) const
{
    for (int i = 0; i < items.size(); ++i)
        if (itemArea (i).expanded (vertical ? 0.0f : static_cast<float> (gap) * 0.5f, 0.0f).contains (p))
            return i;
    return -1;
}

void Segmented::paint (juce::Graphics& g)
{
    const auto font = uiFont (type::name);
    g.setFont (font);
    const float alpha = isEnabled() ? 1.0f : 0.4f;
    for (int i = 0; i < items.size(); ++i)
    {
        const auto area = itemArea (i);
        const juce::String text = items[i];
        const bool on = i == value;
        g.setColour ((on ? colours::text : i == hover ? colours::dim : colours::ash).withMultipliedAlpha (alpha));
        g.drawText (text, area, juce::Justification::centredLeft);
        if (on)
            LookAndFeel::underline (g, { area.getX() - 2.0f, area.getCentreY() + 9.0f, juce::GlyphArrangement::getStringWidth (font, text) + 4.0f, 1.0f },
                                    colours::accent.withMultipliedAlpha (alpha));
    }
}

void Segmented::mouseMove (const juce::MouseEvent& e)
{
    const int h = itemAt (e.position);
    if (h != hover)
    {
        hover = h;
        repaint();
    }
}

void Segmented::mouseExit (const juce::MouseEvent&)
{
    hover = -1;
    repaint();
}

void Segmented::mouseDown (const juce::MouseEvent& e)
{
    const int i = itemAt (e.position);
    if (i >= 0 && i != value && isEnabled())
        attachment.setValueAsCompleteGesture (static_cast<float> (i));
}

// --- SampleView -----------------------------------------------------------------------------

namespace
{
constexpr int margin = 12, gutter = 30, waveHeight = 46, axisHeight = 16, titleHeight = 18;
} // namespace

SampleView::SampleView()
{
    addAndMakeVisible (base);
}

void SampleView::resized()
{
    base.setBounds (getLocalBounds());
}

juce::Rectangle<int> SampleView::plotArea() const
{
    return getLocalBounds().reduced (margin).withTrimmedTop (titleHeight).withTrimmedLeft (gutter);
}

juce::Rectangle<int> SampleView::rowArea() const
{
    const auto plot = plotArea();
    const int wave = waveRoom(), over = wave > 0 ? wave + 4 : 0;
    return { plot.getX(), plot.getY() + over, plot.getWidth(), std::max (0, plot.getHeight() - over - axisHeight) };
}

int SampleView::waveRoom() const
{
    return getHeight() >= 200 ? waveHeight : 0;
}

void SampleView::setOverview (std::shared_ptr<const GssAudioProcessor::Overview> next)
{
    if (next == overview)
        return;
    overview = std::move (next);
    levels.clear();
    shown.clear();
    if (overview != nullptr)
    {
        // Each layer's spectrum (its colour, brighter where louder; the top row of the image the
        // highest frequencies), else its level alone.
        constexpr int columns = GssAudioProcessor::Overview::columns, bands = GssAudioProcessor::Overview::spectrumRows;
        const bool spectra = overview->layerSpectrum.size() == static_cast<std::size_t> (overview->layers) * bands * columns;
        for (int k = 0; k < overview->layers; ++k)
        {
            const int height = spectra ? bands : 1;
            juce::Image image (juce::Image::ARGB, columns, height, true);
            const auto colour = colours::layer (k, overview->layers);
            for (int y = 0; y < height; ++y)
                for (int c = 0; c < columns; ++c)
                {
                    const float v = spectra ? overview->layerSpectrum[(static_cast<std::size_t> (k) * bands + static_cast<std::size_t> (bands - 1 - y)) * columns
                                                                      + static_cast<std::size_t> (c)]
                                            : overview->layerLevel[static_cast<std::size_t> (k) * columns + static_cast<std::size_t> (c)];
                    const float a = std::pow (v, 1.8f);
                    image.setPixelAt (c, y, colour.withMultipliedBrightness (0.55f + 0.6f * a).withAlpha (std::min (1.0f, a * 1.1f)));
                }
            levels.push_back (std::move (image));
        }
    }
    base.repaint();
    repaint();
}

void SampleView::setPlayheads (const GssAudioProcessor::Playheads& next, double restingSeconds)
{
    bool same = next.layers == playheads.layers && next.main == playheads.main && restingSeconds == resting;
    for (int k = 0; same && k < next.layers; ++k)
        same = next.at[k] == playheads.at[k] && next.spray[k] == playheads.spray[k] && next.gain[k] == playheads.gain[k];
    if (same)
        return;  // nothing moved: no repaint (idle costs nothing)
    playheads = next;
    resting = restingSeconds;
    repaint();
}

void SampleView::setDragHover (bool hovering)
{
    if (hover != hovering)
    {
        hover = hovering;
        repaint();
    }
}

void SampleView::setSlot (int slotShown, const juce::String& emptyHint)
{
    if (slotShown == slot && emptyHint == hint)
        return;
    if (slotShown != slot)
        shown.clear();  // the other sample's
    slot = slotShown;
    hint = emptyHint;
    base.repaint();
    repaint();
}

void SampleView::setStatus (const juce::String& text, bool isBusy, const juce::String& theProblem)
{
    if (text != status || isBusy != busy || theProblem != problem)
    {
        status = text;
        busy = isBusy;
        problem = theProblem;
        base.repaint();
        repaint();  // (GPU mode: the text is the view's own)
    }
}

void SampleView::splitTitle (juce::Rectangle<int> row, const juce::Font& font, juce::Rectangle<int>& forTitle, juce::Rectangle<int>& forProblem) const
{
    const juce::String wrong = problemShown();
    forTitle = row;
    forProblem = {};
    if (wrong.isEmpty())
        return;
    const int wanted = juce::roundToInt (std::ceil (juce::GlyphArrangement::getStringWidth (font, wrong))) + 4;
    forProblem = row.removeFromRight (std::min (wanted, row.getWidth() * 3 / 5));
    forTitle = row.withTrimmedRight (16);
}

void SampleView::paintEmpty (juce::Graphics& g, juce::Rectangle<int> area, juce::Colour hintColour, juce::Colour problemColour, float fontHeight) const
{
    const juce::String wrong = problemShown();
    g.setFont (uiFont (fontHeight));
    g.setColour (hintColour);
    if (busy || wrong.isEmpty())
    {
        g.drawText (busy ? status : hint, area, juce::Justification::centred);
        return;
    }
    // What went wrong, just above the middle; the hint (what to do about it) just below.
    const int line = juce::roundToInt (fontHeight * 1.5f), middle = area.getCentreY();
    g.drawText (hint, area.withY (middle + 4).withHeight (line), juce::Justification::centred);
    g.setColour (problemColour);
    g.drawFittedText (wrong, area.reduced (24, 0).withY (middle - 4 - line * 3).withHeight (line * 3), juce::Justification::centredBottom, 3, 0.9f);
}

void SampleView::addParticles (const gss::Particle* particles, int count, double now)
{
    clock = now;
    const bool had = ! shown.empty();
    shown.erase (std::remove_if (shown.begin(), shown.end(), [now] (const Shown& s) { return now - s.p.stamp > s.life; }), shown.end());
    if (overview != nullptr)
        for (int i = 0; i < count; ++i)
        {
            const gss::Particle& p = particles[i];
            const double life = std::max (static_cast<double> (p.lengthSec), p.kind == gss::Particle::Kind::attack ? 0.25 : 0.15);
            if (now - p.stamp > life || p.layer >= overview->layers || ! (p.gain > 0.0f) || static_cast<int> (p.slot) != slot + 2 * std::max (0, trackShown.first()))
                continue;  // over already (waited in the queue), for a layer not shown, silent (a muted layer's), or the other sample's
            shown.push_back ({ p, life });
        }
    if (shown.size() > static_cast<std::size_t> (maxShown))  // the oldest go, all at once
        shown.erase (shown.begin(), shown.begin() + static_cast<std::ptrdiff_t> (shown.size() - static_cast<std::size_t> (maxShown)));
    if (had || ! shown.empty())
        repaint();
}

float SampleView::yOf (const juce::Rectangle<int>& rows, int k, int layers, float hz) const
{
    using O = GssAudioProcessor::Overview;
    const float rowHeight = static_cast<float> (rows.getHeight()) / static_cast<float> (std::max (1, layers));
    const float bottom = static_cast<float> (rows.getY()) + rowHeight * static_cast<float> (k + 1) - 1.0f;
    const float x = std::clamp (std::log (std::max (hz, 1.0f) / O::spectrumLowHz) / std::log (O::spectrumHighHz / O::spectrumLowHz), 0.0f, 1.0f);
    return bottom - x * (rowHeight - 2.0f);
}

void SampleView::paintParticles (juce::Graphics& g)
{
    const auto plot = plotArea();
    const auto rows = rowArea();
    const int layers = overview->layers;
    const float rowHeight = layers > 0 ? static_cast<float> (rows.getHeight()) / static_cast<float> (layers) : 0.0f;
    const auto wave = plot.withHeight (waveRoom()).toFloat();
    for (const Shown& s : shown)
    {
        const gss::Particle& p = s.p;
        const double age = clock - p.stamp;
        const float t = static_cast<float> (std::clamp (age / s.life, 0.0, 1.0));
        // Its envelope on screen: quick in, slow out (the eye needs a few frames).
        const float env = t < 0.05f ? t / 0.05f : (1.0f - t) / 0.95f;
        const float strength = std::clamp (p.gain, 0.25f, 1.0f) * env;
        float left = xOf (p.sourceSec), right = xOf (static_cast<double> (p.sourceSec) + p.spanSec);
        if (right - left < 2.0f)
        {
            const float mid = (left + right) * 0.5f;
            left = mid - 1.0f;
            right = mid + 1.0f;
        }
        if (p.kind == gss::Particle::Kind::attack)
        {
            // A thin flash on the waveform where it reads (its middle), taller the louder.
            const auto colour = p.layer >= 0 ? colours::layer (p.layer, layers).brighter (1.0f) : colours::attack;
            const float height = wave.getHeight() * (0.35f + 0.65f * std::clamp (p.gain, 0.0f, 1.0f));
            g.setColour (colour.withAlpha (0.55f * env));
            g.fillRect (juce::Rectangle<float> ((left + right) * 0.5f - 0.75f, wave.getCentreY() - height * 0.5f, 1.5f, height));
            continue;
        }
        if (p.layer < 0 && p.kind == gss::Particle::Kind::grain && p.hiHz > p.loHz && layers > 0)
        {
            // Classic: a band of the whole sound, in every row at its frequencies.
            for (int k = 0; k < layers; ++k)
            {
                const float y0 = yOf (rows, k, layers, p.hiHz), y1 = std::max (y0 + 3.0f, yOf (rows, k, layers, p.loHz));
                g.setColour (colours::attackHalo.withAlpha (0.35f * strength));
                g.fillRect (juce::Rectangle<float> (left, y0, right - left, y1 - y0));
            }
            continue;
        }
        if (p.layer < 0 || p.layer >= layers)
            continue;
        const float top = static_cast<float> (rows.getY()) + rowHeight * static_cast<float> (p.layer);
        float y0 = top + 1.0f, y1 = top + rowHeight - 1.0f;
        if (p.hiHz > p.loHz)
        {
            y0 = yOf (rows, p.layer, layers, p.hiHz);
            y1 = std::max (y0 + 3.0f, yOf (rows, p.layer, layers, p.loHz));
        }
        const auto box = juce::Rectangle<float> (left, y0, right - left, y1 - y0);
        const auto colour = colours::layer (p.layer, layers);
        if (p.kind == gss::Particle::Kind::tile)
        {
            g.setColour (colour.brighter (0.7f).withAlpha (0.3f * strength));
            g.fillRect (box);
            g.setColour (colour.brighter (1.1f).withAlpha (0.65f * strength));
            g.drawRect (box, 1.0f);
            continue;
        }
        // A grain: its span of the source, and where it reads now (while it sounds).
        g.setColour (colour.brighter (0.9f).withAlpha (0.6f * strength));
        g.fillRect (box);
        g.setColour (colour.brighter (1.4f).withAlpha (0.8f * strength));
        g.drawRect (box, 1.0f);
        const double reading = p.lengthSec > 0.0f ? age / p.lengthSec : 1.0;
        if (reading < 1.0)
        {
            const float at = left + (right - left) * static_cast<float> (p.backwards ? 1.0 - reading : reading);
            g.setColour (colours::core.withAlpha (0.9f * env));
            g.fillRect (juce::Rectangle<float> (at - 0.75f, y0, 1.5f, y1 - y0));
        }
    }
}

float SampleView::xOf (double seconds) const
{
    // (its first sample's seconds: through its clip onto the timeline)
    const int first = trackShown.first();
    if (trackShown.timeline > 0.0 && first >= 0 && trackShown.pieces[static_cast<std::size_t> (first)].place.rate > 0.0)
        return xOfTimeline ((seconds - trackShown.pieces[static_cast<std::size_t> (first)].place.origin)
                            / trackShown.pieces[static_cast<std::size_t> (first)].place.rate);
    const auto plot = plotArea();
    const double length = overview != nullptr && overview->seconds > 0.0 ? overview->seconds : 1.0;
    return static_cast<float> (plot.getX()) + static_cast<float> (plot.getWidth()) * static_cast<float> (std::clamp (seconds / length, 0.0, 1.0));
}

float SampleView::xOfTimeline (double t) const
{
    const auto plot = pressArea();
    const double length = trackShown.timeline > 0.0 ? trackShown.timeline : (overview != nullptr && overview->seconds > 0.0 ? overview->seconds : 1.0);
    return plot.getX() + plot.getWidth() * static_cast<float> (std::clamp (t / length, 0.0, 1.0));
}

void SampleView::setTrack (const Track& next)
{
    bool moved = next.timeline != trackShown.timeline;
    for (std::size_t q = 0; q < next.pieces.size() && ! moved; ++q)
    {
        const auto &a = next.pieces[q], &b = trackShown.pieces[q];
        moved = a.has != b.has || a.place.start != b.place.start || a.place.end != b.place.end || a.place.rate != b.place.rate
             || a.place.origin != b.place.origin || a.seconds != b.seconds || a.name != b.name || a.overview != b.overview;
    }
    trackShown = next;
    if (moved)
    {
        base.repaint();
        repaint();
    }
}

juce::Rectangle<float> SampleView::clipArea (int piece) const
{
    if (piece < 0 || piece >= gss::maxPieces || ! (trackShown.timeline > 0.0) || overview == nullptr || thin())
        return {};
    const TrackPiece& tp = trackShown.pieces[static_cast<std::size_t> (piece)];
    if (! tp.has)
        return {};
    const auto plot = pressArea();
    const float x0 = xOfTimeline (tp.place.start), x1 = xOfTimeline (tp.place.end);
    return { x0, plot.getY(), std::max (1.0f, x1 - x0), plot.getHeight() };
}

int SampleView::clipAt (juce::Point<float> p) const
{
    int found = -1;
    for (int q = 0; q < gss::maxPieces; ++q)
        if (clipArea (q).contains (p))
            found = q;  // (the later one where two overlap: drawn over)
    return found;
}

juce::Rectangle<float> SampleView::removeArea (int piece) const
{
    const auto clip = clipArea (piece);
    if (clip.getWidth() < 60.0f)
        return {};
    return { clip.getRight() - 20.0f, clip.getY() + 2.0f, 14.0f, 14.0f };
}

// A clip's parts under the mouse: its header (the top strip: move; its x: off the track), its
// edges (stretch, trim). The later clip first where two overlap.
SampleView::Grab SampleView::clipPartAt (juce::Point<float> p, int& piece) const
{
    piece = -1;
    for (int q = gss::maxPieces - 1; q >= 0; --q)
    {
        const auto clip = clipArea (q);
        if (clip.isEmpty() || p.y < clip.getY() - 4.0f || p.y > clip.getBottom() + 4.0f)
            continue;
        piece = q;
        if (onRemoveClip && removeArea (q).expanded (2.0f).contains (p))
            return Grab::remove;
        if (std::abs (p.x - clip.getX()) <= 5.0f)
            return Grab::left;
        if (std::abs (p.x - clip.getRight()) <= 5.0f)
            return Grab::right;
        if (p.x > clip.getX() && p.x < clip.getRight() && p.y < clip.getY() + 18.0f)
            return Grab::move;
    }
    piece = -1;
    return Grab::none;
}

gss::Clip SampleView::draggedClip (float x) const
{
    return gssui::draggedClip (dragFrom, grabPiece, grab, trimming, trackShown.timeline > 0.0 ? trackShown.timeline : dragFrom.timeline, pressArea(), dragAt, x);
}

gss::Clip draggedClip (const SampleView::Track& t, int piece, ClipGrab grab, bool trimming, double shown, juce::Rectangle<float> area, double dragAt, float x)
{
    using Grab = ClipGrab;
    // (the timeline under the mouse at the scale shown now)
    const SampleView::TrackPiece& tp = t.pieces[static_cast<std::size_t> (std::clamp (piece, 0, gss::maxPieces - 1))];
    const auto& pl = tp.place;
    const double perPx = shown / std::max (1.0f, area.getWidth());
    const double dt = (x - area.getX()) * perPx - dragAt;
    const double rate = pl.rate, length = pl.end - pl.start, from = pl.origin + rate * pl.start, to = from + rate * length;
    gss::Clip c { pl.start, length, from, to, false };
    const double near = 6.0 * perPx;
    const auto snap = [&] (double v) {
        if (std::abs (v) < near)
            return 0.0;
        for (int i = 0; i < t.numEdges; ++i)
            if (const double p = t.edges[static_cast<std::size_t> (i)]; p >= 0.0 && std::abs (v - p) < near)
                return p;
        return v;
    };
    const double used = to - from;
    if (grab == Grab::move)
    {
        double s = std::max (0.0, pl.start + dt);
        if (const double snapped = snap (s); snapped != s)
            s = snapped;
        else
            s = snap (s + length) - length;
        c.start = std::max (0.0, s);
    }
    else if (! trimming)
    {
        // Stretched: longer reads slower, shorter faster (x4 .. x1/4).
        if (grab == Grab::right)
            c.length = std::clamp (snap (pl.end + dt) - pl.start, used / 4.0, used * 4.0);
        else
        {
            const double s = std::clamp (snap (pl.start + dt), std::max (0.0, pl.end - used * 4.0), pl.end - used / 4.0);
            c.start = s;
            c.length = pl.end - s;
        }
    }
    else if (grab == Grab::right)
    {
        // Trimmed at its end: as fast as before, less of the sample. (2026-11-21: the edge snaps as
        // a stretched one does; where the sample runs out before the place it would snap to, there.)
        c.to = std::clamp (from + (snap (pl.end + dt) - pl.start) * rate, std::min (from + 0.05, tp.seconds), std::max (tp.seconds, from + 0.05));
        c.length = (c.to - from) / rate;
    }
    else
    {
        c.from = std::clamp (from + (snap (pl.start + dt) - pl.start) * rate, 0.0, std::max (0.0, to - 0.05));
        c.length = (to - c.from) / rate;
        c.start = std::max (0.0, pl.end - c.length);
    }
    return c;
}

void SampleView::mouseDoubleClick (const juce::MouseEvent& e)
{
    int piece = -1;
    if (onClip && clipPartAt (e.position, piece) == Grab::move && piece >= 0)
    {
        // Its stretch and trim undone, where it is (the first sample of a track: back to the start
        // too, as before there were several).
        const double start = trackShown.pieces[static_cast<std::size_t> (piece)].place.start;
        onClip (slot + 2 * piece, gss::Clip { piece == 0 ? 0.0 : start, -1.0, 0.0, -1.0, false });
    }
}

// Each clip on the timeline: a hairline round it, its edges' handles, its header (where it moves
// from) with its sample's name, its length and speed, and an x to take it off; the mouse's part
// lit.
void SampleView::paintClip (juce::Graphics& g)
{
    int count = 0;
    for (const auto& tp : trackShown.pieces)
        count += tp.has ? 1 : 0;
    for (int q = 0; q < gss::maxPieces; ++q)
    {
        const auto clip = clipArea (q);
        if (clip.isEmpty())
            continue;
        const TrackPiece& tp = trackShown.pieces[static_cast<std::size_t> (q)];
        const auto& pl = tp.place;
        const bool mine = hoverPiece == q || grabPiece == q;
        const Grab part = grabPiece == q ? grab : hoverPiece == q ? clipHover : Grab::none;
        const bool hot = mine && part != Grab::none;
        g.setColour (hot ? colours::accent.withAlpha (static_cast<juce::uint8> (0x66)) : colours::ash.withAlpha (static_cast<juce::uint8> (0x33)));
        g.drawRoundedRectangle (clip.reduced (0.5f), 4.0f, 1.0f);
        for (const Grab side : { Grab::left, Grab::right })
        {
            const bool on = part == side;
            const float x = side == Grab::left ? clip.getX() : clip.getRight() - 3.0f;
            g.setColour (on ? colours::accent.withAlpha (static_cast<juce::uint8> (0xf2)) : colours::dim.withAlpha (static_cast<juce::uint8> (0x59)));
            g.fillRect (x, clip.getCentreY() - 14.0f, 3.0f, 28.0f);
        }
        g.setColour (part == Grab::move ? colours::accent.withAlpha (static_cast<juce::uint8> (0x1e)) : colours::text.withAlpha (static_cast<juce::uint8> (0x0c)));
        g.fillRect (clip.withHeight (18.0f).reduced (1.0f, 1.0f));
        const double length = pl.end - pl.start;
        const double from = pl.origin + pl.rate * pl.start, to = from + pl.rate * length;
        const bool trimmed = from > 0.001 || to < tp.seconds - 0.001;
        juce::String text;
        if (count > 1)
            text << tp.name << "   ";
        text << juce::String (pl.start, 2) << " s   " << juce::String (length, 2) << " s   x" << juce::String (pl.rate, 2);
        if (trimmed)
            text << "   trimmed " << juce::String (from, 2) << "-" << juce::String (to, 2) << " s";
        if (grabPiece == q && grab != Grab::none)
            text << (grab == Grab::move ? "   move" : trimming ? "   trim" : "   stretch");
        g.setFont (uiFont (type::least));
        g.setColour (colours::value);
        const auto x = removeArea (q);
        g.drawText (text, clip.withHeight (18.0f).withTrimmedLeft (8.0f).withTrimmedRight (x.isEmpty() ? 4.0f : 26.0f), juce::Justification::centredLeft,
                    true);
        if (! x.isEmpty() && onRemoveClip)
        {
            // (its x: brighter under the mouse)
            g.setColour (part == Grab::remove ? colours::accent.withAlpha (static_cast<juce::uint8> (0xf2)) : colours::dim.withAlpha (static_cast<juce::uint8> (0x80)));
            const auto r = x.reduced (3.5f);
            g.drawLine (r.getX(), r.getY(), r.getRight(), r.getBottom(), 1.2f);
            g.drawLine (r.getRight(), r.getY(), r.getX(), r.getBottom(), 1.2f);
        }
    }
}

void SampleView::setGpu (bool on)
{
    if (on == gpuMode)
        return;
    gpuMode = on;
    shown.clear();
    base.setVisible (! on);
    base.repaint();
    repaint();
}

juce::Rectangle<float> SampleView::gpuPlot() const
{
    return getLocalBounds().toFloat().withTrimmedLeft (44.0f + gsslayout::railWidth).withTrimmedTop (26.0f).withTrimmedRight (14.0f).withTrimmedBottom (12.0f);
}

juce::String semitonesText (float semitones)
{
    if (! std::isfinite (semitones))
        return "?";
    return semitones >= 9.95f || std::abs (semitones - std::round (semitones)) < 0.05f ? juce::String (juce::roundToInt (semitones)) : juce::String (semitones, 1);
}

void SampleView::setBands (const Bands& next)
{
    if (next == bandsShown)
        return;
    bandsShown = next;
    bandHover = -1;
    if (next.classic)
        railHover = -1;
    repaint();
}

juce::String SampleView::splitText() const
{
    if (overview == nullptr)
        return {};
    if (! bandsShown.classic)
        return juce::String (overview->layers) + " layers";
    if (bandsShown.count <= 1)
        return juce::String (juce::CharPointer_UTF8 ("Classic \xc2\xb7 1 band: the whole sound"));
    const juce::String width = semitonesText (bandsShown.semitones);
    return juce::String (juce::CharPointer_UTF8 ("Classic \xc2\xb7 ")) + juce::String (bandsShown.count) + juce::String (juce::CharPointer_UTF8 (" bands \xc2\xb7 "))
         + width + (width == "1" ? " semitone each" : " semitones each");
}

int SampleView::bandAt (juce::Point<float> p) const
{
    if (! gpuMode || overview == nullptr || thin() || ! bandsShown.classic || bandsShown.count <= 1 || ! (bandsShown.semitones > 0.0f))
        return -1;
    const auto plot = gpuPlot();
    if (p.x < plot.getX() - gsslayout::railWidth || p.x > plot.getX() - 2.0f || p.y < plot.getY() - 4.0f || p.y > plot.getBottom() + 4.0f)
        return -1;
    const float note = gssvis::yToNote (1.0f - (p.y - plot.getY()) / std::max (1.0f, plot.getHeight()));
    const double fromLowest = note - (69.0 + 12.0 * std::log2 (gss::ClassicBands::lowestHz / 440.0));
    const int i = static_cast<int> (std::lround (fromLowest / bandsShown.semitones));
    if (i < 0 || i >= bandsShown.count)
        return -1;
    // (only a band whose rung shows: its centre within the plot)
    const double centreNote = 69.0 + 12.0 * std::log2 (gss::ClassicBands::lowestHz / 440.0) + i * static_cast<double> (bandsShown.semitones);
    return centreNote >= gssvis::noteBottom && centreNote <= gssvis::noteTop ? i : -1;
}

int SampleView::layerAt (juce::Point<float> p) const
{
    if (! gpuMode || overview == nullptr || thin() || overview->layers <= 0 || bandsShown.classic)
        return -1;
    const auto plot = gpuPlot();
    if (p.x < plot.getX() - gsslayout::railWidth || p.x > plot.getX() - 2.0f || p.y < plot.getY() - 6.0f || p.y > plot.getBottom() + 6.0f)
        return -1;
    const int n = std::min (overview->layers, GssAudioProcessor::Playheads::maxLayers);
    const bool ranged = overview->layerLowNote.size() >= static_cast<std::size_t> (n) && overview->layerHighNote.size() == overview->layerLowNote.size();
    int best = -1;
    float nearest = 1.0e9f;
    for (int k = 0; k < n; ++k)
    {
        const float d = std::abs (p.x - (plot.getX() + gsslayout::railX (k, n)));
        if (d >= nearest)
            continue;
        if (ranged)
        {
            const float top = plot.getY() + plot.getHeight() * (1.0f - gssvis::noteToY (overview->layerHighNote[static_cast<std::size_t> (k)]));
            const float bottom = plot.getY() + plot.getHeight() * (1.0f - gssvis::noteToY (overview->layerLowNote[static_cast<std::size_t> (k)]));
            if (p.y < top - 8.0f || p.y > bottom + 8.0f)
                continue;
        }
        nearest = d;
        best = k;
    }
    const float gap = n > 1 ? std::abs (gsslayout::railX (1, n) - gsslayout::railX (0, n)) : 6.0f;
    return nearest <= std::max (3.0f, 0.5f * gap + 1.0f) ? best : -1;
}

juce::Rectangle<float> SampleView::pressArea() const
{
    return gpuMode ? gpuPlot() : plotArea().toFloat();
}

float SampleView::xAt (juce::Point<float> p) const
{
    const auto area = pressArea();
    return std::clamp ((p.x - area.getX()) / std::max (1.0f, area.getWidth()), 0.0f, 1.0f);
}

void SampleView::setAudition (const juce::String& noteName, float position)
{
    if (noteName == auditionName && std::abs (position - positionAt) < 1.0e-4f)
        return;
    auditionName = noteName;
    positionAt = position;
    if (pressing)
        repaint();
}

void SampleView::mouseMove (const juce::MouseEvent& e)
{
    int piece = -1;
    const Grab part = onClip ? clipPartAt (e.position, piece) : Grab::none;
    if (part != clipHover || piece != hoverPiece)
    {
        clipHover = part;
        hoverPiece = part != Grab::none ? piece : -1;
        setMouseCursor (part == Grab::move ? juce::MouseCursor::DraggingHandCursor
                        : part == Grab::remove ? juce::MouseCursor::PointingHandCursor
                        : part != Grab::none ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
    const bool over = overview != nullptr && ! thin() && pressArea().contains (e.position) && part == Grab::none;
    const float x = over ? xAt (e.position) : -1.0f;
    const int layer = layerAt (e.position);
    const int band = bandAt (e.position);
    if (x != hoverAt || layer != railHover || band != bandHover)
    {
        hoverAt = x;
        railHover = layer;
        bandHover = band;
        repaint();
    }
}

void SampleView::mouseExit (const juce::MouseEvent&)
{
    if (hoverAt >= 0.0f || railHover >= 0 || bandHover >= 0 || clipHover != Grab::none)
    {
        hoverAt = -1.0f;
        railHover = -1;
        bandHover = -1;
        clipHover = Grab::none;
        hoverPiece = -1;
        repaint();
    }
}

void SampleView::mouseDown (const juce::MouseEvent& e)
{
    if (onTitleClick && e.mods.isLeftButtonDown() && (thin() || e.position.y < 26.0f || overview == nullptr))  // (an empty window: anywhere)
    {
        onTitleClick (slot);
        return;
    }
    int piece = -1;
    if (onClip && e.mods.isLeftButtonDown() && ! e.mods.isPopupMenu())
        if (const Grab part = clipPartAt (e.position, piece); part != Grab::none && piece >= 0)
        {
            if (part == Grab::remove)
            {
                if (onRemoveClip)
                    onRemoveClip (slot + 2 * piece);
                hoverPiece = -1;
                clipHover = Grab::none;
                repaint();
                return;
            }
            grab = part;
            grabPiece = piece;
            trimming = e.mods.isAltDown() && part != Grab::move;
            dragFrom = trackShown;
            dragX = e.position.x;
            dragAt = (e.position.x - pressArea().getX()) * trackShown.timeline / std::max (1.0f, pressArea().getWidth());
            repaint();
            return;
        }
    if (overview == nullptr || thin() || ! pressArea().contains (e.position) || ! e.mods.isLeftButtonDown() || e.mods.isPopupMenu())
        return;
    pressing = true;
    hoverAt = xAt (e.position);
    if (onPress)
        onPress (slot, hoverAt);
    repaint();
}

void SampleView::mouseDrag (const juce::MouseEvent& e)
{
    if (grab != Grab::none)
    {
        if (onClip && grabPiece >= 0)
            onClip (slot + 2 * grabPiece, draggedClip (e.position.x));
        return;
    }
    if (! pressing)
        return;
    hoverAt = xAt (e.position);
    if (onDrag)
        onDrag (slot, hoverAt);
    repaint();
}

void SampleView::cancelPress()
{
    if (! pressing)
        return;
    pressing = false;
    if (onRelease)
        onRelease (slot);
    repaint();
}

void SampleView::visibilityChanged()
{
    if (! isShowing())
        cancelPress();
}

void SampleView::parentHierarchyChanged()
{
    if (! isShowing())
        cancelPress();
}

void SampleView::mouseUp (const juce::MouseEvent& e)
{
    if (grab != Grab::none)
    {
        grab = Grab::none;
        grabPiece = -1;
        mouseMove (e);
        repaint();
        return;
    }
    if (! pressing)
        return;
    pressing = false;
    if (onRelease)
        onRelease (slot);
    mouseMove (e);
    repaint();
}

// The position cursor's label (the line is the renderer's in GPU mode): while pressed, the note
// sounding and where; hovering, where and what a press does.
void SampleView::paintCursor (juce::Graphics& g)
{
    if (overview == nullptr || thin() || (hoverAt < 0.0f && ! pressing))
        return;
    const auto area = pressArea();
    const float at = pressing ? positionAt : hoverAt;
    const float x = area.getX() + area.getWidth() * at;
    if (! gpuMode)
    {
        g.setColour (colours::pointer.withAlpha (pressing ? 0.75f : 0.4f));
        g.fillRect (x - 0.5f, area.getY(), 1.0f, area.getHeight());
    }
    const juce::String seconds = juce::String (at * (trackShown.timeline > 0.0 ? trackShown.timeline : overview->seconds), 2) + " s";
    const bool right = x > area.getRight() - 220.0f;
    const auto line = [&] (float y, const juce::String& text, juce::Colour colour, float size) {
        g.setColour (colour);
        g.setFont (uiFont (size));
        const juce::Rectangle<float> r (right ? x - 228.0f : x + 8.0f, y, 220.0f, 14.0f);
        g.drawText (text, r, right ? juce::Justification::centredRight : juce::Justification::centredLeft);
    };
    if (pressing)
        line (area.getY() + 3.0f, juce::String (juce::CharPointer_UTF8 ("\xe2\x96\xb6 ")) + auditionName + "   " + seconds, colours::accent, type::least);
    else
    {
        line (area.getY() + 3.0f, seconds, colours::text, type::least);
        line (area.getY() + 18.0f, "Press to play here, drag to move", colours::dim, type::least);
    }
}

// GPU mode: the title along the top, the tonic's and the fifth's names by their lines (as the
// approved sample), the hint without a sample. All else is the renderer's.
void SampleView::paintGpuText (juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    const auto font = uiFont (type::note);
    if (thin())
    {
        // A strip: its hint (or what it is busy with, or what is wrong with it) on one line.
        const juce::String wrong = problemShown();
        g.setColour (wrong.isNotEmpty() ? colours::accent : colours::faint);
        g.setFont (uiFont (11.5f));
        g.drawText (busy ? status : wrong.isNotEmpty() ? wrong : hint, bounds.withTrimmedLeft (18).withTrimmedRight (14), juce::Justification::centredLeft);
        return;
    }
    if (overview == nullptr)
    {
        paintEmpty (g, bounds.reduced (margin), colours::dim, colours::accent, 15.0f);
        return;
    }
    juce::Rectangle<int> forTitle, forProblem;
    splitTitle (bounds.withTrimmedLeft (18).withTrimmedRight (16 + titleInset).withHeight (24).withY (4), font, forTitle, forProblem);
    g.setFont (font);
    g.setColour (colours::dim);
    g.drawText (juce::String (slot == 1 ? "B   " : "A   ") + overview->name + "   " + juce::String (overview->seconds, 1) + " s   " + splitText() + "   "
                    + overview->keyInfo,
                forTitle, juce::Justification::centredLeft, true);
    g.setColour (colours::accent);
    if (busy)
        g.drawText (status, bounds.withTrimmedRight (16 + titleInset).withHeight (24).withY (4), juce::Justification::centredRight, true);
    else if (! forProblem.isEmpty())
        g.drawText (problemShown(), forProblem, juce::Justification::centredRight, true);
    static const char* names[12] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const auto plot = gpuPlot();
    const int root = overview->keyShown.rootPc, fifth = (root + 7) % 12;
    for (int note = static_cast<int> (gssvis::noteBottom); note <= static_cast<int> (gssvis::noteTop); ++note)
    {
        const int pc = note % 12;
        if (pc != root && pc != fifth)
            continue;
        const float y = plot.getY() + plot.getHeight() * (1.0f - gssvis::noteToY (static_cast<float> (note)));
        g.setColour (pc == root ? colours::accent.withAlpha (static_cast<juce::uint8> (0xcc)) : colours::dim.withAlpha (static_cast<juce::uint8> (0x99)));
        g.drawText (juce::String (names[pc]) + juce::String (note / 12 - 1),
                    juce::Rectangle<float> (0.0f, y - 7.0f, plot.getX() - gsslayout::railWidth - 8.0f, 14.0f), juce::Justification::centredRight);
    }
    paintClip (g);
    // The hovered rail's layer, named over its top.
    if (railHover >= 0 && railHover < overview->layers)
    {
        const int n = std::min (overview->layers, GssAudioProcessor::Playheads::maxLayers);
        const bool ranged = overview->layerHighNote.size() > static_cast<std::size_t> (railHover);
        const float top = ranged ? plot.getY() + plot.getHeight() * (1.0f - gssvis::noteToY (overview->layerHighNote[static_cast<std::size_t> (railHover)]))
                                 : plot.getY();
        const float x = plot.getX() + gsslayout::railX (railHover, n);
        g.setFont (uiFont (type::least));
        g.setColour (colours::text);
        g.drawText ("Layer " + juce::String (railHover + 1), juce::Rectangle<float> (x - 40.0f, top - 19.0f, 80.0f, 14.0f), juce::Justification::centred);
    }
    // The hovered rung's band (Classic): its number and its own span (its centre +- half its
    // width; the lowest takes all below, the highest all above), just inside the plot by it.
    if (bandHover >= 0 && bandsShown.classic && bandHover < bandsShown.count)
    {
        gss::ClassicBands b;
        b.semitones = bandsShown.semitones;
        b.count = bandsShown.count;
        const double centre = b.centreHz (bandHover), half = std::exp2 (static_cast<double> (b.semitones) / 24.0);
        const auto hz = [] (double f) {
            return f >= 1000.0 ? juce::String (f / 1000.0, f >= 10000.0 ? 0 : 1) + "k" : juce::String (juce::roundToInt (f));
        };
        const float note = static_cast<float> (69.0 + 12.0 * std::log2 (centre / 440.0));
        const float y = std::clamp (plot.getY() + plot.getHeight() * (1.0f - gssvis::noteToY (note)), plot.getY() + 7.0f, plot.getBottom() - 7.0f);
        const juce::String span = bandHover == 0 ? "up to " + hz (centre * half)
                                : bandHover == b.count - 1 ? "from " + hz (centre / half)
                                                            : hz (centre / half) + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x93")) + hz (centre * half);
        g.setFont (uiFont (type::least));
        g.setColour (colours::text);
        g.drawText ("Band " + juce::String (bandHover + 1) + juce::String (juce::CharPointer_UTF8 ("  \xc2\xb7  ")) + span + " Hz",
                    juce::Rectangle<float> (plot.getX() + 6.0f, y - 7.0f, 220.0f, 14.0f), juce::Justification::centredLeft);
    }
    paintCursor (g);
}

void SampleView::paint (juce::Graphics& g)
{
    if (gpuMode)
    {
        paintGpuText (g);
        return;
    }
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (colours::panel);
    g.fillRoundedRectangle (bounds, 10.0f);
    g.setColour (hover ? colours::accent : colours::panelEdge);
    g.drawRoundedRectangle (bounds.reduced (hover ? 1.5f : 0.5f), 10.0f, hover ? 3.0f : 1.0f);
}

void SampleView::paintStatic (juce::Graphics& g)
{
    const auto plot = plotArea();
    const auto title = getLocalBounds().reduced (margin).removeFromTop (titleHeight);
    if (thin())
    {
        const juce::String wrong = problemShown();
        g.setColour (wrong.isNotEmpty() ? colours::accent : colours::dim);
        g.setFont (uiFont (12.0f));
        g.drawText (busy ? status : wrong.isNotEmpty() ? wrong : hint, getLocalBounds().withTrimmedLeft (18), juce::Justification::centredLeft);
        return;
    }
    if (overview == nullptr)
    {
        paintEmpty (g, getLocalBounds().reduced (margin), colours::dim, colours::accent, 16.0f);
        return;
    }
    juce::Rectangle<int> forTitle, forProblem;
    // (short of the owner's controls at the row's right, as in GPU mode)
    splitTitle (title.withTrimmedRight (titleInset), uiFont (13.0f), forTitle, forProblem);
    g.setFont (uiFont (13.0f));
    g.setColour (colours::text);
    g.drawText (juce::String (slot == 1 ? "B   " : "A   ") + overview->name + "   " + juce::String (overview->seconds, 1) + " s   " + splitText() + "   "
                    + overview->keyInfo,
                forTitle, juce::Justification::centredLeft);
    if (busy)
    {
        g.setColour (colours::accent);
        g.drawText (status, title, juce::Justification::centredRight);
    }
    else if (! forProblem.isEmpty())
    {
        // (in place of the legend: what is wrong matters more)
        g.setColour (colours::accent);
        g.drawText (problemShown(), forProblem, juce::Justification::centredRight, true);
    }
    else if (titleInset <= 0)
    {
        // A legend: a grain (filled, its read position), a tile (framed), an attack (a flash).
        auto legend = title.withTrimmedLeft (title.getWidth() - 250).toFloat();
        g.setFont (uiFont (type::least));
        const auto item = [&] (const juce::String& text, auto drawMark) {
            drawMark (legend.removeFromLeft (14.0f).reduced (1.0f, 3.0f));
            g.setColour (colours::dim);
            g.drawText (text, legend.removeFromLeft (68.0f), juce::Justification::centredLeft);
        };
        item ("grain", [&] (juce::Rectangle<float> r) {
            g.setColour (colours::accent.brighter (0.9f).withAlpha (0.6f));
            g.fillRect (r);
            g.setColour (colours::core);
            g.fillRect (r.withWidth (1.5f).translated (r.getWidth() * 0.6f, 0.0f));
        });
        item ("tile", [&] (juce::Rectangle<float> r) {
            g.setColour (colours::accent.brighter (1.1f));
            g.drawRect (r, 1.0f);
        });
        item ("attack", [&] (juce::Rectangle<float> r) {
            g.setColour (colours::attack);
            g.fillRect (r.withSizeKeepingCentre (3.0f, r.getHeight()));
        });
    }

    // The waveform: its outline, maxima along the top, minima back along the bottom.
    constexpr int columns = GssAudioProcessor::Overview::columns;
    // (the tracks: within its clip, the part of the sample it shows; a track's further samples
    // as outlines in theirs)
    const int firstPiece = std::max (0, trackShown.first());
    const TrackPiece& lead = trackShown.pieces[static_cast<std::size_t> (firstPiece)];
    for (int q = 0; q < gss::maxPieces; ++q)
    {
        const TrackPiece& tp = trackShown.pieces[static_cast<std::size_t> (q)];
        const auto area = clipArea (q);
        if (q == firstPiece || area.isEmpty() || tp.overview == nullptr || tp.overview->waveMax.empty() || ! (tp.seconds > 0.0))
            continue;
        const int n = static_cast<int> (std::min (tp.overview->waveMax.size(), tp.overview->waveMin.size()));
        const double a0 = std::clamp ((tp.place.origin + tp.place.rate * tp.place.start) / tp.seconds, 0.0, 1.0);
        const double a1 = std::clamp ((tp.place.origin + tp.place.rate * tp.place.end) / tp.seconds, a0, 1.0);
        const auto w = juce::Rectangle<float> (area.getX(), static_cast<float> (plot.getY()), area.getWidth(), static_cast<float> (waveRoom()));
        juce::Path p;
        const int px = std::max (1, juce::roundToInt (area.getWidth()));
        for (int x = 0; x <= px; ++x)
        {
            const int c = std::clamp (static_cast<int> ((a0 + (a1 - a0) * x / px) * n), 0, n - 1);
            const float y = w.getCentreY() - tp.overview->waveMax[static_cast<std::size_t> (c)] * w.getHeight() * 0.5f;
            if (x == 0)
                p.startNewSubPath (w.getX() + static_cast<float> (x), y);
            else
                p.lineTo (w.getX() + static_cast<float> (x), y);
        }
        for (int x = px; x >= 0; --x)
        {
            const int c = std::clamp (static_cast<int> ((a0 + (a1 - a0) * x / px) * n), 0, n - 1);
            p.lineTo (w.getX() + static_cast<float> (x), w.getCentreY() - tp.overview->waveMin[static_cast<std::size_t> (c)] * w.getHeight() * 0.5f);
        }
        p.closeSubPath();
        g.setColour (colours::dim.withAlpha (0.6f));
        g.fillPath (p);
    }
    const auto clipped = clipArea (firstPiece);
    const float clipX = clipped.isEmpty() ? static_cast<float> (plot.getX()) : clipped.getX();
    const float clipW = clipped.isEmpty() ? static_cast<float> (plot.getWidth()) : clipped.getWidth();
    const double shownFrom = trackShown.timeline > 0.0 && lead.seconds > 0.0
                                 ? std::clamp ((lead.place.origin + lead.place.rate * lead.place.start) / lead.seconds, 0.0, 1.0) : 0.0;
    const double shownTo = trackShown.timeline > 0.0 && lead.seconds > 0.0
                               ? std::clamp ((lead.place.origin + lead.place.rate * lead.place.end) / lead.seconds, shownFrom, 1.0) : 1.0;
    const auto wave = juce::Rectangle<float> (clipX, static_cast<float> (plot.getY()), clipW, static_cast<float> (waveRoom()));
    const float mid = wave.getCentreY(), half = wave.getHeight() / 2.0f;
    const int width = std::max (1, juce::roundToInt (clipW));
    const auto columnAt = [&] (int x) {
        return std::clamp (static_cast<int> ((shownFrom + (shownTo - shownFrom) * x / width) * columns), 0, columns - 1);
    };
    juce::Path outline;
    for (int x = 0; x <= width; ++x)
    {
        const int c = columnAt (x);
        const float px = wave.getX() + static_cast<float> (x), py = mid - overview->waveMax[static_cast<std::size_t> (c)] * half;
        if (x == 0)
            outline.startNewSubPath (px, py);
        else
            outline.lineTo (px, py);
    }
    for (int x = width; x >= 0; --x)
    {
        const int c = columnAt (x);
        outline.lineTo (wave.getX() + static_cast<float> (x), mid - overview->waveMin[static_cast<std::size_t> (c)] * half);
    }
    outline.closeSubPath();
    g.setColour (colours::dim.withAlpha (0.85f));
    g.fillPath (outline);

    // The layer rows (each its spectrum, stretched smoothly), their numbers.
    const auto rows = rowArea();
    const int layers = overview->layers;
    const float rowHeight = layers > 0 ? static_cast<float> (rows.getHeight()) / static_cast<float> (layers) : 0.0f;
    g.setImageResamplingQuality (juce::Graphics::mediumResamplingQuality);
    for (int k = 0; k < layers && k < static_cast<int> (levels.size()); ++k)
    {
        const float top = static_cast<float> (rows.getY()) + rowHeight * static_cast<float> (k);
        const auto& image = levels[static_cast<std::size_t> (k)];
        const int sx = std::min (image.getWidth() - 1, juce::roundToInt (shownFrom * image.getWidth()));
        const int sw = std::max (1, juce::roundToInt ((shownTo - shownFrom) * image.getWidth()));
        g.drawImage (image, juce::roundToInt (clipX), juce::roundToInt (top + 1.0f), juce::roundToInt (clipW), juce::roundToInt (rowHeight - 2.0f),
                     sx, 0, std::min (sw, image.getWidth() - sx), image.getHeight());
        g.setColour (colours::layer (k, layers));
        g.fillEllipse (static_cast<float> (margin) + 4.0f, top + rowHeight / 2.0f - 5.0f, 10.0f, 10.0f);
        g.setColour (colours::dim);
        g.setFont (uiFont (type::least));
        g.drawText (juce::String (k + 1), juce::Rectangle<float> (static_cast<float> (margin) + 16.0f, top, 14.0f, rowHeight),
                    juce::Justification::centredLeft);
    }

    // The time axis.
    const auto axis = plot.withTop (plot.getBottom() - axisHeight);
    const double length = trackShown.timeline > 0.0 ? trackShown.timeline : overview->seconds;
    const double step = length > 60.0 ? 10.0 : length > 20.0 ? 5.0 : length > 6.0 ? 1.0 : 0.5;
    g.setFont (uiFont (type::least));
    for (double t = 0.0; t <= length + 1e-9; t += step)
    {
        const float x = xOfTimeline (t);
        g.setColour (colours::panelEdge);
        g.fillRect (x - 0.5f, static_cast<float> (plot.getY()), 1.0f, static_cast<float> (axis.getY() - plot.getY()));
        g.setColour (colours::dim);
        g.drawText (juce::String (t, step < 1.0 ? 1 : 0) + " s",
                    juce::Rectangle<float> (x - 20.0f, static_cast<float> (axis.getY()), 40.0f, static_cast<float> (axisHeight)),
                    juce::Justification::centred);
    }
}

void SampleView::paintOverChildren (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    if (overview != nullptr && ! gpuMode)
    {
        paintParticles (g);
        // Each layer's playhead on its row (its spray as a band; dimmed when muted), the main
        // one dashed across all rows (at Position while no note plays).
        const auto plot = plotArea();
        const auto rows = rowArea();
        const int layers = overview->layers;
        const float rowHeight = layers > 0 ? static_cast<float> (rows.getHeight()) / static_cast<float> (layers) : 0.0f;
        for (int k = 0; k < std::min (playheads.layers, layers); ++k)
        {
            const auto colour = colours::layer (k, layers);
            const float top = static_cast<float> (rows.getY()) + rowHeight * static_cast<float> (k);
            const float alpha = playheads.gain[k] > 0.0f ? 1.0f : 0.3f;
            const float left = xOfTimeline (playheads.at[k] - playheads.spray[k]), right = xOfTimeline (playheads.at[k] + playheads.spray[k]);
            const auto band = juce::Rectangle<float> (left, top + 2.0f, std::max (2.0f, right - left), rowHeight - 4.0f);
            g.setColour (colour.brighter (0.9f).withAlpha (0.12f * alpha));
            g.fillRoundedRectangle (band, 3.0f);
            g.setColour (colour.brighter (1.2f).withAlpha (0.55f * alpha));
            g.drawRoundedRectangle (band, 3.0f, 1.0f);
            g.setColour (colour.brighter (0.6f).withAlpha (alpha));
            g.fillRect (xOfTimeline (playheads.at[k]) - 1.5f, top + 1.0f, 3.0f, rowHeight - 2.0f);
        }
        const float mainX = xOfTimeline (playheads.layers > 0 ? playheads.main : std::max (0.0, resting));
        const float dash[] { 4.0f, 3.0f };
        g.setColour (colours::text.withAlpha (playheads.layers > 0 ? 0.9f : 0.45f));
        g.drawDashedLine (juce::Line<float> (mainX, static_cast<float> (plot.getY()), mainX, static_cast<float> (rows.getBottom())), dash, 2, 1.5f);
        juce::Path marker;
        marker.addTriangle (mainX - 5.0f, static_cast<float> (plot.getY()) - 7.0f, mainX + 5.0f, static_cast<float> (plot.getY()) - 7.0f, mainX,
                            static_cast<float> (plot.getY()));
        g.fillPath (marker);
    }
    if (! gpuMode)
    {
        paintClip (g);
        paintCursor (g);
    }
    if (hover)
    {
        g.setColour (colours::background.withAlpha (0.6f));
        g.fillRoundedRectangle (bounds.reduced (3.0f), 9.0f);
        g.setColour (colours::accent);
        g.setFont (uiFont (18.0f));
        g.drawText ("Release to load", getLocalBounds(), juce::Justification::centred);
    }
}

void CurveView::setBands (int count, float semitones)
{
    if (count == bandCount && semitones == bandSemitones)
        return;
    bandCount = count;
    bandSemitones = semitones;
    repaint();
}

void CurveView::setCurve (const gss::Curve& next, bool overFrequency, int layers, const juce::String& meaning)
{
    if (next == curve && overFrequency == frequency && layers == numLayers && meaning == meaningText)
        return;
    curve = next;
    frequency = overFrequency;
    numLayers = std::max (2, layers);
    meaningText = meaning;
    repaint();
}

juce::Rectangle<float> CurveView::plot() const
{
    return getLocalBounds().toFloat().withTrimmedLeft (8.0f).withTrimmedRight (8.0f).withTrimmedTop (16.0f).withTrimmedBottom (18.0f);
}

juce::Point<float> CurveView::toScreen (float x, float y) const
{
    const auto r = plot();
    return { r.getX() + x * r.getWidth(), r.getCentreY() - y * r.getHeight() * 0.5f };
}

juce::Point<float> CurveView::fromScreen (juce::Point<float> p) const
{
    const auto r = plot();
    return { std::clamp ((p.x - r.getX()) / std::max (1.0f, r.getWidth()), 0.0f, 1.0f),
             std::clamp ((r.getCentreY() - p.y) / std::max (1.0f, r.getHeight() * 0.5f), -1.0f, 1.0f) };
}

std::vector<juce::Point<float>> CurveView::points() const
{
    std::vector<juce::Point<float>> out;
    for (int i = 0; i < std::clamp (curve.numPoints, 0, gss::Curve::maxPoints); ++i)
        out.push_back ({ curve.x[static_cast<std::size_t> (i)], curve.y[static_cast<std::size_t> (i)] });
    return out;
}

int CurveView::pointAt (juce::Point<float> screen) const
{
    const auto list = points();
    for (std::size_t i = 0; i < list.size(); ++i)
        if (toScreen (list[i].x, list[i].y).getDistanceFrom (screen) < 7.0f)
            return static_cast<int> (i);
    return -1;
}

void CurveView::send (std::vector<juce::Point<float>> next)
{
    std::stable_sort (next.begin(), next.end(), [] (auto a, auto b) { return a.x < b.x; });
    if (next.size() > static_cast<std::size_t> (gss::Curve::maxPoints))
        next.resize (static_cast<std::size_t> (gss::Curve::maxPoints));
    curve.numPoints = static_cast<int> (next.size());
    for (std::size_t i = 0; i < next.size(); ++i)
    {
        curve.x[i] = next[i].x;
        curve.y[i] = next[i].y;
    }
    repaint();
    if (onPointsChanged)
        onPointsChanged (std::move (next));
}

void CurveView::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        dragging = -1;
        send ({});  // back to tilt and bend
        return;
    }
    dragging = pointAt (e.position);
    if (dragging < 0 && curve.numPoints < gss::Curve::maxPoints)
    {
        auto list = points();
        const auto p = fromScreen (e.position);
        list.push_back (p);
        send (list);
        dragging = pointAt (toScreen (p.x, p.y));
    }
}

void CurveView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging < 0)
        return;
    auto list = points();
    if (dragging >= static_cast<int> (list.size()))
        return;
    const auto p = fromScreen (e.position);
    list[static_cast<std::size_t> (dragging)] = p;
    send (list);
    dragging = pointAt (toScreen (p.x, p.y));  // (its place in the sorted list)
}

void CurveView::mouseUp (const juce::MouseEvent&)
{
    dragging = -1;
}

void CurveView::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int i = pointAt (e.position);
    if (i < 0)
        return;
    auto list = points();
    list.erase (list.begin() + i);
    dragging = -1;
    send (list);
}

void CurveView::paint (juce::Graphics& g)
{
    const auto r = plot();
    g.setColour (colours::background.withAlpha (0.6f));
    g.fillRoundedRectangle (r, 4.0f);
    g.setFont (uiFont (type::least));
    // The axis: octaves of C (Classic) or the layers.
    if (frequency)
    {
        for (int octave = 1; octave <= 9; ++octave)
        {
            const double hz = 32.703 * std::exp2 (octave - 1);
            if (hz < gss::curveLowHz || hz > gss::curveHighHz)
                continue;
            const auto at = toScreen (gss::frequencyToCurveX (hz), 0.0f);
            g.setColour (colours::panelEdge);
            g.drawVerticalLine (juce::roundToInt (at.x), r.getY(), r.getBottom());
            g.setColour (colours::dim);
            g.drawText ("C" + juce::String (octave), juce::Rectangle<float> (at.x - 14.0f, r.getBottom() + 2.0f, 28.0f, 14.0f),
                        juce::Justification::centred);
        }
        // Classic's bands: a faint tungsten line at each centre (fainter where they crowd).
        if (bandCount > 1 && bandSemitones > 0.0f)
        {
            gss::ClassicBands b;
            b.semitones = bandSemitones;
            b.count = bandCount;
            const float gap = r.getWidth() * bandSemitones / static_cast<float> (12.0 * std::log2 (gss::curveHighHz / gss::curveLowHz));
            g.setColour (colours::accent.withAlpha (gap < 5.0f ? 0.12f : 0.28f));
            for (int i = 0; i < bandCount; ++i)
            {
                const double hz = b.centreHz (i);
                if (hz < gss::curveLowHz || hz > gss::curveHighHz)
                    continue;
                g.fillRect (toScreen (gss::frequencyToCurveX (hz), 0.0f).x - 0.5f, r.getY() + 2.0f, 1.0f, r.getHeight() - 4.0f);
            }
        }
    }
    else
        for (int k = 0; k < numLayers; ++k)
        {
            const auto at = toScreen (static_cast<float> (k) / static_cast<float> (numLayers - 1), 0.0f);
            g.setColour (colours::layer (k, numLayers).withAlpha (0.5f));
            g.drawVerticalLine (juce::roundToInt (at.x), r.getY(), r.getBottom());
            g.setColour (colours::dim);
            g.drawText (juce::String (k + 1), juce::Rectangle<float> (at.x - 10.0f, r.getBottom() + 2.0f, 20.0f, 14.0f), juce::Justification::centred);
        }
    g.setColour (colours::panelEdge.brighter (0.3f));
    g.drawHorizontalLine (juce::roundToInt (r.getCentreY()), r.getX(), r.getRight());
    g.setColour (colours::dim);
    g.drawText (meaningText, getLocalBounds().toFloat().removeFromTop (15.0f).reduced (8.0f, 0.0f), juce::Justification::centredLeft);
    // The curve, and its breakpoints.
    juce::Path path;
    for (int i = 0; i <= 160; ++i)
    {
        const float x = static_cast<float> (i) / 160.0f;
        const auto p = toScreen (x, curve.at (x));
        if (i == 0)
            path.startNewSubPath (p);
        else
            path.lineTo (p);
    }
    g.setColour (colours::accent);
    g.strokePath (path, juce::PathStrokeType (2.0f));
    for (const auto& p : points())
    {
        const auto at = toScreen (p.x, p.y);
        g.setColour (colours::text);
        g.fillEllipse (at.x - 4.0f, at.y - 4.0f, 8.0f, 8.0f);
        g.setColour (colours::accent);
        g.drawEllipse (at.x - 4.0f, at.y - 4.0f, 8.0f, 8.0f, 1.5f);
    }
}

} // namespace gssui
