#pragma once
// The editor's small widgets (knobs, bars, toggles, choices, the tracks' overview, foldable sections),
// shared by the editor's source files. Private to the editor.

#include "plugin/PluginEditor.h"
#include "plugin/Layout.h"

#include <array>
#include <vector>

namespace gsseditor
{
using Apvts = juce::AudioProcessorValueTreeState;

// What a control is asked with the right button (2026-11-18: what moves it, EditorRoutes.cpp).
struct ControlAsked
{
    virtual ~ControlAsked() = default;
    virtual void controlAsked (juce::Slider&) = 0;
};
// A slider of the pages: the right button does not turn it, it asks whoever of its parents answers.
class Dial final : public juce::Slider
{
public:
    using juce::Slider::Slider;
    void mouseDown (const juce::MouseEvent& e) override
    {
        asking = e.mods.isPopupMenu();
        if (! asking)
        {
            juce::Slider::mouseDown (e);
            return;
        }
        for (auto* p = getParentComponent(); p != nullptr; p = p->getParentComponent())
            if (auto* asked = dynamic_cast<ControlAsked*> (p))
            {
                asked->controlAsked (*this);
                return;
            }
    }
    // (the press that asked: the slider knows nothing of it, so nothing of its drag, its release or
    // its second press either: it would turn from wherever its last real drag left off)
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! asking)
            juce::Slider::mouseDrag (e);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! asking)
            juce::Slider::mouseUp (e);
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! asking && ! e.mods.isPopupMenu())
            juce::Slider::mouseDoubleClick (e);
    }

private:
    bool asking = false;
};

// A knob: its ring, its name under it (as written), its value under that (2026-11-14: the type's
// sizes, Ui.h; a name's and a value's line 16 px each).
struct Knob
{
    static constexpr int lineHeight = 16;
    Dial slider { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
    juce::Label label;
    std::unique_ptr<Apvts::SliderAttachment> attachment;
    int valueHeight = lineHeight;
    juce::String paramId, name;

    void attach (juce::Component& parent, Apvts& state, const juce::String& id, const juce::String& name, juce::Colour colour,
                 int valueBoxHeight = lineHeight, const juce::String& tip = {})
    {
        valueHeight = valueBoxHeight > 0 ? std::max (lineHeight, valueBoxHeight) : 0;
        paramId = id;
        this->name = name;
        slider.setComponentID (id);
        label.setText (name, juce::dontSendNotification);
        label.setJustificationType (juce::Justification::centred);
        label.setFont (gssui::uiFont (gssui::type::name));
        label.setColour (juce::Label::textColourId, gssui::colours::dim);
        label.setBorderSize (juce::BorderSize<int> (0));
        label.setInterceptsMouseClicks (false, false);
        slider.setColour (juce::Slider::rotarySliderFillColourId, colour);
        slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);  // its own: the box is made before it has a parent
        slider.setColour (juce::Slider::textBoxTextColourId, gssui::colours::text);
        slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 74, valueHeight);
        slider.setTooltip (tip);
        attachment.reset();
        attachment = std::make_unique<Apvts::SliderAttachment> (state, id, slider);
        if (auto* p = dynamic_cast<juce::AudioParameterFloat*> (state.getParameter (id)); p != nullptr && p->getLabel().isNotEmpty())
            slider.setTextValueSuffix (" " + p->getLabel());
        parent.addAndMakeVisible (slider);
        parent.addAndMakeVisible (label);
        slider.lookAndFeelChanged();  // (its value box made again, now by the look its parent has)
    }
    // Its ring at the top of r, its name under it, its value at the bottom (stage 4: as the
    // approved mockup; the ring's area keeps the rest).
    void place (juce::Rectangle<int> r, int labelHeight = lineHeight)
    {
        const int gap = labelHeight > 0 ? lineHeight : 0;
        slider.getProperties().set ("gssLabelGap", gap);
        if (valueHeight > 0)
            slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, std::max (40, r.getWidth() + 8), valueHeight);
        else
            slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        slider.setBounds (r);
        label.setBounds (r.getX(), r.getBottom() - valueHeight - gap, r.getWidth(), gap);
        label.setVisible (gap > 0 && slider.isVisible());
    }
    // Stage 4's layout: by its ring's centre and radius (design px), its name and value under it;
    // `width`: the room its name and value have (0: 16 px more than its disc).
    void placeRing (float cx, float cy, float r, int labelHeight = lineHeight, int width = 0)
    {
        const int side = juce::roundToInt (2.0f * (r + 6.0f));
        const int gap = labelHeight > 0 ? lineHeight : 0;
        const int w = std::max (side, width > 0 ? width : side + 16);
        place ({ juce::roundToInt (cx) - w / 2, juce::roundToInt (cy) - side / 2, w, side + gap + valueHeight }, labelHeight);
    }
    // A compact knob (no value box): its value in its name's place while the mouse is over it.
    void showValueWhileHot()
    {
        if (valueHeight > 0)
            return;
        const juce::String text = slider.isMouseOverOrDragging() ? slider.getTextFromValue (slider.getValue()) : name;
        if (label.getText() != text)
            label.setText (text, juce::dontSendNotification);
    }
    void setActive (bool on)
    {
        slider.setEnabled (on);
        label.setAlpha (on ? 1.0f : 0.35f);
    }
};

