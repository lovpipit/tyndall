#pragma once

// The routes' small parts (2026-11-18, docs/art/mod_assign.html; the user: routing "as Phase Plant
// does"). A source has a plus key: pressed, every control it can move wears a small knob, and
// dragging that knob up or down makes the route and sets how far. The small knob stays by its
// source (and shows by its target under the mouse); double-clicked, the route is gone. A control
// asked (the right button) lists what moves it. No new colour: what a control is turned to is its
// pointer and its ring, what the routes add is drawn outside it (EditorRoutes.cpp).

#include "plugin/Modulation.h"
#include "plugin/SpaceWidgets.h"
#include "plugin/Ui.h"

#include <array>
#include <cmath>
#include <functional>
#include <vector>

namespace gsseditor
{

// "+30 %", "−12 %" (a true minus), "0 %".
inline juce::String routeDepthText (float depth)
{
    const int percent = juce::roundToInt (depth * 100.0f);
    return (percent > 0 ? juce::String ("+") : percent < 0 ? juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")) : juce::String()) + juce::String (std::abs (percent)) + " %";
}

// A route's small knob: a well, a cast cap, an arc from the top as far as its depth (right: adds;
// left: takes away). Not made yet (slot -1): fainter, no arc.
class RouteKnob final : public juce::Component, public juce::SettableTooltipClient
{
public:
    static constexpr int side = 20;
    RouteKnob()
    {
        setSize (side, side);
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    }
    int source = 0, target = 0, slot = -1;
    float depth = 0.0f;  // (-1 .. 1)
    bool on = true;
    std::function<void (RouteKnob&, float depth)> onTurn;  // dragged to that depth (the route made if it is not)
    std::function<void (RouteKnob&)> onRelease, onRemove;  // let go; double-clicked

    void set (int newSource, int newTarget, int newSlot, float newDepth, bool isOn)
    {
        if (source == newSource && target == newTarget && slot == newSlot && std::abs (depth - newDepth) < 1.0e-4f && on == isOn)
            return;
        source = newSource;
        target = newTarget;
        slot = newSlot;
        depth = newDepth;
        on = isOn;
        repaint();
    }
    bool turning() const noexcept { return dragging; }

    void paint (juce::Graphics& g) override
    {
        using namespace gssui;
        const auto b = getLocalBounds().toFloat();
        const auto c = b.getCentre();
        const float r = std::min (b.getWidth(), b.getHeight()) * 0.5f, track = r - 1.6f, cap = r - 3.6f;
        const float alpha = slot < 0 ? 0.75f : on ? 1.0f : 0.45f;
        g.setGradientFill (juce::ColourGradient (colours::wellHi, c.x, c.y - r, colours::wellLo, c.x, c.y + r, false));
        g.fillEllipse (c.x - r, c.y - r, 2.0f * r, 2.0f * r);
        g.setColour (colours::dust.withAlpha (0.2f * alpha));
        g.drawEllipse (c.x - track, c.y - track, 2.0f * track, 2.0f * track, 1.2f);
        const float angle = depth * 2.3561945f;  // (135 degrees either way from the top)
        if (std::abs (depth) > 0.005f)
        {
            juce::Path arc;
            arc.addCentredArc (c.x, c.y, track, track, 0.0f, std::min (0.0f, angle), std::max (0.0f, angle), true);
            g.setColour (colours::accent.withAlpha (alpha));
            g.strokePath (arc, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        g.setGradientFill (juce::ColourGradient (colours::discHi.withMultipliedAlpha (alpha), c.x - cap * 0.3f, c.y - cap * 0.4f, colours::discLo.withMultipliedAlpha (alpha), c.x + cap,
                                                 c.y, true));
        g.fillEllipse (c.x - cap, c.y - cap, 2.0f * cap, 2.0f * cap);
        g.setColour (colours::sheen.withAlpha ((hot ? 0.34f : 0.18f) * alpha));
        g.drawEllipse (c.x - cap + 0.5f, c.y - cap + 0.5f, 2.0f * cap - 1.0f, 2.0f * cap - 1.0f, 1.0f);
        const juce::Point<float> at (c.x + std::sin (angle) * (cap - 1.8f), c.y - std::cos (angle) * (cap - 1.8f));
        g.setColour ((slot < 0 ? colours::ash : colours::pointer).withMultipliedAlpha (alpha));
        g.fillEllipse (at.x - 1.2f, at.y - 1.2f, 2.4f, 2.4f);
    }
    void mouseEnter (const juce::MouseEvent&) override
    {
        hot = true;
        repaint();
    }
    void mouseExit (const juce::MouseEvent&) override
    {
        hot = false;
        repaint();
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        from = depth;
        dragging = true;
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! dragging)
            return;
        float to = std::clamp (from - static_cast<float> (e.getDistanceFromDragStartY()) / 110.0f, -1.0f, 1.0f);
        if (std::abs (to) < 0.02f)
            to = 0.0f;
        if (onTurn)
            onTurn (*this, to);
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (! dragging)
            return;
        dragging = false;
        if (onRelease)
            onRelease (*this);
    }
    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        dragging = false;
        if (onRemove)
            onRemove (*this);
    }

private:
    float from = 0.0f;
    bool dragging = false, hot = false;
};

// (2026-11-28, docs/art/mod_drunk_polarity.html) "−20 … +20 %": where a route takes its control,
// from the control, when its source is at its lowest and at its highest.
inline juce::String routeRangeText (int source, float offset, float depth)
{
    const auto e = gssmod::routeEnds (source, offset, depth);
    const auto said = [] (float v) {
        const int percent = juce::roundToInt (v * 100.0f);
        return (percent > 0 ? juce::String ("+") : percent < 0 ? juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")) : juce::String()) + juce::String (std::abs (percent));
    };
    return said (e.atLowest) + juce::String (juce::CharPointer_UTF8 (" \xe2\x80\xa6 ")) + said (e.atHighest) + " %";
}

// A route's two ends dragged (both: from the control, of its whole travel): an end to `place`, or
// (the middle held) the two moved together by as far as the mouse went, the width kept. Near the
// control itself an end stays there (one way from it).
struct RangeDrag
{
    enum Part { lowest, highest, middle };
    Part part = middle;
    float from = 0.0f, a = 0.0f, b = 0.0f;  // (where the press was; the ends then)
    gssmod::RouteSetting to (int source, float place) const noexcept
    {
        float x = a, y = b;
        if (part == middle)
        {
            const float lo = std::min (a, b), hi = std::max (a, b);
            const float by = std::clamp (place - from, -1.0f - lo, 1.0f - hi);
            x += by;
            y += by;
        }
        else
        {
            float v = std::clamp (place, -1.0f, 1.0f);
            if (std::abs (v) < 0.02f)
                v = 0.0f;
            (part == lowest ? x : y) = v;
            // (a source that goes from 0 takes its control no more than the whole way: the end held
            // goes where it is taken, the other follows to within the whole way of it)
            if (! gssmod::bipolar (source) && std::abs (y - x) > 1.0f)
            {
                if (part == lowest)
                    y = x + (y > x ? 1.0f : -1.0f);
                else
                    x = y + (x > y ? 1.0f : -1.0f);
            }
        }
        return gssmod::routeFromEnds (source, x, y);
    }
};

// MOD's routes: a row's range. A dotted line, the control in the middle; lit from one end to the
// other, a handle at each (dragged: that end; the lit middle: both); a bead where the route has its
// control now. Double click: as the source has it by default, the width kept.
class RouteRange final : public juce::Component, public juce::SettableTooltipClient
{
public:
    RouteRange()
    {
        setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
        setTooltip ("Drag an end: how far that way. Drag the lit middle: both. Double click: as it was made");
    }
    int source = 0;
    float offset = 0.0f, depth = 0.0f, now = 0.0f;
    bool on = true, withText = true;
    std::function<void (float offset, float depth)> onChange;

    void set (int newSource, float newOffset, float newDepth, float newNow, bool isOn)
    {
        if (newSource == source && std::abs (newOffset - offset) < 1.0e-4f && std::abs (newDepth - depth) < 1.0e-4f && std::abs (newNow - now) < 2.0e-3f && isOn == on)
            return;
        source = newSource;
        offset = newOffset;
        depth = newDepth;
        now = newNow;
        on = isOn;
        repaint();
    }
    juce::Rectangle<float> line() const
    {
        const float textW = withText ? 92.0f : 0.0f;
        return { 6.0f, static_cast<float> (getHeight()) * 0.5f, std::max (10.0f, static_cast<float> (getWidth()) - 12.0f - textW), 0.0f };
    }
    float xOf (float v) const
    {
        const auto l = line();
        return l.getX() + (std::clamp (v, -1.0f, 1.0f) * 0.5f + 0.5f) * l.getWidth();
    }
    float valueAt (float x) const
    {
        const auto l = line();
        return ((x - l.getX()) / l.getWidth() - 0.5f) * 2.0f;
    }
    void paint (juce::Graphics& g) override
    {
        using namespace gssui;
        const auto l = line();
        const float y = l.getY(), alpha = on ? 1.0f : 0.4f;
        const auto light = colours::accent.get().withMultipliedAlpha (alpha);
        g.setColour (colours::dust.withAlpha (0.28f * alpha));
        for (float x = l.getX(); x <= l.getRight(); x += 3.0f)
            g.fillRect (x - 0.5f, y - 0.5f, 1.0f, 1.0f);
        g.setColour (colours::dust.withAlpha (0.45f * alpha));
        g.fillRect (xOf (0.0f) - 0.5f, y - 4.5f, 1.0f, 9.0f);
        const auto e = gssmod::routeEnds (source, offset, depth);
        const float x0 = xOf (std::min (e.atLowest, e.atHighest)), x1 = xOf (std::max (e.atLowest, e.atHighest));
        g.setColour (light.withAlpha (0.85f * alpha));
        for (float x = x0; x <= x1 + 0.01f; x += 3.0f)
            g.fillRect (x - 0.7f, y - 0.7f, 1.4f, 1.4f);
        for (const float v : { e.atLowest, e.atHighest })
        {
            const juce::Rectangle<float> h (xOf (v) - 3.0f, y - 6.0f, 6.0f, 12.0f);
            g.setColour (colours::panel);
            g.fillRoundedRectangle (h, 3.0f);
            g.setColour (light);
            g.drawRoundedRectangle (h.reduced (0.6f), 2.6f, 1.2f);
        }
        if (on)
        {
            const float x = xOf (now);
            g.setColour (colours::pointer);
            g.fillEllipse (x - 2.8f, y - 2.8f, 5.6f, 5.6f);
        }
        if (withText)
        {
            g.setFont (uiFont (type::value));
            g.setColour (on ? colours::text.get() : colours::ash.get());
            g.drawText (routeRangeText (source, offset, depth), juce::Rectangle<float> (l.getRight() + 6.0f, 0.0f, 86.0f, static_cast<float> (getHeight())),
                        juce::Justification::centredRight, false);
        }
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        const auto ends = gssmod::routeEnds (source, offset, depth);
        drag.a = ends.atLowest;
        drag.b = ends.atHighest;
        drag.from = valueAt (e.position.x);
        const float da = std::abs (e.position.x - xOf (ends.atLowest)), db = std::abs (e.position.x - xOf (ends.atHighest));
        const float lo = std::min (xOf (ends.atLowest), xOf (ends.atHighest)), hi = std::max (xOf (ends.atLowest), xOf (ends.atHighest));
        if (std::min (da, db) <= 7.0f || e.position.x < lo || e.position.x > hi)
            drag.part = da <= db ? RangeDrag::lowest : RangeDrag::highest;  // (an end, or the nearer jumped to the press)
        else
            drag.part = RangeDrag::middle;
        dragging = true;
        if (drag.part != RangeDrag::middle)
            mouseDrag (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! dragging)
            return;
        const auto s = drag.to (source, valueAt (e.position.x));
        if (onChange)
            onChange (s.offset, s.depth);
    }
    void mouseUp (const juce::MouseEvent&) override { dragging = false; }
    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        dragging = false;
        const auto s = gssmod::routeAsDefault (source, offset, depth);
        if (onChange)
            onChange (s.offset, s.depth);
    }
    bool held() const noexcept { return dragging; }

private:
    RangeDrag drag;
    bool dragging = false;
};

// A moved control's range, outside it (where EditorRoutes paints its beads): a handle at each end,
// dragged as a row's range is. Takes the mouse only on the handles and the lit beads between them,
// so the control under it is turned as before everywhere else.
class RangeGrip final : public juce::Component
{
public:
    enum class Kind { knob, line, fader };
    RangeGrip() { setMouseCursor (juce::MouseCursor::DraggingHandCursor); }
    Kind kind = Kind::knob;
    juce::Point<float> centre;  // (as the anchor's, in this component's own coordinates)
    float radius = 0.0f, base = 0.0f;
    int slot = -1, source = 0;
    float offset = 0.0f, depth = 0.0f;
    std::function<void (int slot, float offset, float depth)> onChange;

    static constexpr float ringOut = 9.0f, handle = 4.4f;
    juce::Point<float> at (float place) const
    {
        const float u = std::clamp (place, 0.0f, 1.0f);
        if (kind == Kind::knob)
        {
            const float angle = start + (end - start) * u, r = radius + ringOut;
            return { centre.x + std::cos (angle) * r, centre.y + std::sin (angle) * r };
        }
        if (kind == Kind::line)
            return { centre.x + u * radius, centre.y + 6.0f };
        return { centre.x - 13.0f, centre.y + u * radius };
    }
    float placeOf (juce::Point<float> p) const
    {
        if (kind == Kind::knob)
        {
            const float twoPi = 6.2831853f;
            float angle = std::atan2 (p.y - centre.y, p.x - centre.x) - start;
            while (angle < 0.0f)
                angle += twoPi;
            while (angle >= twoPi)
                angle -= twoPi;
            const float u = angle / (end - start);
            return u <= 1.0f ? u : (u > 1.0f + (twoPi - (end - start)) / (end - start) * 0.5f ? 0.0f : 1.0f);  // (the gap at the foot: the nearer end)
        }
        if (kind == Kind::line)
            return (p.x - centre.x) / std::max (1.0f, radius);
        return (p.y - centre.y) / std::max (1.0f, radius);
    }
    gssmod::RouteEnds ends() const noexcept { return gssmod::routeEnds (source, offset, depth); }
    bool hitTest (int x, int y) override
    {
        if (slot < 0 || juce::ModifierKeys::currentModifiers.isPopupMenu())
            return false;  // (the right button: the control's own, what moves it)
        const juce::Point<float> p (static_cast<float> (x), static_cast<float> (y));
        const auto e = ends();
        if (p.getDistanceFrom (at (base + e.atLowest)) <= handle + 3.0f || p.getDistanceFrom (at (base + e.atHighest)) <= handle + 3.0f)
            return true;
        const float u = placeOf (p), lo = base + std::min (e.atLowest, e.atHighest), hi = base + std::max (e.atLowest, e.atHighest);
        if (u < lo || u > hi)
            return false;
        if (kind == Kind::line && p.y < centre.y + 4.0f)
            return false;  // (a line's groove and just under it: the control's, to turn it)
        return p.getDistanceFrom (at (u)) <= 4.5f;
    }
    void paint (juce::Graphics& g) override
    {
        if (slot < 0)
            return;
        const auto light = gssui::colours::accent.get();
        const auto e = ends();
        for (const float v : { e.atLowest, e.atHighest })
        {
            const auto p = at (base + v);
            g.setColour (gssui::colours::panel);
            g.fillEllipse (p.x - handle, p.y - handle, 2.0f * handle, 2.0f * handle);
            g.setColour (light.withAlpha (hot || dragging ? 1.0f : 0.8f));
            g.drawEllipse (p.x - handle + 0.6f, p.y - handle + 0.6f, 2.0f * handle - 1.2f, 2.0f * handle - 1.2f, 1.3f);
        }
    }
    void mouseEnter (const juce::MouseEvent&) override
    {
        hot = true;
        repaint();
    }
    void mouseExit (const juce::MouseEvent&) override
    {
        hot = false;
        repaint();
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || slot < 0)
            return;
        const auto en = ends();
        drag.a = en.atLowest;
        drag.b = en.atHighest;
        drag.from = placeOf (e.position) - base;
        const float da = e.position.getDistanceFrom (at (base + en.atLowest)), db = e.position.getDistanceFrom (at (base + en.atHighest));
        drag.part = std::min (da, db) <= handle + 3.0f ? (da <= db ? RangeDrag::lowest : RangeDrag::highest) : RangeDrag::middle;
        dragging = true;
        repaint();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! dragging)
            return;
        const auto s = drag.to (source, placeOf (e.position) - base);
        if (onChange)
            onChange (slot, s.offset, s.depth);
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        dragging = false;
        repaint();
    }
    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        dragging = false;
        const auto s = gssmod::routeAsDefault (source, offset, depth);
        if (onChange)
            onChange (slot, s.offset, s.depth);
    }
    bool held() const noexcept { return dragging; }
    bool over() const noexcept { return hot; }
    void hide()
    {
        slot = -1;
        hot = dragging = false;
        setVisible (false);
    }

