// SpaceControls: the panel (the page's back) and the strip (ALL LAYERS, the layers, the objects as chips),
// split from SpaceControls.cpp 2026-11-09.

#include "plugin/SpaceControlsParts.h"

namespace gssui
{
SpaceControls::Panel::Panel()
{
    setInterceptsMouseClicks (false, true);
    setOpaque (false);
}

SpaceControls::Panel::~Panel() = default;

Widget* SpaceControls::Panel::find (const juce::String& name) const
{
    for (const auto& [n, w] : named)
        if (n == name)
            return w;
    for (const auto& g : groups)
        if (auto* w = g.body->find (name))
            return w;
    return nullptr;
}

void SpaceControls::Panel::names (juce::StringArray& out) const
{
    for (const auto& [n, w] : named)
        if (w->isVisible())
            out.add (n);
    for (const auto& g : groups)
        if (g.holder->isVisible())
            g.body->names (out);
}

Words& SpaceControls::Panel::text (juce::Rectangle<float> area, juce::Font font, juce::Colour colour, std::function<juce::String()> what, juce::Justification j, bool wrap)
{
    Words w;
    w.area = area;
    w.font = font;
    w.colour = colour;
    w.text = std::move (what);
    w.just = j;
    w.wrap = wrap;
    words.push_back (std::move (w));
    return words.back();
}

void SpaceControls::Panel::clear()
{
    groups.clear();
    named.clear();
    widgets.clear();
    mats.clear();
    sects.clear();
    words.clear();
    painters.clear();
    repaint();
}

void SpaceControls::Panel::paint (juce::Graphics& g)
{
    for (const auto& m : mats)
    {
        const auto c = m.colour ? m.colour() : mat::tungsten;
        const float lit = m.lit ? m.lit() : 0.0f;
        if (m.is == Mat::Is::bay)
            mat::bay (g, m.r, lit, c);
        else if (m.is == Mat::Is::aperture)
            mat::aperture (g, m.r, lit, 0.0f, c);
        else
            mat::well (g, m.r, m.radius);
    }
    for (const auto& s : sects)
        mat::section (g, s.row, s.label, s.right);
    for (const auto& w : words)
        drawWords (g, w);
    for (const auto& p : painters)
        if (g.clipRegionIntersects (p.area.getSmallestIntegerContainer()))
            p.paint (g);
}

void SpaceControls::Panel::tick (double now, bool animate, bool states)
{
    for (auto& w : widgets)
        w->sync (now, animate, states);
    if (! states)
    {
        for (auto& g : groups)
            if (g.holder->isVisible())
                g.body->tick (now, animate, states);
        return;
    }
    for (auto& w : words)
    {
        const juce::String s = (w.text ? w.text() : juce::String()) + (w.live && ! w.live() ? "0" : "1") + (w.tint ? w.tint().toString() : juce::String());
        if (s != w.said)
        {
            w.said = s;
            repaint (w.area.getSmallestIntegerContainer().expanded (2));
        }
    }
    for (auto& p : painters)
    {
        if (p.animated && animate)
            repaint (p.area.getSmallestIntegerContainer().expanded (2));
        else if (p.state)
        {
            const auto s = p.state();
            if (s != p.said)
            {
                p.said = s;
                repaint (p.area.getSmallestIntegerContainer().expanded (2));
            }
        }
    }
    // (the materials' light: on or off)
    juce::String lit;
    for (const auto& m : mats)
        lit << (m.lit ? juce::String (m.lit(), 2) : juce::String ("-")) << (m.colour ? m.colour().toString() : juce::String());
    if (lit != matsSaid)
    {
        matsSaid = lit;
        repaint();
    }
    for (auto& g : groups)
        if (g.holder->isVisible())
            g.body->tick (now, animate, states);
}

void SpaceControls::Strip::layout()
{
    chips.clear();
    seps.clear();
    // Two rows (2026-11-14, docs/art/spacefx_side.html): ALL LAYERS and the layers; under them
    // the page's own (SPACE: the attacks; FX: the room's objects).
    constexpr float pad = 4.0f, gap = 4.0f, rowH = 26.0f;
    const float inner = static_cast<float> (SpaceControls::width) - 2.0f * pad, y1 = pad, y2 = pad + rowH + 2.0f;
    float x = pad;
    if (owner.classic)
        chips.push_back ({ Kind::whole, 0, { x, y1, inner, rowH } });
    else
    {
        constexpr float allW = 92.0f;
        chips.push_back ({ Kind::all, 0, { x, y1, allW, rowH } });
        x += allW + gap;
        const int n = owner.layersShown();
        // (as wide as the row lets them be, 84 at most: with room on it a layer's chip has its M and S)
        const float between = n > 8 ? 2.0f : gap;
        const float lw = n > 0 ? std::min (84.0f, (pad + inner - x - between * static_cast<float> (n - 1)) / static_cast<float> (n)) : 0.0f;
        for (int k = 0; k < n; ++k)
        {
            chips.push_back ({ Kind::layer, k, { x, y1, lw, rowH } });
            x += lw + between;
        }
    }
    if (owner.fx)
    {
        const float w = (inner - 3.0f * gap) / 4.0f;
        x = pad;
        for (const Kind k : { Kind::well, Kind::fog, Kind::strings, Kind::glass })
        {
            chips.push_back ({ k, 0, { x, y2, w, rowH } });
            x += w + gap;
        }
    }
    else
        chips.push_back ({ Kind::attacks, 0, { pad, y2, 190.0f, rowH } });
    repaint();
}

juce::String SpaceControls::Strip::nameOf (const Chip& c) const
{
    switch (c.kind)
    {
        case Kind::all: return "All layers";
        case Kind::layer: return juce::String (c.layer + 1);
        case Kind::whole: return "Whole sound";
        case Kind::attacks: return "Attacks";
        case Kind::well: return "Well";
        case Kind::fog: return "Fog";
        case Kind::strings: return "Strings";
        case Kind::glass: return "Glass";
    }
    return {};
}

bool SpaceControls::Strip::selected (const Chip& c) const
{
    return owner.sel.kind == c.kind && (c.kind != Kind::layer || owner.sel.layer == c.layer);
}

bool SpaceControls::Strip::off (const Chip& c) const
{
    if (c.kind == Kind::layer)
        return owner.silent (c.layer);
    if (c.kind == Kind::well || c.kind == Kind::fog || c.kind == Kind::strings || c.kind == Kind::glass)
        return ! owner.objectOn (c.kind);
    return false;
}

float SpaceControls::Strip::lampOf (const Chip& c) const
{
    switch (c.kind)
    {
        case Kind::layer: return owner.room.cloudLight (c.layer);
        case Kind::whole: return owner.room.cloudLight (SpaceView::whole);
        case Kind::attacks: return owner.room.cloudLight (SpaceView::attacks);
        case Kind::well: return owner.room.objectLight (SpaceView::wellObject);
        case Kind::fog: return owner.room.objectLight (SpaceView::fogObject);
        case Kind::strings: return owner.room.objectLight (SpaceView::stringsObject);
        case Kind::glass:
        {
            float m = 0.0f;
            for (int i = 0; i < gss::Room::maxPanes; ++i)
                m = std::max (m, owner.room.objectLight (SpaceView::paneObject + i));
            return m;
        }
        case Kind::all:
        {
            float m = 0.0f;
            for (int k = 0; k < owner.layersShown(); ++k)
                m += owner.room.cloudLight (k);
            return std::min (1.0f, m * 2.0f);
        }
    }
    return 0.0f;
}

juce::String SpaceControls::Strip::state() const
{
    juce::String s;
    for (const auto& c : chips)
        s << owner.chipSub (c) << juce::String (lampOf (c), 2) << (off (c) ? "o" : "") << (selected (c) ? "s" : "")
          << (c.kind == Kind::layer ? juce::String (owner.raw ("layer" + juce::String (c.layer + 1) + "Solo")) + juce::String (owner.raw ("layer" + juce::String (c.layer + 1) + "Mute")) : juce::String())
          << "|";
    return s + juce::String (hover) + juce::String (hoverPart);
}

void SpaceControls::Strip::tick()
{
    const auto s = state();
    if (s != said)
    {
        said = s;
        repaint();
    }
}

void SpaceControls::Strip::paint (juce::Graphics& g)
{
    const auto rail = getLocalBounds().toFloat();
    mat::well (g, rail.withTrimmedBottom (1.0f), 12.0f);
    mat::grain (g, rail, 12.0f, 0.03f);
    for (std::size_t i = 0; i < chips.size(); ++i)
    {
        const auto& c = chips[i];
        const bool isSel = selected (c), hov = static_cast<int> (i) == hover, isOff = off (c);
        const juce::Colour col = owner.chipColour (c);
        if (isSel)
            mat::key (g, c.r, 8.0f, 1.0f, hov ? 1.0f : 0.0f, col, true);
        else if (hov)
        {
            g.beginTransparencyLayer (0.5f);
            mat::key (g, c.r, 8.0f, 0.0f, 1.0f, col, true);
            g.endTransparencyLayer();
        }
        const bool narrow = compact (c);
        const juce::Point<float> lamp (c.r.getX() + (c.r.getWidth() < 40.0f ? 8.0f : 12.0f), c.r.getCentreY());
        const float lit = lampOf (c);
        if (c.kind == Kind::all)
        {
            const auto cols = owner.layerColours();
            const std::array<std::size_t, 3> pick { 0, cols.size() / 2, cols.size() - 1 };
            const float dx[] { -3.2f, 3.2f, 0.0f }, dy[] { 1.7f, 1.7f, -3.4f };
            for (int b = 0; b < 3; ++b)
                mat::bead (g, lamp + juce::Point<float> (dx[b], dy[b]), cols[std::min (pick[static_cast<std::size_t> (b)], cols.size() - 1)], 0.25f + 0.75f * lit, false,
                           false, 2.0f);
        }
        else if (c.kind == Kind::attacks)
            star (g, lamp, 0.35f + 0.65f * std::min (1.0f, lit), mat::daylight, 4.5f);
        else if (c.kind == Kind::layer)
        {
            const bool solo = owner.raw ("layer" + juce::String (c.layer + 1) + "Solo") > 0.5f;
            mat::bead (g, lamp, col, (0.3f + 0.7f * lit) * (1.0f + (hov ? 0.3f : 0.0f)), isOff, solo, c.r.getWidth() < 40.0f ? 2.5f : 3.0f);
        }
        else if (c.kind == Kind::whole)
            mat::bead (g, lamp, col, 0.3f + 0.7f * lit, false, false, 3.0f);
        else
            mat::bead (g, lamp, col, isOff ? 0.0f : 0.45f + 0.55f * std::min (1.0f, lit), isOff, false, 3.0f);
        // Its name on its one line; after it (where there is room) what it is doing.
        const auto nameFont = uiFont (12.5f);
        g.setFont (nameFont);
        g.setColour (isOff ? mat::ash : (isSel || hov) ? mat::paper : mat::smoke);
        const float tx = lamp.x + (c.kind == Kind::all ? 11.0f : c.r.getWidth() < 40.0f ? 6.0f : 9.0f);
        const juce::String name = nameOf (c);
        if (c.kind == Kind::layer)
            g.drawText (name, juce::Rectangle<float> (tx, c.r.getY(), c.r.getRight() - tx - (narrow ? 0.0f : 40.0f), c.r.getHeight()), juce::Justification::centredLeft, false);
        else
        {
            const float nw = std::ceil (mat::widthOf (nameFont, name));
            g.drawText (name, juce::Rectangle<float> (tx, c.r.getY(), nw + 3.0f, c.r.getHeight()), juce::Justification::centredLeft, false);
            const float sx = tx + nw + 9.0f, sw = c.r.getRight() - 6.0f - sx;
            if (c.kind != Kind::all && sw > 24.0f)
            {
                g.setFont (uiFont (type::least));
                g.setColour (isOff ? mat::ash : isSel ? mat::smoke : mat::ash);
                g.drawText (owner.chipSub (c), juce::Rectangle<float> (sx, c.r.getY() + 1.0f, sw, c.r.getHeight() - 1.0f), juce::Justification::centredLeft, true);
            }
        }
        if (c.kind == Kind::layer && ! narrow)
        {
            const juce::String id = "layer" + juce::String (c.layer + 1);
            const bool muted = owner.raw (id + "Mute") > 0.5f, soloed = owner.raw (id + "Solo") > 0.5f;
            g.setFont (uiFont (type::least));
            const auto drawMS = [&] (juce::Rectangle<float> r, const char* t, bool on, juce::Colour onColour, int part) {
                const bool over = static_cast<int> (i) == hover && hoverPart == part;
                if (over)
                {
                    g.setColour (gssui::colours::sheen.withAlpha (0.05f));
                    g.fillRoundedRectangle (r, 5.0f);
                }
                g.setColour (on ? onColour : over ? juce::Colour (mat::paper) : juce::Colour (mat::quiet));
                g.drawText (t, r, juce::Justification::centred, false);
            };
            drawMS (muteArea (c), "M", muted, mat::paper, 1);
            drawMS (soloArea (c), "S", soloed, mat::tungsten, 2);
        }
    }
}

int SpaceControls::Strip::chipAt (juce::Point<float> p, int& part) const
{
    part = 0;
    for (std::size_t i = 0; i < chips.size(); ++i)
    {
        const auto& c = chips[i];
        if (! c.r.contains (p))
            continue;
        if (c.kind == Kind::layer && muteArea (c).contains (p))
            part = 1;
        else if (c.kind == Kind::layer && soloArea (c).contains (p))
            part = 2;
        else if (isObject (c.kind) && powerArea (c).contains (p))
            part = 3;
        return static_cast<int> (i);
    }
    return -1;
}

void SpaceControls::Strip::mouseMove (const juce::MouseEvent& e)
{
    int part = 0;
    const int i = chipAt (e.position, part);
    if (i != hover || part != hoverPart)
    {
        hover = i;
        hoverPart = part;
        repaint();
    }
    if (i >= 0)
    {
        const auto& c = chips[static_cast<std::size_t> (i)];
        setTooltip (part == 1 ? "Mute this layer (drag across to mute several)"
                              : part == 2 ? "Solo: hear only the soloed layers (drag across to solo several)"
                                          : part == 3 ? "On / off" : compact (c) ? "Layer " + juce::String (c.layer + 1) + ": " + owner.chipSub (c) : juce::String());
    }
}

void SpaceControls::Strip::mouseExit (const juce::MouseEvent&)
{
    hover = -1;
    hoverPart = 0;
    repaint();
}

void SpaceControls::Strip::mouseDown (const juce::MouseEvent& e)
{
    strokePart = 0;  // (a stroke whose release never came: not carried into this press)
    if (e.mods.isRightButtonDown() || e.mods.isMiddleButtonDown())
        return;  // (the left button's only)
    int part = 0;
    const int i = chipAt (e.position, part);
    if (i < 0 || (part != 1 && part != 2))
        return;
    const juce::String id = "layer" + juce::String (chips[static_cast<std::size_t> (i)].layer + 1) + (part == 1 ? "Mute" : "Solo");
    strokePart = part;
    strokeTarget = owner.raw (id) <= 0.5f;
    strokeLast = e.position.x;
    owner.put (id, strokeTarget ? 1.0f : 0.0f);
    repaint();
}

void SpaceControls::Strip::mouseDrag (const juce::MouseEvent& e)
{
    if (strokePart == 0)
        return;
    // (every layer whose M or S the pointer passed since the last event, however fast, whatever its height)
    const float lo = std::min (strokeLast, e.position.x), hi = std::max (strokeLast, e.position.x);
    strokeLast = e.position.x;
    for (const auto& c : chips)
    {
        if (c.kind != Kind::layer)
            continue;
        const auto area = strokePart == 1 ? muteArea (c) : soloArea (c);
        if (area.getRight() < lo || area.getX() > hi)
            continue;
        const juce::String id = "layer" + juce::String (c.layer + 1) + (strokePart == 1 ? "Mute" : "Solo");
        if ((owner.raw (id) > 0.5f) != strokeTarget)
            owner.put (id, strokeTarget ? 1.0f : 0.0f);
    }
    repaint();
}

void SpaceControls::Strip::mouseUp (const juce::MouseEvent& e)
{
    if (strokePart != 0)  // (switched when pressed)
    {
        strokePart = 0;
        repaint();
        return;
    }
    if (! e.mouseWasClicked())
        return;
    int part = 0;
    const int i = chipAt (e.position, part);
    if (i < 0)
        return;
    const auto c = chips[static_cast<std::size_t> (i)];
    const juce::String id = "layer" + juce::String (c.layer + 1);
    if (part == 1)
        owner.put (id + "Mute", owner.raw (id + "Mute") > 0.5f ? 0.0f : 1.0f);
    else if (part == 2)
        owner.put (id + "Solo", owner.raw (id + "Solo") > 0.5f ? 0.0f : 1.0f);
    else if (part == 3)
    {
        if (c.kind == Kind::glass)
        {
            bool any = false;
            for (int p = 0; p < gss::Room::maxPanes; ++p)
                any = any || owner.raw ("glass" + juce::String (p + 1) + "On") > 0.5f;
            if (any)
                for (int p = 0; p < gss::Room::maxPanes; ++p)
                    owner.setObject (SpaceView::paneObject + p, false);
            else
                owner.setObject (SpaceView::paneObject + owner.sel.pane, true);
        }
        else
        {
            const int object = c.kind == Kind::well ? SpaceView::wellObject : c.kind == Kind::fog ? SpaceView::fogObject : SpaceView::stringsObject;
            owner.setObject (object, ! owner.objectOn (c.kind));
        }
    }
    else
        owner.select (c.kind, c.layer);
    repaint();
}
} // namespace gssui