// A horizontal slider: the value in a box to its right (none: the tooltip says it).
struct Bar
{
    Dial slider { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    std::unique_ptr<Apvts::SliderAttachment> attachment;

    void attach (juce::Component& parent, Apvts& state, const juce::String& id, juce::Colour colour, int valueWidth, const juce::String& tip = {})
    {
        slider.setColour (juce::Slider::trackColourId, colour.withAlpha (0.8f));
        slider.setColour (juce::Slider::thumbColourId, colour);
        slider.setColour (juce::Slider::backgroundColourId, gssui::colours::panelEdge);
        slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        slider.setColour (juce::Slider::textBoxTextColourId, gssui::colours::text);
        slider.setTextBoxStyle (valueWidth > 0 ? juce::Slider::TextBoxRight : juce::Slider::NoTextBox, false, valueWidth, 18);
        slider.setPopupDisplayEnabled (valueWidth <= 0, false, nullptr);
        slider.setTooltip (tip);
        slider.setComponentID (id);
        attachment.reset();
        attachment = std::make_unique<Apvts::SliderAttachment> (state, id, slider);
        if (auto* p = dynamic_cast<juce::AudioParameterFloat*> (state.getParameter (id)); p != nullptr && p->getLabel().isNotEmpty() && ! cell)
            slider.setTextValueSuffix (" " + p->getLabel());
        parent.addAndMakeVisible (slider);
        slider.lookAndFeelChanged();  // (its value box made again, now by the look its parent has)
    }
    // A table's cell (the layers'): a small fader, its value right of it without its unit (the
    // row's name and the tip say what it is); dragged from where it is (a press does not jump it).
    static constexpr int cellValueWidth = 46;
    void attachCell (juce::Component& parent, Apvts& state, const juce::String& id, juce::Colour colour, const juce::String& tip)
    {
        cell = true;
        slider.getProperties().set ("gssCell", true);
        slider.setSliderSnapsToMousePosition (false);
        attach (parent, state, id, colour, cellValueWidth, tip);
    }
    bool cell = false;
};

struct Toggle
{
    juce::ToggleButton button;
    std::unique_ptr<Apvts::ButtonAttachment> attachment;

    void attach (juce::Component& parent, Apvts& state, const juce::String& id, const juce::String& text, juce::Colour colour,
                 const juce::String& tip = {})
    {
        button.setButtonText (text);
        button.setTooltip (tip);
        button.setComponentID (id);
        button.setColour (juce::ToggleButton::tickColourId, colour);
        attachment = std::make_unique<Apvts::ButtonAttachment> (state, id, button);
        parent.addAndMakeVisible (button);
    }
};

struct Choice
{
    juce::ComboBox box;
    std::unique_ptr<Apvts::ComboBoxAttachment> attachment;