private:
    static constexpr float start = 3.14159265f * 0.75f, end = 3.14159265f * 2.25f;  // (as the look's knobs)
    RangeDrag drag;
    bool dragging = false, hot = false;
};

// A source's plus key: a small cast key; lit while its source is the one being routed.
class PlusKey final : public juce::Button
{
public:
    PlusKey() : juce::Button ({}) { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    bool armed = false;
    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        const auto b = getLocalBounds().toFloat().reduced (1.0f);
        gssui::mat::key (g, b, b.getHeight() * 0.5f, armed ? 1.0f : 0.0f, highlighted || down ? 1.0f : 0.0f, gssui::colours::accent, true);
        const auto c = b.getCentre();
        g.setColour (armed ? gssui::colours::text.get() : highlighted ? gssui::colours::text.get() : gssui::colours::dim.get());
        if (armed)
        {
            juce::Path tick;  // (done)
            tick.startNewSubPath (c.x - 3.6f, c.y + 0.2f);
            tick.lineTo (c.x - 1.0f, c.y + 2.8f);
            tick.lineTo (c.x + 3.8f, c.y - 2.8f);
            g.strokePath (tick, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            return;
        }
        g.fillRect (c.x - 3.5f, c.y - 0.7f, 7.0f, 1.4f);
        g.fillRect (c.x - 0.7f, c.y - 3.5f, 1.4f, 7.0f);
    }
};

// What moves one control, listed: a row a route (its lamp: on or off; its small knob; its source;
// how far; a cross: gone). Over the control while the mouse is on it, or kept open (asked for).
class RouteTray final : public juce::Component
{
public:
    static constexpr int maxRows = 8, rowHeight = 24, width = 272;
    struct Row
    {
        int slot = -1, source = 0;
        float depth = 0.0f;
        bool on = true;
        float offset = 0.0f;  // (2026-11-28: its two ends said)
    };
    RouteTray()
    {
        for (auto& k : knobs)
            addChildComponent (k);
    }
    std::array<RouteKnob, maxRows> knobs;
    std::function<void (int slot, bool on)> onSwitch;
    std::function<void (int slot)> onRemove;
    int target = -1;
    bool pinned = false;
    int rowsShown() const noexcept { return static_cast<int> (rows.size()); }
    const juce::String& titleShown() const noexcept { return title; }
    const juce::String& footShown() const noexcept { return foot; }

