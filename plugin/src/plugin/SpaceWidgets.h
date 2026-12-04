#pragma once

// SPACE's and FX's controls (2026-11-09; docs/art/space_ui.html, second version, approved by the
// user: "对，做进插件"). One material (ART_DIRECTION §9):
// - what holds things is cut into it: a well (the strip's rail, a bay, a channel, an aperture);
// - what you press or turn is cast out of it: a key, a knob on its recessed collar, a resin cap
//   on a groove of beads;
// - light lives inside the resin, in the colour of what it belongs to: lit means on;
// - no outlines; sections by etched hairlines; a fine grain in the material.
// Off MAIN there is no glint band (2026-11-09), so these are drawn in software on both views (the
// GL draws nothing of them): every bead at one even level.

#include "plugin/Theme.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

namespace gssui
{
namespace mat
{
// (the theme's roles, by the names the material is drawn with)
inline constexpr Role paper { &Theme::text }, smoke { &Theme::dim }, ash { &Theme::ash }, value { &Theme::value }, quiet { &Theme::quiet }, sect { &Theme::sect };
inline constexpr Role tungsten { &Theme::accent }, daylight { &Theme::daylight }, candle { &Theme::candle }, mist { &Theme::mist };

// Letter-spaced text: `spacing` px between the letters at `size`.
juce::Font font (float size, float spacing = 0.2f, bool bold = false);
float widthOf (const juce::Font& f, const juce::String& text);

// The materials.
void well (juce::Graphics&, juce::Rectangle<float> r, float radius);                                  // cut in
void bay (juce::Graphics&, juce::Rectangle<float> r, float lit, juce::Colour light);                  // a card cut in; lit, its light rising from its foot
void aperture (juce::Graphics&, juce::Rectangle<float> r, float on, float hot, juce::Colour light);  // a window cut deep; chosen, light at its edges
void key (juce::Graphics&, juce::Rectangle<float> r, float radius, float lit, float hot, juce::Colour light, bool small = false);  // cast out
void grain (juce::Graphics&, juce::Rectangle<float> r, float radius, float opacity);
// A glass bead in its socket: lit in its colour, off a dark one, soloed a tungsten ring round it.
void bead (juce::Graphics&, juce::Point<float> at, juce::Colour light, float lit, bool off, bool solo, float r = 3.3f);
void glow (juce::Graphics&, juce::Point<float> at, juce::Colour light, float alpha, float r);  // a soft light
// A line of beads in its groove, a resin cap where its value is (u 0..1), the light in the cap.
void bar (juce::Graphics&, float x0, float x1, float y, float u, juce::Colour light, bool bipolar, float dim, float hot);
// A resin knob on its collar (r: the collar's), the beads in its groove, the light in its body.
void knob (juce::Graphics&, juce::Point<float> c, float r, float u, juce::Colour light, bool bipolar, float dim, float hot);
void etchV (juce::Graphics&, float x, float y0, float y1);
// A section's head: its name, an etched line to the end, a quiet word at its right.
void section (juce::Graphics&, juce::Rectangle<float> row, const juce::String& label, const juce::String& right = {});
// Words: "0 %", "+40 %", a minus sign; Centre, L 40 %, R 40 %.
juce::String pct (float fraction, bool signedToo = false);
juce::String panText (float fraction);
} // namespace mat

// What a control changes: its value 0..1 (normalised), a gesture round a change, its words.
struct Value
{
    juce::String id;  // (a parameter's: its id; 2026-11-18, what the routes find a control by)
    std::function<float()> get;
    std::function<void (float)> set;  // (within a gesture)
    std::function<void()> begin, end;
    std::function<juce::String (float)> text;  // its words for a value (0..1)
    float fallback = 0.0f;                     // a double click (0..1)
    bool bipolar = false;
    std::function<int()> heldBy;               // the macro holding it (-1: none): not turned by hand, it moves with the macro
};
// The linking of a macro (2026-11-14, docs/art/macro_link.html): the macro being linked (-1: none),
// and what a control tells while it is turned (its parameter; where it is, 0..1 of its range).
struct MacroLinking
{
    int macro = -1;
    std::function<void (const juce::String& id)> began, ended;
    std::function<void (const juce::String& id, float place)> moved;
};
// A parameter's (its words: the parameter's own, or `words` of its real value).
Value valueOf (juce::RangedAudioParameter& p, std::function<juce::String (float real)> words = {});
// A whole gesture: one change.
void setOnce (juce::RangedAudioParameter& p, float real);

// A control: dimmed while it does nothing (live false); its light's colour; the owner's tick.
class Widget : public juce::Component, public juce::SettableTooltipClient
{
public:
    std::function<bool()> live;
    std::function<juce::Colour()> colour;
    // (repaints when what it shows has changed, eases its hover; a moving picture's next frame
    // when `animate`)
    virtual void sync (double now, bool animate, bool states);  // (states: what it shows compared, 15 times a second)
    float hot = 0.0f;
    juce::String shownForTests() const { return shown; }  // (what it last drew: its state)

protected:
    bool isLive() const { return ! live || live(); }
    juce::Colour light() const { return colour ? colour() : mat::tungsten; }
    float dim() const { return isLive() ? 1.0f : 0.32f; }
    bool dragging = false;
    juce::String shown;  // (what it showed: repainted when it changes)
    virtual juce::String state() const { return {}; }
};

// A knob: its collar at the top (centre, radius), its name, its value, a line under them.
class KnobWidget final : public Widget
{
public:
    KnobWidget (Value v, juce::Point<float> centre, float radius, const juce::String& name, std::function<juce::String()> sub = {}, float subWidth = 150.0f);
    ~KnobWidget() override;  // (a drag under way: its gesture ended)
    std::function<void()> onTouch;  // (grabbed: its effect switched on)
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool hitTest (int x, int y) override;
    Value value;
    juce::Point<float> centre() const noexcept { return c; }  // (the editor's px)

private:
    juce::String state() const override;
    juce::Point<float> c;
    float r, subW;
    juce::String name;
    std::function<juce::String()> sub;
    float from = 0.0f, startY = 0.0f;
};

// A bar: its name over its left end, its value over its right, the groove, a line under it.
class BarWidget final : public Widget
{
public:
    BarWidget (Value v, float x, float y, float width, const juce::String& name, std::function<juce::String()> sub = {});
    ~BarWidget() override;
    std::function<void()> onTouch;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    bool hitTest (int x, int y) override;
    Value value;
    // (a read-out only: no hand on it, no cap; its value as a light)
    bool readOnly = false;
    bool valueBeside = false;  // (its value at its right, in its row: a read-out's)
    // In a row (2026-11-14, the column's): its name left of the groove on the groove's line (in
    // nameWidth px), its value right of it, then its line (in noteWidth px, if it has one).
    void asRow (float nameWidth = 78.0f, float noteWidth = 0.0f);
    juce::Point<float> groove() const noexcept { return { x0 + 0.5f * w, y0 }; }  // (its middle, the editor's px)
    float grooveLeft() const noexcept { return x0; }   // (its parent's px, as groove(); 2026-11-18: what a route makes of it is drawn under it)
    float grooveWidth() const noexcept { return w; }

private:
    juce::String state() const override;
    float x0, y0, w;
    juce::String name;
    std::function<juce::String()> sub;
    float from = 0.0f, startX = 0.0f;
    float rowName = 0.0f, rowNote = 0.0f;  // (in a row: its name's and its line's widths)
};

// Choices: a channel cut in, the chosen one a key in it, lit; in a row or a column (its width).
class SegWidget final : public Widget
{
public:
    struct Item
    {
        juce::String label, tip;
    };
    SegWidget (juce::Point<float> at, std::vector<Item> items, std::function<int()> get, std::function<void (int)> set, bool vertical = false,
               float width = 0.0f, bool wrap = false);
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    juce::String getTooltip() override;

private:
    juce::String state() const override;
    int itemAt (juce::Point<float> p) const;
    std::vector<Item> items;
    std::vector<juce::Rectangle<float>> areas;  // (local)
    std::function<int()> get;
    std::function<void (int)> set;
    int over = -1;
};

// A switch: a glass bead in its socket, lit when on.
class PowerWidget final : public Widget
{
public:
    PowerWidget (juce::Point<float> centre, std::function<bool()> get, std::function<void (bool)> set, bool big = false);
    void paint (juce::Graphics&) override;
    // A stroke: pressed it switches; dragged on across its neighbours of the same group (and the
    // same parent) they take the state it took, one stroke for a whole row of them.
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    int strokeGroup = 0;  // (a stroke stays among its own: the matrix's beads 1, the others 0)

private:
    juce::String state() const override;
    void switchTo (bool on);
    std::function<bool()> get;
    std::function<void (bool)> set;
    bool big;
    bool stroking = false, strokeTarget = false;
    juce::Point<float> strokeLast;  // (in the parent's numbers)
};

// A key: cast out, its words; lit from inside when on.
class KeyWidget final : public Widget
{
public:
    KeyWidget (juce::Rectangle<float> r, float radius, std::function<juce::String()> words, std::function<void()> click);
    std::function<bool()> isOn, isDisabled;
    bool soloStyle = false;  // (on: its words tungsten)
    // Inside it (preset keys): an aperture at its left with a little picture, its name and a line.
    std::function<void (juce::Graphics&, juce::Rectangle<float>, float alpha, bool on)> picture;
    std::function<juce::String()> line;
    // Over its body (a swatch's bead and letter); `bare`: no body unless on (under the mouse, a faint one).
    std::function<void (juce::Graphics&, juce::Rectangle<float>, bool on, bool hot)> overlay;
    bool bare = false;
    // Its picture moving (its next frame each animation tick) while this says so, and under the
    // mouse; else it keeps its last frame (an average machine's software view: only what matters moves).
    std::function<bool()> moves;
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void sync (double now, bool animate, bool states) override;

private:
    juce::String state() const override;
    float radius;
    std::function<juce::String()> words;
    std::function<void()> click;
};

// An aperture: a window cut deep into the material with a little moving picture in it, its
// name under it (or inside, at its foot), chosen: light at its edges.
class ApertureWidget final : public Widget
{
public:
    ApertureWidget (juce::Rectangle<float> r, std::function<void (juce::Graphics&, juce::Rectangle<float>, float alpha, bool on, bool hot)> picture,
                    std::function<bool()> isOn, std::function<void()> click);
    std::function<juce::String()> name;  // (inside, at its foot)
    std::function<bool()> moves;         // (its picture moving: as a key's)
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void sync (double now, bool animate, bool states) override;

private:
    juce::String state() const override;  // (on or not: the one that was on dims without the mouse)
    std::function<void (juce::Graphics&, juce::Rectangle<float>, float, bool, bool)> picture;
    std::function<bool()> isOn;
    std::function<void()> click;
};

// A hand over something drawn (a name, a word): clicked, it acts.
class HitWidget final : public Widget
{
public:
    HitWidget (juce::Rectangle<float> r, std::function<void()> click);
    void paint (juce::Graphics&) override {}
    void mouseUp (const juce::MouseEvent&) override;

private:
    std::function<void()> click;
};

// Words drawn by the owner: where, how, what (changed: repainted).
struct Words
{
    juce::Rectangle<float> area;
    juce::Font font;
    juce::Colour colour;
    std::function<juce::String()> text;  // ("**bold**" parts in paper)
    juce::Justification just = juce::Justification::topLeft;
    bool wrap = false;
    std::function<bool()> live;          // (dimmed when not)
    std::function<juce::Colour()> tint;  // (its colour now, instead of colour)
    juce::String said;
    float lineSpacing = 0.0f;
};
void drawWords (juce::Graphics& g, const Words& w);

} // namespace gssui