    void attach (juce::Component& parent, Apvts& state, const juce::String& id, const juce::String& tip = {})
    {
        if (auto* p = dynamic_cast<juce::AudioParameterChoice*> (state.getParameter (id)))
            box.addItemList (p->choices, 1);  // before the attachment: it selects among them
        box.setTooltip (tip);
        box.setComponentID (id);
        attachment = std::make_unique<Apvts::ComboBoxAttachment> (state, id, box);
        parent.addAndMakeVisible (box);
    }
};

inline juce::Label& caption (juce::Label& l, const juce::String& text, juce::Justification j = juce::Justification::centredRight)
{
    l.setText (text, juce::dontSendNotification);
    l.setFont (gssui::uiFont (gssui::type::name));
    l.setColour (juce::Label::textColourId, gssui::colours::dim);
    l.setBorderSize (juce::BorderSize<int> (0));
    l.setJustificationType (j);
    l.setInterceptsMouseClicks (false, false);
    return l;
}

// The look's switch (the top bar): a small disc, half of it filled; clicked: the other look.
class ThemeSwitch final : public juce::Component, public juce::SettableTooltipClient
{
public:
    ThemeSwitch()
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setTooltip ("Dark or light: for every project");
    }
    std::function<void()> onClick;
    void paint (juce::Graphics& g) override
    {
        const auto c = getLocalBounds().toFloat().getCentre();
        const float r = 6.0f;
        g.setColour (hover ? gssui::colours::text : gssui::colours::dim);
        g.drawEllipse (c.x - r, c.y - r, 2.0f * r, 2.0f * r, 1.3f);
        juce::Path half;
        half.addPieSegment (c.x - r, c.y - r, 2.0f * r, 2.0f * r, 0.0f, juce::MathConstants<float>::pi, 0.0f);
        g.fillPath (half);
    }
    void mouseEnter (const juce::MouseEvent&) override
    {
        hover = true;
        repaint();
    }
    void mouseExit (const juce::MouseEvent&) override
    {
        hover = false;
        repaint();
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (getLocalBounds().contains (e.getPosition()) && onClick)
            onClick();
    }

private:
    bool hover = false;
};

// A link's range in the list (the macro at 0 % to 100 %), and where the macro has it now.
struct RangeBar final : public juce::Component
{
    float from = 0.0f, to = 1.0f, now = 0.0f;
    void paint (juce::Graphics& g) override
    {
        const float w = static_cast<float> (getWidth()) - 8.0f, cy = static_cast<float> (getHeight()) * 0.5f, lo = std::min (from, to), hi = std::max (from, to);
        for (float px = 0.0f; px <= w; px += 3.0f)
        {
            const float u = px / std::max (1.0f, w);
            g.setColour (u >= lo - 1.0e-3f && u <= hi + 1.0e-3f ? gssui::colours::accent.withAlpha (0.6f) : gssui::colours::dust.withAlpha (0.16f));
            g.fillRect (4.0f + px - 0.6f, cy - 0.6f, 1.2f, 1.2f);
        }
        const float nx = 4.0f + std::clamp (now, 0.0f, 1.0f) * w;
        g.setColour (gssui::colours::accent);
        g.fillEllipse (nx - 2.4f, cy - 2.4f, 4.8f, 4.8f);
        // (which end is the macro's 0 %: a small tick)
        g.fillRect (4.0f + from * w - 0.5f, cy - 5.0f, 1.0f, 4.0f);
    }
};

// The band of the linking (the top bar's middle, lit): which macro, what to do, the macro itself to
// try it, how many it holds, Done.
class LinkBanner final : public juce::Component
{
public:
    LinkBanner()
    {
        tryIt.setSliderStyle (juce::Slider::LinearHorizontal);
        tryIt.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        tryIt.setTooltip ("The macro itself: move it to hear what it holds");
        addAndMakeVisible (tryIt);
        done.setTooltip ("The linking done");
        addAndMakeVisible (done);
    }
    juce::String said, hint, count;
    bool routing = false;  // (a source being routed, 2026-11-18: no macro to try)
    juce::Slider tryIt;
    std::unique_ptr<Apvts::SliderAttachment> tryAttachment;
    juce::TextButton done { "Done" };
    void paint (juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        g.setColour (gssui::colours::panel);
        g.fillRoundedRectangle (b, 10.0f);
        g.setColour (gssui::colours::accent);
        g.drawRoundedRectangle (b.reduced (0.75f), 10.0f, 1.5f);
        const auto bold = gssui::uiFont (gssui::type::name, true);
        g.setFont (bold);
        g.drawText (said, b.withTrimmedLeft (14.0f), juce::Justification::centredLeft, false);
        const float after = 14.0f + juce::GlyphArrangement::getStringWidth (bold, said) + 16.0f;
        g.setFont (gssui::uiFont (gssui::type::note));
        g.setColour (gssui::colours::dim);
        const float hintEnd = routing ? static_cast<float> (tryIt.getRight()) : static_cast<float> (tryIt.getX()) - 44.0f;
        g.drawText (hint, juce::Rectangle<float> (after, 0.0f, hintEnd - after, b.getHeight()), juce::Justification::centredLeft, true);
        if (! routing)
            g.drawText ("Try", juce::Rectangle<float> (static_cast<float> (tryIt.getX()) - 36.0f, 0.0f, 30.0f, b.getHeight()), juce::Justification::centredRight, false);
        g.setColour (gssui::colours::text);
        g.setFont (bold);
        g.drawText (count, juce::Rectangle<float> (static_cast<float> (tryIt.getRight()) + 6.0f, 0.0f, 46.0f, b.getHeight()), juce::Justification::centredRight, false);
    }
    void resized() override
    {
        done.setBounds (getWidth() - 66, 5, 58, getHeight() - 10);
        tryIt.setBounds (getWidth() - 66 - 60 - 110, 7, 110, getHeight() - 14);
    }
};