    void show (int newTarget, const juce::String& newTitle, const std::vector<Row>& newRows, const juce::String& newFoot)
    {
        target = newTarget;
        const bool same = title == newTitle && foot == newFoot && rows.size() == newRows.size();
        title = newTitle;
        foot = newFoot;
        rows = newRows;
        if (rows.size() > static_cast<std::size_t> (maxRows))
            rows.resize (static_cast<std::size_t> (maxRows));
        for (std::size_t i = 0; i < knobs.size(); ++i)
        {
            const bool used = i < rows.size();
            knobs[i].setVisible (used);
            if (used)
            {
                knobs[i].set (rows[i].source, newTarget, rows[i].slot, rows[i].depth, rows[i].on);
                knobs[i].setTopLeftPosition (28, top + static_cast<int> (i) * rowHeight + 2);
            }
        }
        setSize (width, top + std::max (1, static_cast<int> (rows.size())) * rowHeight + (foot.isNotEmpty() ? 26 : 6));
        if (! same)
            repaint();
        else
            repaint (0, top, width, getHeight() - top);
    }
    void paint (juce::Graphics& g) override
    {
        using namespace gssui;
        const auto b = getLocalBounds().toFloat().reduced (1.0f, 1.0f).withTrimmedBottom (3.0f);
        mat::key (g, b, 11.0f, 0.0f, 0.0f, colours::accent);
        g.setFont (uiFont (type::name, true));
        g.setColour (colours::text);
        g.drawText (title, juce::Rectangle<float> (12.0f, 6.0f, static_cast<float> (width) - 24.0f, 18.0f), juce::Justification::centredLeft, true);
        g.setFont (uiFont (type::name));
        if (rows.empty())
        {
            g.setColour (colours::hint);
            g.drawText ("Nothing moves it", juce::Rectangle<float> (12.0f, static_cast<float> (top), static_cast<float> (width) - 24.0f, static_cast<float> (rowHeight)),
                        juce::Justification::centredLeft, false);
        }
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            const auto& r = rows[i];
            const float y = static_cast<float> (top + static_cast<int> (i) * rowHeight), cy = y + 0.5f * static_cast<float> (rowHeight);
            mat::bead (g, { 16.0f, cy }, colours::accent, r.on ? 1.0f : 0.0f, ! r.on, false);
            g.setColour ((r.on ? colours::text.get() : colours::ash.get()));
            g.drawText (gssmod::sourceNames[std::clamp (r.source, 0, gssmod::numSources - 1)], juce::Rectangle<float> (54.0f, y, 84.0f, static_cast<float> (rowHeight)),
                        juce::Justification::centredLeft, true);
            g.setFont (uiFont (type::value));
            g.drawText (routeRangeText (r.source, r.offset, r.depth), juce::Rectangle<float> (138.0f, y, 98.0f, static_cast<float> (rowHeight)), juce::Justification::centredRight, false);
            g.setFont (uiFont (type::name));
            g.setColour (hotCross == static_cast<int> (i) ? colours::text.get() : colours::dim.get());
            g.drawText (juce::String (juce::CharPointer_UTF8 ("\xc3\x97")), crossOf (static_cast<int> (i)).toFloat(), juce::Justification::centred, false);
        }
        if (foot.isNotEmpty())
        {
            const float y = static_cast<float> (top + std::max (1, static_cast<int> (rows.size())) * rowHeight);
            g.setColour (colours::panelEdge);
            g.fillRect (12.0f, y + 1.0f, static_cast<float> (width) - 24.0f, 1.0f);
            g.setFont (uiFont (type::note));
            g.setColour (colours::hint);
            g.drawText (foot, juce::Rectangle<float> (12.0f, y + 3.0f, static_cast<float> (width) - 24.0f, 18.0f), juce::Justification::centredLeft, true);
        }
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        int over = -1;
        for (int i = 0; i < static_cast<int> (rows.size()); ++i)
            if (crossOf (i).contains (e.getPosition()))
                over = i;
        if (over != hotCross)
        {
            hotCross = over;
            repaint();
        }
    }
    void mouseExit (const juce::MouseEvent&) override
    {
        if (hotCross >= 0)
        {
            hotCross = -1;
            repaint();
        }
    }
    void mouseDown (const juce::MouseEvent& e) override { press (e.getPosition()); }
    // (a row's lamp: on or off; its cross: the route gone)
    void press (juce::Point<int> at)
    {
        for (int i = 0; i < static_cast<int> (rows.size()); ++i)
        {
            const auto r = rows[static_cast<std::size_t> (i)];
            if (crossOf (i).contains (at))
            {
                if (onRemove)
                    onRemove (r.slot);
                return;
            }
            if (lampOf (i).contains (at))
            {
                if (onSwitch)
                    onSwitch (r.slot, ! r.on);
                return;
            }
        }
    }
    juce::Rectangle<int> lampOf (int row) const { return { 6, top + row * rowHeight, 20, rowHeight }; }
    juce::Rectangle<int> crossOf (int row) const { return { width - 30, top + row * rowHeight, 22, rowHeight }; }

private:
    static constexpr int top = 28;
    juce::String title, foot;
    std::vector<Row> rows;
    int hotCross = -1;
};

// The layer over the whole interface the routes draw on: what a moved control wears (painted by its
// owner), the small knobs by the controls while a source is being routed, the tray. Only its
// children take the mouse.
class RouteOverlay final : public juce::Component
{
public:
    RouteOverlay() { setInterceptsMouseClicks (false, true); }
    std::function<void (juce::Graphics&)> onPaint;
    void paint (juce::Graphics& g) override
    {
        if (onPaint)
            onPaint (g);
    }
};

} // namespace gsseditor