inline const juce::StringArray audioExtensions { "wav", "aif", "aiff", "flac", "mp3" };

// A page's section (stage 4, the approved mockup): its header row (headings in small capitals,
// each with a hairline to its end; a chevron when it folds, and, folded, a summary line) and its
// body (the controls), clipped to the section as it folds and fading with it. Controls of the
// header row itself (they stay when folded) are the section's own children.
// (2026-11-25, the user: "the macros always at the bottom, to link and let go at any time";
// docs/art/macro_bar.html) The macros' bar under every page (Pro): a rule along its top, MACROS and
// the macros' presets at its left, a cell a macro (its knob, name, value, Link key and count). It
// says which macro's cell the mouse is over (its parts' moves too): -1 none.
class MacroBar final : public juce::Component
{
public:
    static constexpr int cellLeft = 104, cellWidth = 132;  // (the last clear of the window's resizing corner)
    MacroBar() { addMouseListener (this, true); }
    std::function<void (int macro)> onHover;
    int cellAt (int x) const noexcept
    {
        const int k = (x - cellLeft) / cellWidth;
        return x >= cellLeft && k < 8 ? k : -1;
    }
    void paint (juce::Graphics& g) override
    {
        g.setColour (gssui::colours::panelEdge);
        g.fillRect (24.0f, 0.0f, 1152.0f, 1.0f);
        if (hovered >= 0)  // (the cell under the mouse: its controls lit on the page)
        {
            g.setColour (gssui::colours::menuHighlight.withAlpha (0.7f));
            g.fillRoundedRectangle (juce::Rectangle<float> (static_cast<float> (cellLeft + cellWidth * hovered) - 4.0f, 5.0f, static_cast<float> (cellWidth) - 2.0f, 50.0f), 8.0f);
        }
        g.setFont (gssui::LookAndFeel::capsFont (gssui::type::head, true));
        g.setColour (gssui::colours::dim);
        g.drawText ("MACROS", juce::Rectangle<float> (24.0f, 10.0f, 80.0f, 20.0f), juce::Justification::centredLeft);
    }
    void mouseMove (const juce::MouseEvent& e) override { hover (e); }
    void mouseEnter (const juce::MouseEvent& e) override { hover (e); }
    void mouseUp (const juce::MouseEvent& e) override { hover (e); }
    // (none lit, as when the mouse leaves: a menu opened over it, another page)
    void clearHover() { setHovered (-1); }
    void mouseExit (const juce::MouseEvent&) override
    {
        if (! getLocalBounds().contains (getMouseXYRelative()))
            setHovered (-1);
    }

private:
    int hovered = -1;
    void hover (const juce::MouseEvent& e)
    {
        if (e.mods.isAnyMouseButtonDown())
            return;  // (a knob being turned keeps its own cell lit, wherever the drag goes)
        setHovered (cellAt (e.getEventRelativeTo (this).getPosition().x));
    }
    void setHovered (int k)
    {
        if (k == hovered)
            return;
        hovered = k;
        repaint();
        if (onHover)
            onHover (k);
    }
};

// (2026-11-26, docs/art/harmony_main.html) The chord as it comes in: the twelve pitch classes, C
// to B, a bead each, lit while the chord input holds it, ringed while it is the note played, a thin
// ring round those of the key; its name under it.
class ChordDots final : public juce::Component
{
public:
    void show (std::uint16_t chordPcs, int playedPc, std::uint16_t keyPcs)
    {
        chordPcs = static_cast<std::uint16_t> (chordPcs & 0x0fffu);
        keyPcs = static_cast<std::uint16_t> (keyPcs & 0x0fffu);
        if (chordPcs == chord && playedPc == played && keyPcs == key)
            return;
        chord = chordPcs;
        played = playedPc;
        key = keyPcs;
        repaint();
    }
    std::uint16_t chordShown() const noexcept { return chord; }
    int playedShown() const noexcept { return played; }
    void paint (juce::Graphics& g) override
    {
        static const char* const names[] { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
        const float step = static_cast<float> (getWidth()) / 12.0f, cy = 8.0f, r = 6.0f;
        g.setFont (gssui::uiFont (gssui::type::least));
        for (int pc = 0; pc < 12; ++pc)
        {
            const float cx = step * (static_cast<float> (pc) + 0.5f);
            const bool lit = ((chord >> pc) & 1u) != 0u, inKey = ((key >> pc) & 1u) != 0u;
            if (lit)
            {
                const auto light = gssui::colours::accent;
                g.setGradientFill (juce::ColourGradient (light.withAlpha (0.55f), cx, cy, light.withAlpha (0.0f), cx + r + 5.0f, cy, true));
                g.fillEllipse (cx - r - 5.0f, cy - r - 5.0f, 2.0f * (r + 5.0f), 2.0f * (r + 5.0f));
                g.setGradientFill (juce::ColourGradient (gssui::colours::core, cx - 1.5f, cy - 2.0f, light, cx + r, cy + r, true));
            }
            else
                g.setGradientFill (juce::ColourGradient (gssui::colours::beadHi, cx - 1.5f, cy - 2.0f, gssui::colours::beadLo, cx + r, cy + r, true));
            g.fillEllipse (cx - r, cy - r, 2.0f * r, 2.0f * r);
            if (inKey && ! lit)
            {
                g.setColour (gssui::colours::ash.withAlpha (0.8f));
                g.drawEllipse (cx - r - 0.5f, cy - r - 0.5f, 2.0f * r + 1.0f, 2.0f * r + 1.0f, 0.8f);
            }
            if (pc == played)
            {
                g.setColour (gssui::colours::accent);
                g.drawEllipse (cx - r - 2.5f, cy - r - 2.5f, 2.0f * r + 5.0f, 2.0f * r + 5.0f, 1.3f);
            }
            g.setColour (lit || pc == played ? gssui::colours::text : gssui::colours::ash);
            g.drawText (names[pc], juce::Rectangle<float> (cx - step * 0.5f, cy + r + 3.0f, step, 14.0f), juce::Justification::centred);
        }
    }

private:
    std::uint16_t chord = 0, key = 0;
    int played = -1;
};

// (2026-11-26) Under Snap: where it pulls to while To chord is on ("-> chord"), a word that opens
// HARMONY when clicked; lit while a chord comes in, quiet while none does.
class ChordTag final : public juce::Component, public juce::SettableTooltipClient
{
public:
    std::function<void()> onClick;
    void setLit (bool on)
    {
        if (on != lit)
        {
            lit = on;
            repaint();
        }
    }
    bool isLit() const noexcept { return lit; }
    void paint (juce::Graphics& g) override
    {
        const auto c = lit ? gssui::colours::accent : gssui::colours::ash;
        const float cy = static_cast<float> (getHeight()) * 0.5f;
        g.setColour (c);
        g.fillEllipse (2.0f, cy - 2.5f, 5.0f, 5.0f);
        g.setFont (gssui::uiFont (gssui::type::least));
        g.drawText (juce::String (juce::CharPointer_UTF8 ("\xe2\x86\x92 chord")), getLocalBounds().toFloat().withTrimmedLeft (11.0f), juce::Justification::centredLeft);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (onClick && getLocalBounds().contains (e.getPosition()))
            onClick();
    }

private:
    bool lit = false;
};

class Section final : public juce::Component
{
public:
    struct Heading
    {
        juce::String title;
        float x = 24.0f, end = 1176.0f;
        float hairFrom = -1.0f;  // where its hairline starts (after the header row's controls), else after its title
    };
    Section (std::vector<Heading> headings, bool foldable) : heads (std::move (headings)), folds (foldable)
    {
        addAndMakeVisible (body);
        body.setInterceptsMouseClicks (false, true);
        setInterceptsMouseClicks (true, true);
    }
    juce::Component body;
    std::function<void()> onToggle;
    std::function<juce::String()> summary;
    std::function<void (juce::Graphics&, float)> paintFolded;  // (the layers' lamps; its alpha)
    std::function<void (juce::Graphics&, float)> paintOpen;    // (under the body: the open layers' lamps; its alpha)
    std::vector<Heading> heads;

    void setOpenness (float e)
    {
        if (std::abs (std::clamp (e, 0.0f, 1.0f) - openness) < 1.0e-5f && body.isVisible() == (openness > 0.002f))
            return;
        openness = std::clamp (e, 0.0f, 1.0f);
        body.setAlpha (openness);
        body.setVisible (openness > 0.002f);
        repaint();
    }
    float getOpenness() const noexcept { return openness; }
    bool foldable() const noexcept { return folds; }
    void setBodyHeight (int h) { body.setBounds (0, 0, 1200, h); }

    void paint (juce::Graphics& g) override
    {
        const auto font = gssui::LookAndFeel::capsFont (gssui::type::head, true);
        for (std::size_t i = 0; i < heads.size(); ++i)
        {
            const auto& h = heads[i];
            float x = h.x;
            const bool first = i == 0;
            if (folds && first)
            {
                juce::Path chevron;
                chevron.startNewSubPath (-2.0f, -3.5f);
                chevron.lineTo (1.8f, 0.0f);
                chevron.lineTo (-2.0f, 3.5f);
                chevron.applyTransform (juce::AffineTransform::rotation (openness * juce::MathConstants<float>::halfPi).translated (x + 4.0f, 10.0f));
                g.setColour (hover ? gssui::colours::text : gssui::colours::dim);
                g.strokePath (chevron, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                x += 15.0f;
            }
            g.setFont (font);
            g.setColour (folds && first && hover ? gssui::colours::text : gssui::colours::dim);
            g.drawText (h.title, juce::Rectangle<float> (x, 0.0f, 400.0f, 20.0f), juce::Justification::centredLeft);
            const float w = juce::GlyphArrangement::getStringWidth (font, h.title);
            if (first)
                titleEnd = x + w;
            const float from = h.hairFrom > 0.0f ? h.hairFrom : x + w + 14.0f;
            const float shown = folds && first ? openness : 1.0f;  // (folded: the summary instead)
            if (h.end - from > 6.0f && shown > 0.0f)
            {
                g.setColour (gssui::colours::panelEdge.withMultipliedAlpha (shown));
                g.fillRect (from, 10.0f, h.end - from, 1.0f);
            }
        }
        if (paintOpen && openness > 0.001f)
            paintOpen (g, openness);
        if (folds && openness < 0.999f)
        {
            const float a = 1.0f - openness;
            if (paintFolded)
                paintFolded (g, a);
            if (summary)
            {
                const float from = heads.front().hairFrom > 0.0f ? heads.front().hairFrom : titleEnd + 18.0f;
                g.setFont (gssui::uiFont (gssui::type::note));
                g.setColour (gssui::colours::faint.withMultipliedAlpha (a));
                g.drawText (summary(), juce::Rectangle<float> (from, 0.0f, 1176.0f - from, 20.0f), juce::Justification::centredLeft, true);
            }
        }
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        const bool h = folds && titleArea().contains (e.position);
        if (h != hover)
        {
            hover = h;
            setMouseCursor (h ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }
    void mouseExit (const juce::MouseEvent&) override
    {
        hover = false;
        repaint();
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (folds && titleArea().contains (e.position) && onToggle)
            onToggle();
    }

private:
    bool folds = false, hover = false;
    float openness = 1.0f, titleEnd = 0.0f;
    juce::Rectangle<float> titleArea() const { return { heads.front().x - 5.0f, 0.0f, titleEnd - heads.front().x + 11.0f, 20.0f }; }
};
} // namespace gsseditor
