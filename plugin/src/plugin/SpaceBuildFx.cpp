// SpaceControls: building the FX pages (all layers, a layer, an object, the glass, the sound and room
// presets' browsers), split from SpaceControls.cpp 2026-11-09.

#include "plugin/SpaceControlsParts.h"

namespace gssui
{
namespace
{
// An effect's diagram (2026-11-10: a function of its own, the sound presets' cards draw it too): the
// effect e, on or not, at alpha a in the colour c; its values by their parameter's suffix; the time t.
void effectPicture (juce::Graphics& g, juce::Rectangle<float> r, int e, bool on, float a, juce::Colour c, const std::function<float (const char*)>& value, double t)
{
    const float x0 = r.getX(), y0 = r.getY(), w = r.getWidth(), h = r.getHeight();
    if (e == 0)
    {
        const float s = on ? value ("Stretch") / 100.0f : 0.0f;
        const bool key = juce::roundToInt (value ("StretchMode")) == 0;
        keyTicks (g, x0, y0, w, h, a);
        for (int j = 0; j < 12; ++j)
        {
            const float st0 = 12.0f * std::log2 (static_cast<float> (j + 1));
            float st = st0 * (1.0f + 0.5f * s);
            if (key && std::abs (s) > 0.01f)
                st = snapKey (st);
            if (std::abs (st - st0) > 0.3f && st0 <= span)
                ghost (g, fx2x (st0, x0, w), y0, h, partialsOf[j], a);
            if (st <= span)
                partial (g, fx2x (st, x0, w), y0, h, partialsOf[j] * shimmer (j + 1, t), c, a);
        }
    }
    else if (e == 1)
    {
        const bool skeleton = juce::roundToInt (value ("Strip")) != 2;
        const float amt = value ("StripAmount") / 100.0f;
        keyTicks (g, x0, y0, w, h, a);
        std::array<int, 12> rank {};
        for (int j = 0; j < 12; ++j)
            rank[static_cast<std::size_t> (j)] = j;
        std::sort (rank.begin(), rank.end(), [] (int p, int q) { return partialsOf[p] > partialsOf[q]; });
        const int keep = std::max (1, juce::roundToInt (12.0f * (1.0f - 0.8f * amt))), take = juce::roundToInt (12.0f * 0.6f * amt);
        for (int i = 0; i < 46; ++i)
        {
            const float X = x0 + 8.0f + (w - 16.0f) * static_cast<float> (i) / 45.0f;
            const float nv = 0.2f * (on ? (skeleton ? 1.0f - 0.9f * amt : 1.0f) : 1.0f);
            g.setColour (gssui::colours::dust.withAlpha (std::clamp (nv * a * (0.4f + 0.6f * std::abs (std::sin (static_cast<float> (i) * 7.1f + static_cast<float> (t) * 2.3f))), 0.0f, 1.0f)));
            g.fillRect (X - 0.5f, y0 + h - 10.0f - 4.0f * std::abs (std::sin (static_cast<float> (i) * 3.3f + static_cast<float> (t))), 1.0f, 1.0f);
        }
        for (int j = 0; j < 12; ++j)
        {
            const float st = 12.0f * std::log2 (static_cast<float> (j + 1));
            if (st > span)
                continue;
            const int r_ = static_cast<int> (std::find (rank.begin(), rank.end(), j) - rank.begin());
            const bool gone = on && (skeleton ? r_ >= keep : r_ < take);
            const float X = fx2x (st, x0, w);
            if (gone)
                ghost (g, X, y0, h, partialsOf[j], a);
            else
                partial (g, X, y0, h, partialsOf[j] * shimmer (j, t), c, a);
        }
    }
    else if (e == 2)
    {
        const float ex = on ? value ("Excite") / 100.0f : 0.0f;
        keyTicks (g, x0, y0, w, h, a);
        for (int j = 0; j < 6; ++j)
            partial (g, fx2x (12.0f * std::log2 (static_cast<float> (j + 1)), x0, w), y0, h, partialsOf[j] * 0.85f * shimmer (j, t), c, a);
        if (ex > 0.0f)
            for (int j = 0; j < 6; ++j)
            {
                if (partialsOf[j] < 0.3f)
                    continue;
                const float st0 = 12.0f * std::log2 (static_cast<float> (j + 1));
                for (int m = 2; m <= 5; ++m)
                {
                    const float st = st0 + 12.0f * std::log2 (static_cast<float> (m));
                    if (st > span || ! inKey (juce::roundToInt (st)) || std::abs (st - std::round (st)) > 0.2f)
                        continue;
                    partial (g, fx2x (std::round (st), x0, w) + 1.5f, y0, h,
                             partialsOf[j] * ex * 0.7f / static_cast<float> (m) * 1.6f * shimmer (m + j, t), c.interpolatedWith (mat::tungsten, 0.7f), a);
                }
            }
    }
    else if (e == 3)
    {
        const float ms = on ? value ("Disperse") : 0.0f;
        const int order = juce::roundToInt (value ("DisperseOrder"));
        constexpr double cyc = 1.8;
        const double tau = std::fmod (t, cyc) * 1000.0;
        const int note = static_cast<int> (std::floor (t / cyc));
        constexpr int nb = 9;
        g.setFont (uiFont (type::least));
        for (int tm : { 0, 100, 200, 300 })
        {
            const float X = x0 + 8.0f + (w - 16.0f) * static_cast<float> (tm) / 330.0f;
            juce::RectangleList<float> dots;
            for (float yy = y0 + 6.0f; yy < y0 + h - 14.0f; yy += 3.0f)
                dots.addWithoutMerging ({ X - 0.5f, yy, 1.0f, 1.0f });
            g.setColour (gssui::colours::dust.withAlpha (0.045f * a));
            g.fillRectList (dots);
            g.setColour (gssui::colours::dust.withAlpha (0.25f * a));
            g.drawText (juce::String (tm), juce::Rectangle<float> (X - 10.0f, y0 + h - 12.0f, 20.0f, 10.0f), juce::Justification::centred, false);
        }
        for (int b = 0; b < nb; ++b)
        {
            const float fb = static_cast<float> (b) / (nb - 1);
            float o = order == 1 ? fb : order == 2 ? 1.0f - fb : 0.0f;
            if (order == 0)
            {
                const float hsh = std::sin (static_cast<float> (b) * 12.9898f + static_cast<float> (note) * 78.233f) * 43758.5453f;
                o = hsh - std::floor (hsh);
            }
            const float d = ms * o, yb = y0 + h - 17.0f - (h - 26.0f) * fb, X0 = x0 + 8.0f + (w - 16.0f) * d / 330.0f;
            const juce::Colour bc = colourOf (gssvis::lightAt (fb));
            const float lit = tau >= d ? static_cast<float> (std::exp (-(tau - d) / 650.0)) : 0.0f;
            g.setColour (bc.withAlpha (std::min (1.0f, (0.07f + 0.6f * lit) * a)));
            g.fillRect (X0, yb - 0.6f, x0 + w - 8.0f - X0, 1.2f);
            mat::glow (g, { X0, yb }, bc, (0.25f + 0.75f * lit) * a, 2.8f);
        }
    }
    else
    {
        const int chord = std::clamp (juce::roundToInt (value ("Prism")), 1, 6);
        const float width = value ("PrismWidth") / 100.0f, amt = value ("PrismAmount") / 100.0f;
        const float cx = x0 + w * 0.5f, cy = y0 + h * 0.62f, off = 14.0f + 34.0f * width;
        const auto cloud = [&g, t] (float px, float py, juce::Colour cc, float al, float s) {
            for (int j = 0; j < 6; ++j)
            {
                const float th = static_cast<float> (j) * 1.05f + static_cast<float> (t) * 0.7f;
                const float rr = (3.0f + 2.0f * std::sin (static_cast<float> (t) * 1.3f + static_cast<float> (j))) * s;
                mat::glow (g, { px + rr * std::cos (th), py + 0.5f * rr * std::sin (th) }, cc,
                           al * (0.6f + 0.4f * std::sin (static_cast<float> (t) * 2.0f + static_cast<float> (j))), 2.2f * s);
            }
        };
        juce::RectangleList<float> ring;
        for (int i = 0; i < 44; ++i)
        {
            const float th = static_cast<float> (i) / 44.0f * twoPi;
            ring.addWithoutMerging ({ cx + 60.0f * std::cos (th), cy + 8.0f + 14.0f * std::sin (th), 1.0f, 1.0f });
        }
        g.setColour (gssui::colours::dust.withAlpha (0.05f * a));
        g.fillRectList (ring);
        cloud (cx, cy, c, a * (on ? 1.0f - 0.4f * amt : 1.0f), 1.0f);
        if (on)
        {
            const auto& pr = prisms[chord];
            g.setFont (uiFont (type::least));
            for (int i = 0; i < pr.count; ++i)
            {
                const int st = pr.steps[static_cast<std::size_t> (i)];
                const float px = i == 0 ? cx - off : i == 1 ? cx + off : cx, py = i == 2 ? cy - 17.0f - 6.0f * width : cy;
                const juce::Colour pc = colourOf (gssvis::lightAt (std::clamp (0.45f + static_cast<float> (st) / 30.0f, 0.0f, 1.0f)));
                cloud (px, py, pc, a * (0.25f + 0.75f * amt) * (i == 2 ? 0.75f : 1.0f), i == 2 ? 0.8f : 1.0f);
                g.setColour (mat::paper.withAlpha (0.55f * a));
                const juce::String label = chord == 6 ? juce::String ("chord")
                                         : st == 12   ? "+8ve"
                                         : st == -12  ? juce::String (juce::CharPointer_UTF8 ("8ve\xe2\x86\x93"))
                                         : st == 7    ? "+5th"
                                                      : "+3rd";
                g.drawText (label, juce::Rectangle<float> (px - 20.0f, py + (i == 2 ? -18.0f : 10.0f), 40.0f, 11.0f), juce::Justification::centred, false);
            }
        }
    }
}
} // namespace

// ---- FX · ALL LAYERS: which effect is on in which layer (a bead each), each effect's master; the room's objects
void SpaceControls::buildFxAll()
{
    const int n = layersShown();
    auto& P = group ("effects", "Effects", "on each layer", { 16.0f, 596.0f, colW, 290.0f }, [this] {
        int on = 0;
        for (int k = 0; k < layersShown(); ++k)
            on += effectsOn ("layer" + juce::String (k + 1));
        return on > 0 ? juce::String (on) + " on across the layers" : juce::String ("none on");
    });
    // (the column: the names and the masters in its left half, a bead's column for every layer in its right)
    const float gx = 284.0f, gw = n > 1 ? std::min (40.0f, 294.0f / static_cast<float> (n - 1)) : 40.0f;  // (the last one's bead whole inside the column)
    const float hitW = std::min (26.0f, gw);
    for (int k = 0; k < n; ++k)
    {
        const float cx = gx + static_cast<float> (k) * gw;
        P.add<HitWidget> ("Column " + juce::String (k + 1), juce::Rectangle<float> (cx - hitW * 0.5f, 600.0f, hitW, 20.0f), [this, k] { select (Kind::layer, k); })
            .setTooltip ("Layer " + juce::String (k + 1) + ": its own effects");
        P.text ({ cx - 15.0f, 604.0f, 30.0f, 14.0f }, uiFont (type::least), mat::smoke, [k] { return juce::String (k + 1); }, juce::Justification::centredTop);
    }
    const auto rowY = [] (int e) { return 630.0f + static_cast<float> (e) * 26.0f + (e >= numEffects ? 10.0f : 0.0f); };
    for (int e = 0; e < numRows; ++e)
    {
        const float y = rowY (e);
        P.text ({ 24.0f, y - 8.0f, 84.0f, 14.0f }, uiFont (type::name), mat::smoke, [e] { return juce::String (effectNames[e]); }, juce::Justification::centredLeft)
            .tint = [this, e] {
            for (int k = 0; k < layersShown(); ++k)
                if (effectOn ("layer" + juce::String (k + 1), e))
                    return mat::paper;
            return mat::smoke;
        };
        auto& m = P.add<BarWidget> (juce::String (effectNames[e]) + " master", val (juce::String ("fx") + effectKeys[e] + "Master", [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; }),
                                    112.0f, y, 86.0f, "");
        m.valueBeside = true;  // (nine rows, 26 apart)
        m.setBounds (m.getBounds().withWidth (m.getWidth() + 62));
        m.colour = [] { return mat::tungsten; };
        m.live = [this, e] {
            for (int k = 0; k < layersShown(); ++k)
                if (effectOn ("layer" + juce::String (k + 1), e))
                    return true;
            return false;
        };
        m.setTooltip (juce::String ("Every layer's ") + juce::String (effectNames[e]).toLowerCase() + (e >= numEffects ? " chance" : "") + " scaled: its own times this. "
                      + effectAbout[e]);
        if (e == 6 || e == 7)  // (the crush and the zip: free or in key, every layer at once)
        {
            const juce::String mode = e == 6 ? "CrushMode" : "ZipMode";
            // (2026-11-23: free, in key, in chord in turn; the least of the layers' is where it is)
            const auto least = [this, mode] {
                int m = 2;
                for (int k2 = 0; k2 < std::max (1, layersShown()); ++k2)
                    m = std::min (m, juce::roundToInt (raw ("layer" + juce::String (k2 + 1) + mode)));
                return m;
            };
            auto& k = P.add<KeyWidget> (juce::String (effectNames[e]) + " in key", juce::Rectangle<float> (e == 6 ? 74.0f : 52.0f, y - 9.0f, 38.0f, 18.0f), 6.0f,
                                        [least] { return juce::String (least() == 2 ? "Chord" : least() == 1 ? "Key" : "Free"); },  // (2026-11-26: says which)
                                        [this, mode, least] {
                                            const float next = static_cast<float> ((least() + 1) % 3);
                                            std::vector<std::pair<juce::String, float>> changes;
                                            for (int k2 = 0; k2 < std::max (1, layersShown()); ++k2)
                                                changes.emplace_back ("layer" + juce::String (k2 + 1) + mode, next);
                                            putAll (changes);
                                        });
            k.isOn = [this, mode] {
                for (int k2 = 0; k2 < std::max (1, layersShown()); ++k2)
                    if (raw ("layer" + juce::String (k2 + 1) + mode) <= 0.5f)
                        return false;
                return true;
            };
            k.colour = [] { return mat::tungsten; };
            k.setTooltip ("Every layer's " + juce::String (effectNames[e]).toLowerCase()
                          + " free, kept to the key, or to the chord (the chord input's, else the key's triad) in turn");
        }
        for (int k = 0; k < n; ++k)
        {
            const float cx = gx + static_cast<float> (k) * gw;
            const juce::String id = "layer" + juce::String (k + 1);
            auto& b = P.add<PowerWidget> ("Bead " + juce::String (e) + " " + juce::String (k + 1), juce::Point<float> (cx, y), [this, id, e] { return effectOn (id, e); },
                                          [this, id, e] (bool on) { setEffect (id, e, on); });
            b.colour = [this, k] { return cloudColour (k); };
            b.strokeGroup = 1;  // (a stroke across the beads switches every one it passes)
            b.setTooltip ("Layer " + juce::String (k + 1) + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + effectNames[e] + " (click, or drag across several)");
        }
    }
    // (the beads lit by their amount under the master: a painter over the switches' own beads)
    P.painters.push_back ({ { gx - 20.0f, 614.0f, gw * static_cast<float> (std::max (1, n)) + 40.0f, 252.0f },
                            [this, gx, gw, n, rowY] (juce::Graphics& g) {
                                for (int e = 0; e < numRows; ++e)
                                    for (int k = 0; k < n; ++k)
                                    {
                                        const juce::String id = "layer" + juce::String (k + 1);
                                        if (! effectOn (id, e))
                                            continue;
                                        const float lit = std::clamp (0.3f + 0.7f * effectAmount (id, e) * raw (juce::String ("fx") + effectKeys[e] + "Master") / 100.0f, 0.0f, 1.0f)
                                                        * (silent (k) ? 0.3f : 1.0f);
                                        mat::glow (g, { gx + static_cast<float> (k) * gw, rowY (e) }, cloudColour (k), 0.35f * lit, 7.0f);
                                    }
                            },
                            false,
                            [this, n] {
                                juce::String s;
                                for (int e = 0; e < numRows; ++e)
                                {
                                    s << raw (juce::String ("fx") + effectKeys[e] + "Master");
                                    for (int k = 0; k < n; ++k)
                                    {
                                        const juce::String id = "layer" + juce::String (k + 1);
                                        s << (effectOn (id, e) ? juce::String (effectAmount (id, e), 3) : juce::String ("-")) << (silent (k) ? "s" : "");
                                    }
                                }
                                return s;
                            } });
    // (the glitches on the attacks too)
    auto& attacks = P.add<PowerWidget> ("Glitches on the attacks", juce::Point<float> (34.0f, 874.0f), [this] { return raw ("glitchAttacks") > 0.5f; },
                                        [this] (bool on) { put ("glitchAttacks", on ? 1.0f : 0.0f); });
    attacks.colour = [] { return mat::daylight; };
    attacks.setTooltip ("The glitches on the attacks too (ratchet and crush: the layers' mean chances)");
    P.text ({ 48.0f, 867.0f, 110.0f, 14.0f }, uiFont (type::name), mat::smoke, [] { return juce::String ("Attacks too"); }, juce::Justification::centredLeft).tint =
        [this] { return raw ("glitchAttacks") > 0.5f ? mat::paper : mat::smoke; };
    P.text ({ 164.0f, 867.0f, 426.0f, 14.0f }, uiFont (type::least), mat::quiet,
            [] { return juce::String ("A bead: on or off in a layer (drag across several). The bars scale every layer's own."); });
    // the room's objects: a switch and the one control that matters each
    auto& R = group ("objects", "The room", "shared by every layer", { 24.0f, 596.0f, colW, 138.0f }, [this] {
        juce::StringArray on;
        for (const auto kind : { Kind::well, Kind::fog, Kind::strings, Kind::glass })
            if (objectOn (kind))
                on.add (kind == Kind::well ? "Well" : kind == Kind::fog ? "Fog" : kind == Kind::strings ? "Strings" : "Glass");
        return on.isEmpty() ? juce::String ("empty") : on.joinIntoString (dotSep);
    });
    const auto cell = [this, &R] (Kind kind, float x, float y, const juce::String& name, const juce::String& knobName, Value v) {
        const int object = kind == Kind::well ? SpaceView::wellObject : kind == Kind::fog ? SpaceView::fogObject : SpaceView::stringsObject;
        R.mats.push_back ({ Panel::Mat::Is::well, { x, y, 138.0f, 132.0f }, 10.0f, {}, {} });
        auto& pw = R.add<PowerWidget> (name + " on", juce::Point<float> (x + 16.0f, y + 17.0f), [this, kind] { return objectOn (kind); },
                                       [this, kind, object] (bool on) {
                                           if (kind == Kind::glass)
                                           {
                                               for (int p = 0; p < gss::Room::maxPanes; ++p)
                                                   if (! on)
                                                       setObject (SpaceView::paneObject + p, false);
                                               if (on)
                                                   setObject (SpaceView::paneObject + sel.pane, true);
                                           }
                                           else
                                               setObject (object, on);
                                       });
        pw.colour = [this, kind] { return objectColour (kind); };
        R.add<HitWidget> ("Select " + name, juce::Rectangle<float> (x + 28.0f, y + 7.0f, 100.0f, 20.0f), [this, kind] { select (kind); }).setTooltip ("Its own controls");
        R.text ({ x + 30.0f, y + 10.0f, 100.0f, 14.0f }, mat::font (type::head, 1.6f), mat::smoke, [name] { return name.toUpperCase(); }, juce::Justification::centredLeft).tint =
            [this, kind] { return objectOn (kind) ? mat::paper : mat::smoke; };
        auto& k = R.add<KnobWidget> (name + " " + knobName, std::move (v), juce::Point<float> (x + 69.0f, y + 64.0f), 22.0f, knobName);
        k.colour = [this, kind] { return objectColour (kind); };
        k.live = [this, kind] { return objectOn (kind); };
        k.onTouch = [this, kind, object] {
            if (! objectOn (kind))
            {
                if (kind == Kind::glass)
                    setObject (SpaceView::paneObject + sel.pane, true);
                else
                    setObject (object, true);
            }
        };
    };
    const auto pctWords = [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; };
    cell (Kind::well, 24.0f, 600.0f, "Well", "Pull", val ("wellAmount", pctWords));
    cell (Kind::fog, 170.0f, 600.0f, "Fog", "Density", val ("fogAmount", pctWords));
    cell (Kind::strings, 316.0f, 600.0f, "Strings", "Resonance", val ("stringsAmount", pctWords));
    // (the glass: its three panes' tint together)
    Value tint;
    std::array<juce::RangedAudioParameter*, gss::Room::maxPanes> panes {};
    for (int p = 0; p < gss::Room::maxPanes; ++p)
        panes[static_cast<std::size_t> (p)] = param ("glass" + juce::String (p + 1) + "Amount");
    tint.get = [panes] {
        float s = 0.0f;
        for (auto* p : panes)
            s += p->getValue();
        return s / static_cast<float> (panes.size());
    };
    tint.set = [panes] (float v) {
        for (auto* p : panes)
            p->setValueNotifyingHost (std::clamp (v, 0.0f, 1.0f));
    };
    tint.begin = [panes] {
        for (auto* p : panes)
            p->beginChangeGesture();
    };
    tint.end = [panes] {
        for (auto* p : panes)
            p->endChangeGesture();
    };
    tint.text = [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + " %"; };
    tint.fallback = panes[0]->getDefaultValue();
    cell (Kind::glass, 462.0f, 600.0f, "Glass", "Tint", tint);
}

// ---- FX · a layer (or Classic's whole sound): its effects, a bay each, in the order they work
void SpaceControls::buildFxCloud (bool whole)
{
    const juce::String id = whole ? juce::String ("whole") : "layer" + juce::String (sel.layer + 1);
    const auto col = [this] { return selectedColour(); };
    constexpr float Y = 598.0f, W = 172.0f, H = 244.0f;  // (2026-11-14: cards, for the column)
    const auto onSaid = [this, id] (int from, int to) {
        return [this, id, from, to] {
            juce::StringArray on;
            for (int e = from; e < to; ++e)
                if (effectOn (id, e))
                    on.add (effectNames[e]);
            return on.isEmpty() ? juce::String ("none on") : on.joinIntoString (dotSep) + " on";
        };
    };
    // (three sub-sections; the first and the last open at first: the three do not fit together)
    auto& material = group ("material", "Material", "its partials", { 20.0f, 596.0f, colW, H + 4.0f }, onSaid (0, 3));
    auto& particles = group ("particles", "Particles", "its grains", { 566.0f, 596.0f, colW, H + 4.0f }, onSaid (3, numEffects), false);
    auto& glitches = group ("glitches", "Glitches", "by chance", { 932.0f, 596.0f, colW, 128.0f }, onSaid (numEffects, numRows));
    for (int e = 0; e < numEffects; ++e)
    {
        auto& P = e < 3 ? material : particles;
        const float x = 24.0f + static_cast<float> (e) * 182.0f;
        const auto on = [this, id, e] { return effectOn (id, e); };
        const auto touch = [this, id, e] {
            if (! effectOn (id, e))
                setEffect (id, e, true);
        };
        P.mats.push_back ({ Panel::Mat::Is::bay, { x, Y, W, H }, 14.0f, [on] { return on() ? 1.0f : 0.0f; }, col });
        auto& pw = P.add<PowerWidget> (juce::String (effectNames[e]) + " on", juce::Point<float> (x + 20.0f, Y + 21.0f), on, [this, id, e] (bool v) { setEffect (id, e, v); });
        pw.colour = col;
        pw.setTooltip (juce::String ("Switch ") + effectNames[e] + " on or off");
        P.text ({ x + 34.0f, Y + 14.0f, 110.0f, 14.0f }, mat::font (type::head, 1.6f), mat::smoke, [e] { return juce::String (effectNames[e]).toUpperCase(); },
                juce::Justification::centredLeft)
            .tint = [on] { return on() ? mat::paper : mat::smoke; };
        auto& diagram = P.add<ApertureWidget> (juce::String (effectNames[e]) + " picture", juce::Rectangle<float> (x + 10.0f, Y + 34.0f, W - 20.0f, 44.0f),
                                               [this, id, e, on, col] (juce::Graphics& g, juce::Rectangle<float> r, float, bool, bool) {
                                                   effectPicture (g, r, e, on(), on() ? 1.0f : 0.35f, col(), [this, &id] (const char* key) { return raw (id + key); },
                                                                  juce::Time::getMillisecondCounterHiRes() * 0.001);
                                               },
                                               [] { return false; }, nullptr);
        diagram.colour = col;
        diagram.moves = on;
        diagram.setTooltip (effectAbout[e]);
        const float kx = x + W * 0.5f, ky = Y + 112.0f, r = 24.0f;
        const auto pctWords = [] (float v) { return mat::pct (v / 100.0f); };
        if (e == 0)
        {
            auto& k = P.add<KnobWidget> ("Stretch", val (id + "Stretch", [] (float v) { return mat::pct (v / 100.0f, true); }), juce::Point<float> (kx, ky), r, "Stretch",
                                         [this, id] {
                                             const float s = raw (id + "Stretch") / 100.0f;
                                             const bool free = juce::roundToInt (raw (id + "StretchMode")) == 1;
                                             if (std::abs (s) < 0.03f)
                                                 return juce::String ("As it is");
                                             if (s < 0.0f)
                                                 return juce::String ("Pressed together") + (s < -0.5f ? ": dull, close" : "");
                                             return juce::String (s < 0.35f ? "A little wider" : s < 0.7f ? "Bell-like" : "Metallic") + (free ? ", out of tune" : "");
                                         });
            k.colour = col;
            k.live = on;
            k.onTouch = touch;
            k.setTooltip ("Its partials pulled apart (right) or pressed together (left) about the lowest strong one: bell-like, glassy, metallic");
            auto& s = P.add<SegWidget> ("Stretch mode", juce::Point<float> (x + 26.0f, Y + 212.0f),
                                        std::vector<SegWidget::Item> { { "Free", "Left where the stretch puts them (out of tune)" }, { "Key", "Snapped onto notes of the key again" } },
                                        [this, id] { return 1 - std::clamp (juce::roundToInt (raw (id + "StretchMode")), 0, 1); },  // (2026-11-26: Free first, as everywhere)
                                        [this, id, touch] (int i) {
                                            put (id + "StretchMode", static_cast<float> (1 - i));
                                            touch();
                                        });
            s.colour = col;
            s.live = on;
        }
        else if (e == 1)
        {
            auto& k = P.add<KnobWidget> ("Strip amount", val (id + "StripAmount", pctWords), juce::Point<float> (kx, ky), r, "Amount", [this, id] {
                const float amt = raw (id + "StripAmount") / 100.0f;
                return juce::roundToInt (raw (id + "Strip")) != 2 ? "Its loudest " + juce::String (std::max (1, juce::roundToInt (12.0f * (1.0f - 0.8f * amt)))) + " partials left"
                                                                   : "Its loudest " + juce::String (juce::roundToInt (12.0f * 0.6f * amt)) + " taken away";
            });
            k.colour = col;
            k.live = on;
            k.onTouch = touch;
            k.setTooltip ("How far the strip goes");
            auto& s = P.add<SegWidget> ("Strip mode", juce::Point<float> (x + 12.0f, Y + 212.0f),
                                        std::vector<SegWidget::Item> { { "Skeleton", "Only its loudest partials left (and less noise)" },
                                                                       { "Shadow", "Its loudest taken away: the quiet ones and the noise left" } },
                                        [this, id] { return juce::roundToInt (raw (id + "Strip")) == 2 ? 1 : 0; },
                                        [this, id, touch] (int i) {
                                            put (id + "Strip", static_cast<float> (i + 1));
                                            touch();
                                        });
            s.colour = col;
            s.live = on;
        }
        else if (e == 2)
        {
            auto& k = P.add<KnobWidget> ("Excite", val (id + "Excite", pctWords), juce::Point<float> (kx, ky), r, "Excite",
                                         [] { return juce::String ("In-key harmonics added above it"); });
            k.colour = col;
            k.live = on;
            k.onTouch = touch;
            k.setTooltip ("Harmonics of its strong partials added, only those landing on notes of the key (nothing added below)");
            auto& s = P.add<SegWidget> ("Excite mode", juce::Point<float> (x + 26.0f, Y + 212.0f),
                                        std::vector<SegWidget::Item> { { "Key", "Only on notes of the key; nothing added below" },
                                                                       { "Chord", "Only on the chord's notes: the chord input's, else the key's triad on the note" } },
                                        [this, id] { return std::clamp (juce::roundToInt (raw (id + "ExciteMode")), 0, 1); },
                                        [this, id, touch] (int i) {
                                            put (id + "ExciteMode", static_cast<float> (i));
                                            touch();
                                        });
            s.colour = col;
            s.live = on;
        }
        else if (e == 3)
        {
            auto& k = P.add<KnobWidget> ("Disperse time", val (id + "Disperse", [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }), juce::Point<float> (kx, ky),
                                         r, "Time", [this, id] {
                                             const float ms = raw (id + "Disperse");
                                             return ms < 8.0f ? juce::String ("All at once") : ms < 90.0f ? juce::String ("A quick shimmer") : ms < 200.0f ? juce::String ("A strum")
                                                                                                                                                         : juce::String ("A slow cascade");
                                         });
            k.colour = col;
            k.live = on;
            k.onTouch = touch;
            k.setTooltip ("Its frequencies arriving one after another: each band of it up to this much later (needs a grain shape above 0; from the next note)");
            auto& s = P.add<SegWidget> ("Disperse order", juce::Point<float> (x + 10.0f, Y + 196.0f),
                                        std::vector<SegWidget::Item> { { "Random", "A new order with each note" }, { "Low first", "Rising" }, { "High first", "Falling" } },
                                        [this, id] { return std::clamp (juce::roundToInt (raw (id + "DisperseOrder")), 0, 2); },
                                        [this, id, touch] (int i) {
                                            put (id + "DisperseOrder", static_cast<float> (i));
                                            touch();
                                        },
                                        false, W - 20.0f, true);
            s.colour = col;
            s.live = on;
        }
        else
        {
            std::vector<SegWidget::Item> chords;
            for (int c = 1; c <= 6; ++c)
                chords.push_back ({ juce::String (juce::CharPointer_UTF8 (prisms[c].shortName)),
                                    c == 6 ? juce::String ("The chord input's notes (Chord in, HARMONY on MAIN; else the key's triad and octave)")
                                           : GssAudioProcessor::prismNames()[c] });
            auto& s = P.add<SegWidget> ("Prism chord", juce::Point<float> (x + 16.0f, Y + 84.0f), chords,
                                        [this, id] { return std::clamp (juce::roundToInt (raw (id + "Prism")), 1, 6) - 1; },
                                        [this, id, touch] (int i) {
                                            put (id + "Prism", static_cast<float> (i + 1));
                                            touch();
                                        },
                                        false, W - 32.0f, true);
            s.colour = col;
            s.live = on;
            auto& w_ = P.add<KnobWidget> ("Prism width", val (id + "PrismWidth", pctWords), juce::Point<float> (x + 46.0f, Y + 166.0f), 21.0f, "Width");
            auto& a_ = P.add<KnobWidget> ("Prism amount", val (id + "PrismAmount", pctWords), juce::Point<float> (x + W - 46.0f, Y + 166.0f), 21.0f, "Amount");
            for (auto* k : { &w_, &a_ })
            {
                k->colour = col;
                k->live = on;
                k->onTouch = touch;
            }
            w_.setTooltip ("How far apart its copies sit");
            a_.setTooltip (classic ? "How many of its grains each copy has. Classic: in the tiles only (a shape above 0.4)"
                                   : "How many of its grains each copy has (the layer and its copies together as loud as the layer alone); from the next note");
        }
    }
    // The glitches, by chance (2026-11-10): the layer's own four, here beside its effects (before: only
    // as beads on ALL LAYERS, and Classic's whole sound had no way to them at all).
    for (int e = numEffects; e < numRows; ++e)
    {
        auto& P = glitches;
        const float top = Y + 2.0f + static_cast<float> (e - numEffects) * 30.0f;  // (its row's)
        const juce::String name = effectNames[e];
        const auto on = [this, id, e] { return effectOn (id, e); };
        auto& pw = P.add<PowerWidget> (name + " on", juce::Point<float> (946.0f, top + 13.0f), on, [this, id, e] (bool v) { setEffect (id, e, v); });
        pw.colour = col;
        pw.setTooltip ("Switch " + name + " on or off. " + effectAbout[e]);
        P.text ({ 962.0f, top + 6.0f, 70.0f, 14.0f }, uiFont (type::name), mat::smoke, [name] { return name; }, juce::Justification::centredLeft).tint =
            [on] { return on() ? mat::paper : mat::smoke; };
        if (e == 6 || e == 7)  // (the crush and the zip: free or in key)
        {
            // (2026-11-26, docs/art/harmony_main.html: the three side by side, the one chosen lit, as
            // every Free / Key / Chord on the page)
            const juce::String mode = id + (e == 6 ? "CrushMode" : "ZipMode");
            auto& k = P.add<SegWidget> (name + " mode", juce::Point<float> (1036.0f, top + 1.0f),
                                        std::vector<SegWidget::Item> { { "Free", "Out of tune, as it comes" },
                                                                       { "Key", "Kept to the key" },
                                                                       { "Chord", "Kept to the chord: the chord input's, else the key's triad on the note" } },
                                        [this, mode] { return std::clamp (juce::roundToInt (raw (mode)), 0, 2); },
                                        [this, mode] (int i) { put (mode, static_cast<float> (i)); }, false, 126.0f);
            k.colour = col;
            k.live = on;
        }
        auto& chance = P.add<BarWidget> (name + " chance", val (id + effectKeys[e], [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; }), 1180.0f, top + 13.0f, 244.0f, "");
        chance.valueBeside = true;
        chance.setBounds (chance.getBounds().withWidth (chance.getWidth() + 62));
        chance.colour = col;
        chance.live = on;
        chance.onTouch = [this, id, e] {
            if (! effectOn (id, e))
                setEffect (id, e, true);
        };
        chance.setTooltip ("How often: the chance of it for each grain. " + juce::String (effectAbout[e]));
    }
}

// ---- FX · an object: its controls; what it takes from each layer, live
void SpaceControls::takes (Panel& P, float left, float y, float width, const juce::String& label, int object, std::function<juce::String()> more)
{
    juce::ignoreUnused (label);  // (its sub-section's heading says it)
    const int rows = classic ? 1 : layersShown();
    // (2026-11-10: up to 16 layers: past eight, two columns of them)
    const int perColumn = rows > 8 ? (rows + 1) / 2 : rows;
    const float columnW = rows > 8 ? (width - 24.0f) * 0.5f : std::min (width, 400.0f);
    for (int k = 0; k < rows; ++k)
    {
        const float x = left + static_cast<float> (k / perColumn) * (columnW + 24.0f), w = columnW;
        const float yy = y + 40.0f + static_cast<float> (k % perColumn) * 32.0f;
        const int which = classic ? SpaceView::whole : k;
        P.text ({ x + 20.0f, yy - 7.0f, 70.0f, 14.0f }, uiFont (type::name), mat::smoke,
                [this, k] { return classic ? juce::String ("Sound") : "Layer " + juce::String (k + 1); }, juce::Justification::centredLeft);
        P.painters.push_back ({ { x, yy - 10.0f, 16.0f, 20.0f },
                                [this, x, yy, k, which] (juce::Graphics& g) {
                                    const bool off = ! classic && silent (k);
                                    mat::bead (g, { x + 7.0f, yy }, classic ? mat::tungsten : cloudColour (k), off ? 0.0f : 0.3f + 0.7f * std::min (1.0f, room.cloudLight (which)), off,
                                               false, 2.8f);
                                },
                                false, [this, which, k] { return juce::String (room.cloudLight (which), 2) + (! classic && silent (k) ? "s" : ""); } });
        Value v;
        v.get = [this, object, which] { return std::clamp (room.takesFrom (object, which), 0.0f, 1.0f); };
        v.set = [] (float) {};
        v.text = [] (float u) { return juce::String (juce::roundToInt (u * 100.0f)) + " %"; };
        auto& b = P.add<BarWidget> ("", v, x + 92.0f, yy, w - 92.0f - 70.0f, "");
        b.readOnly = true;
        b.valueBeside = true;
        b.setBounds (b.getBounds().withWidth (b.getWidth() + 74));
        b.colour = [this, k] { return classic ? mat::tungsten : cloudColour (k); };
        b.live = [this, k] { return classic || ! silent (k); };
    }
    if (more)
        P.text ({ left, y + 40.0f + static_cast<float> (perColumn) * 32.0f + 4.0f, width, 40.0f }, uiFont (type::least), mat::smoke, std::move (more), juce::Justification::topLeft, true)
            .lineSpacing = 3.0f;
}

void SpaceControls::buildObject (Kind kind)
{
    // (its controls, then what it takes from each layer now: a sub-section each)
    const int takesRows = classic ? 1 : layersShown(), takesPer = takesRows > 8 ? (takesRows + 1) / 2 : takesRows;
    const float controlsH = kind == Kind::well ? 190.0f : kind == Kind::fog ? 214.0f : 186.0f;
    const float takesH = 16.0f + 32.0f * static_cast<float> (takesPer) + (kind == Kind::strings ? 40.0f : 0.0f);
    auto& P = group ("controls", kind == Kind::well ? "Its pull" : kind == Kind::fog ? "The fog" : "The strings",
                     kind == Kind::fog ? juce::String() : juce::String ("or drag it in the room"), { 16.0f, 596.0f, colW, controlsH });
    auto& T = group ("takes", kind == Kind::well ? "Pulling now" : kind == Kind::fog ? "Going into it now" : "Setting them ringing", "from each layer",
                     { 0.0f, 0.0f, colW, takesH });
    const auto col = [this, kind] { return objectColour (kind); };
    const auto live = [this, kind] { return objectOn (kind); };
    const int object = kind == Kind::well ? SpaceView::wellObject : kind == Kind::fog ? SpaceView::fogObject : SpaceView::stringsObject;
    const auto touch = [this, kind, object] {
        if (! objectOn (kind))
            setObject (object, true);
    };
    const auto pctWords = [] (float v) { return mat::pct (v / 100.0f); };
    const auto knob = [&] (const juce::String& name, const juce::String& id, juce::Point<float> c, float r, std::function<juce::String()> sub, float subW,
                           const juce::String& tip) -> KnobWidget& {
        auto& k = P.add<KnobWidget> (name, val (id, pctWords), c, r, name, std::move (sub), subW);
        k.colour = col;
        k.live = live;
        k.onTouch = touch;
        k.setTooltip (tip);
        return k;
    };
    const auto bar = [&] (const juce::String& name, const juce::String& id, float x, float y, float w, std::function<juce::String (float)> words,
                          std::function<juce::String()> sub = {}) -> BarWidget& {
        auto& b = P.add<BarWidget> (name, val (id, std::move (words)), x, y, w, name, std::move (sub));
        b.asRow (70.0f);
        b.colour = col;
        b.live = live;
        b.onTouch = touch;
        return b;
    };
    const auto pan = [] (float v) { return mat::panText (v / 100.0f); };
    if (kind == Kind::well)
    {
        knob ("Pull", "wellAmount", { 96.0f, 648.0f }, 38.0f,
              [this] {
                  const float s = raw ("wellAmount") / 100.0f;
                  const int m = juce::roundToInt (raw ("wellMode"));
                  if (m == 1)
                      return "At its centre: " + juce::String (1.0f + 3.0f * s, 1) + " times as long, " + minus
                           + juce::String (std::abs (12.0f * std::log2 (1.0f - 0.75f * s)), 1) + " semitones by its end";
                  if (m == 2)
                      return "At its centre: " + juce::String (juce::roundToInt (1.0f + 6.0f * s)) + " steps down the scale";
                  return "At its centre, by a grain's end: " + minus + juce::String (std::abs (12.0f * std::log2 (1.0f - 0.55f * s)), 1) + " semitones, "
                       + juce::String (juce::roundToInt (60.0f * s)) + " % quieter";
              },
              160.0f, "How strongly it pulls: grains born near it slow down (their pitch falling), slide towards it and fade");
        bar ("Reach", "wellSize", 300.0f, 616.0f, 190.0f, pctWords).setTooltip ("How far round it the grains feel it (or drag its ring in the room)");
        bar ("Pan", "wellX", 300.0f, 646.0f, 190.0f, pan);
        bar ("Distance", "wellDistance", 300.0f, 676.0f, 190.0f, pctWords);
        // (2026-11-09) what it does to them
        P.text ({ 230.0f, 708.0f, 120.0f, 14.0f }, uiFont (type::name), mat::smoke, [] { return juce::String ("Mode"); });
        auto& mode = P.add<SegWidget> ("Well mode", juce::Point<float> (230.0f, 728.0f),
                                       std::vector<SegWidget::Item> { { "Sink", "They slow and sink a little (as before)" },
                                                                      { "Black hole", "They live longer, dive up to two octaves, and near its centre stick and flutter" },
                                                                      { "Fall in key", "They fall step by step down the scale, an octave at its centre" } },
                                       [this] { return std::clamp (juce::roundToInt (raw ("wellMode")), 0, 2); },
                                       [this, touch] (int i) {
                                           put ("wellMode", static_cast<float> (i));
                                           touch();
                                       });
        mode.colour = col;
        mode.live = live;
        takes (T, 0.0f, -30.0f, colW, "Pulling now", SpaceView::wellObject);
    }
    else if (kind == Kind::fog)
    {
        const auto fogAt = [this] (float z) {
            const float a = raw ("fogAmount") / 100.0f;
            return std::sqrt (std::max (0.0f, 1.0f - std::exp (-4.0f * a * z * z)));
        };
        knob ("Density", "fogAmount", { 96.0f, 648.0f }, 38.0f,
              [fogAt] {
                  return "Half-way back " + juce::String (juce::roundToInt (100.0f * fogAt (0.5f))) + " %, at the back " + juce::String (juce::roundToInt (100.0f * fogAt (1.0f)))
                       + " % of it";
              },
              160.0f, "How fast the fog thickens towards the back of the room: the further back a grain, the more of it is scattered into a ringing haze");
        knob ("Tail", "fogTail", { 262.0f, 648.0f }, 30.0f,
              [this] {
                  const float m = 0.25f * std::pow (16.0f, raw ("fogTail") / 100.0f);
                  return "Rings " + juce::String (0.5f * m, 1) + " s (lows) to " + juce::String (7.0f * m, 1) + " s (highs)";
              },
              130.0f, "How long the haze rings");
        knob ("In key", "fogInKey", { 420.0f, 648.0f }, 30.0f,
              [this] {
                  return raw ("fogInKey") < 3.0f ? juce::String ("Its tail as it is")
                                                 : juce::String (juce::roundToInt (raw ("fogTuning")) == 1 ? "Its tail settling onto the chord's notes"
                                                                                                            : "Its tail settling onto the key's notes");
              },
              130.0f, "How fast its tail settles into the key's notes (or the chord's)");
        auto& fogTuning = P.add<SegWidget> ("Fog tuning", juce::Point<float> (488.0f, 624.0f),
                                            std::vector<SegWidget::Item> { { "Key", "Its tail onto the key's notes" },
                                                                           { "Chord", "Onto the chord's: the chord input's, else the key's triad on the note" } },
                                            [this] { return std::clamp (juce::roundToInt (raw ("fogTuning")), 0, 1); },
                                            [this, touch] (int i) {
                                                put ("fogTuning", static_cast<float> (i));
                                                touch();
                                            });
        fogTuning.colour = col;
        fogTuning.live = live;
        P.text ({ 24.0f, 790.0f, 560.0f, 14.0f }, uiFont (type::least), mat::quiet,
                [] { return juce::String ("The fog has no place of its own: push a layer back (SPACE) to send more of it in"); });
        takes (T, 0.0f, -30.0f, colW, "Going into it now", SpaceView::fogObject);
    }
    else
    {
        knob ("Resonance", "stringsAmount", { 96.0f, 648.0f }, 38.0f, [] { return juce::String ("How strongly they answer"); }, 160.0f,
              "How much the grains near them set them ringing");
        knob ("Decay", "stringsDecay", { 262.0f, 648.0f }, 30.0f,
              [this] { return "A3 rings " + juce::String (3.16f * 0.3f * std::pow (10.0f, raw ("stringsDecay") / 100.0f), 1) + " s"; }, 130.0f, "How long they ring");
        P.text ({ 372.0f, 604.0f, 120.0f, 14.0f }, uiFont (type::name), mat::smoke, [] { return juce::String ("Tuning"); });
        auto& tuning = P.add<SegWidget> ("Tuning", juce::Point<float> (372.0f, 624.0f),
                                         std::vector<SegWidget::Item> { { "Key", "Every note of the key, E2 to E6" },
                                                                        { "Chord", "Only the strings of the chord: the chord input's, else the key's triad on the note" } },
                                         [this] { return std::clamp (juce::roundToInt (raw ("stringsTuning")), 0, 1); },
                                         [this, touch] (int i) {
                                             put ("stringsTuning", static_cast<float> (i));
                                             touch();
                                         });
        tuning.colour = col;
        tuning.live = live;
        P.text ({ 372.0f, 656.0f, 210.0f, 40.0f }, uiFont (type::least), mat::ash,
                [this] {
                    static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
                    if (juce::roundToInt (raw ("stringsTuning")) == 0)
                        return juce::String (room.stringCount()) + " strings, E2 to E6, in the key";
                    juce::StringArray notes;
                    for (const auto pc : room.chordNow())
                        if (pc >= 0)
                            notes.add (names[pc % 12]);
                    return notes.isEmpty() ? juce::String ("Only the chord's strings take it up") : "Only " + notes.joinIntoString (" ") + " take it up";
                },
                juce::Justification::topLeft, true)
            .lineSpacing = 3.0f;
        bar ("Distance", "stringsDistance", 442.0f, 716.0f, 80.0f, pctWords);
        takes (T, 0.0f, -30.0f, colW, "Setting them ringing", SpaceView::stringsObject, [this] {
            const auto ringing = room.ringingNotes();
            return ringing.isEmpty() ? juce::String ("Silent") : "Ringing: **" + ringing.joinIntoString (" ").substring (0, 40) + "**";
        });
    }
}

void SpaceControls::buildGlass()
{
    static const char* const swatch[] { "A", "E", "I", "O", "U", "\xe2\x99\xaa" };
    static const char* const formants[] { "800 / 1150 / 2900 Hz", "400 / 1600 / 2700 Hz", "280 / 2250 / 2900 Hz", "450 / 800 / 2830 Hz", "325 / 700 / 2530 Hz", "" };
    for (int i = 0; i < gss::Room::maxPanes; ++i)
    {
        const float x = 24.0f + static_cast<float> (i) * 620.0f, Y = 572.0f, W = 572.0f, H = 368.0f;  // (2026-11-14: one to a sub-section, the column's width)
        const juce::String id = "glass" + juce::String (i + 1);
        static const char* const kinds[] { "tint", "talking", "frosted", "shattered", "shifted" };
        auto& P = group ("pane" + juce::String (i + 1), "Glass " + juce::String (i + 1), {}, { x - 2.0f, Y - 2.0f, colW, H + 4.0f },
                         [this, id] {
                             return raw (id + "On") > 0.5f ? juce::String (kinds[std::clamp (juce::roundToInt (raw (id + "Type")), 0, 4)]) + dotSep
                                                                    + juce::String (juce::roundToInt (raw (id + "Amount"))) + " %"
                                                             : juce::String ("off");
                         },
                         i == sel.pane);
        const auto colourNow = [this, id] { return SpaceView::glassColour (static_cast<gss::GlassColour> (std::clamp (juce::roundToInt (raw (id + "Colour")), 0, 5))); };
        const auto live = [this, id] { return raw (id + "On") > 0.5f; };
        const auto touch = [this, id, i] {
            sel.pane = i;
            if (raw (id + "On") <= 0.5f)
                setObject (SpaceView::paneObject + i, true);
        };
        P.mats.push_back ({ Panel::Mat::Is::bay, { x, Y, W, H }, 14.0f, [live] { return live() ? 1.0f : 0.0f; }, colourNow });
        auto& pw = P.add<PowerWidget> ("Glass " + juce::String (i + 1) + " on", juce::Point<float> (x + 20.0f, Y + 21.0f), live,
                                       [this, i] (bool on) {
                                           sel.pane = i;
                                           setObject (SpaceView::paneObject + i, on);
                                       });
        pw.colour = colourNow;
        P.text ({ x + 34.0f, Y + 14.0f, 120.0f, 14.0f }, mat::font (type::head, 1.6f), mat::smoke, [i] { return "GLASS " + juce::String (i + 1); }, juce::Justification::centredLeft)
            .tint = [live] { return live() ? mat::paper : mat::smoke; };
        // (2026-11-09) Its kind: coloured, talking, frosted, shattered, shifted (its controls below
        // follow it: the panel made again)
        const int type = std::clamp (juce::roundToInt (raw (id + "Type")), 0, 4);
        auto& kind = P.add<SegWidget> ("Glass " + juce::String (i + 1) + " kind", juce::Point<float> (x + 8.0f, Y + 40.0f),
                                       std::vector<SegWidget::Item> { { "Tint", "Coloured: a vowel's formants or the chord's notes" },
                                                                      { "Talk", "Talking: a new vowel every beat, eighth or sixteenth" },
                                                                      { "Frost", "Frosted: a blurred ghost of what passes, dying away" },
                                                                      { "Shard", "Shattered: shards of it thrown later, anywhere, some reversed" },
                                                                      { "Shift", "Shifted: every partial moved by the same hertz (metal, bells)" } },
                                       [this, id] { return std::clamp (juce::roundToInt (raw (id + "Type")), 0, 4); },
                                       [this, id, touch] (int t) {
                                           put (id + "Type", static_cast<float> (t));
                                           touch();
                                           ++sel.version;  // (its controls: the panel made again)
                                       },
                                       false, W - 16.0f);
        kind.colour = colourNow;
        kind.live = live;
        const auto glassBar = [&] (const juce::String& name, const juce::String& suffix, float bx, float by, float bw, std::function<juce::String (float)> words) -> BarWidget& {
            auto& b = P.add<BarWidget> ("Glass " + juce::String (i + 1) + " " + name, val (id + suffix, std::move (words)), bx, by, bw, name);
            b.colour = colourNow;
            b.live = live;
            b.onTouch = touch;
            return b;
        };
        const auto glassSeg = [&] (const juce::String& name, const juce::String& suffix, float sx, float sy, std::vector<SegWidget::Item> items) {
            auto& g = P.add<SegWidget> ("Glass " + juce::String (i + 1) + " " + name, juce::Point<float> (sx, sy), std::move (items),
                                        [this, id, suffix] { return juce::roundToInt (raw (id + suffix)); },
                                        [this, id, suffix, touch] (int v) {
                                            put (id + suffix, static_cast<float> (v));
                                            touch();
                                        },
                                        false, 110.0f);  // (right edges with the kinds' above)
            g.colour = colourNow;
            g.live = live;
        };
        if (type == 1)
            glassBar ("Vowels", "Tone", x + 16.0f, Y + 96.0f, W - 32.0f, [] (float v) {
                return juce::String (v < 33.33f ? "A vowel a beat" : v < 66.67f ? "A vowel an eighth" : "A vowel a sixteenth");
            });
        else if (type == 2)
        {
            glassBar ("Ghost", "Tone", x + 16.0f, Y + 96.0f, W - 154.0f, [] (float v) { return juce::String (0.1 * std::pow (10.0, v / 100.0), 2) + " s"; });
            glassSeg ("Tuning", "Tuning", x + W - 118.0f, Y + 84.0f, { { "Free", "The ghost as it is" }, { "Key", "The ghost's power on the key's notes" } });
        }
        else if (type == 3)
            glassBar ("Throw", "Tone", x + 16.0f, Y + 96.0f, W - 32.0f, [] (float v) { return "Up to " + juce::String (juce::roundToInt (50.0f + 5.5f * v)) + " ms later"; });
        else if (type == 4)
        {
            glassBar ("Shift", "Shift", x + 16.0f, Y + 96.0f, W - 154.0f, [] (float v) { return (v >= 0.0f ? "+" : minus) + juce::String (juce::roundToInt (std::abs (v))) + " Hz"; });
            glassSeg ("Random", "ShiftMode", x + W - 118.0f, Y + 84.0f, { { "Fixed", "By the amount set" }, { "Rand", "A new random amount every 150 ms" } });
            glassSeg ("Tuning", "Tuning", x + W - 118.0f, Y + 116.0f, { { "Free", "Metal, bells, out of the key" }, { "Key", "Moved into the key afterwards" } });
        }
        if (type == 0)
            P.mats.push_back ({ Panel::Mat::Is::well, { x + 12.0f, Y + 74.0f, W - 24.0f, 52.0f }, 10.0f, {}, {} });
        for (int c = 0; c < (type == 0 ? 6 : 0); ++c)
        {
            const float step = (W - 32.0f) / 6.0f, sx = x + 16.0f + static_cast<float> (c) * step + (step - 36.0f) * 0.5f, sy = Y + 78.0f;
            const auto tint = SpaceView::glassColour (static_cast<gss::GlassColour> (c));
            auto& key = P.add<KeyWidget> ("Glass " + juce::String (i + 1) + " colour " + juce::String (c), juce::Rectangle<float> (sx, sy, 36.0f, 44.0f), 7.0f,
                                          [] { return juce::String(); },
                                          [this, id, c, touch] {
                                              put (id + "Colour", static_cast<float> (c));
                                              touch();
                                          });
            key.isOn = [this, id, c] { return juce::roundToInt (raw (id + "Colour")) == c; };
            key.colour = [tint] { return tint; };
            key.setTooltip (c == 5 ? juce::String ("The chord's notes: the chord input's, else the key's triad on the note") : juce::String ("Vowel ") + swatch[c] + " (" + formants[c] + ")");
            // (unchosen: no key, only its bead and letter)
            key.bare = true;
            key.overlay = [tint, live, c] (juce::Graphics& g, juce::Rectangle<float> r, bool on, bool hot) {
                mat::bead (g, { r.getCentreX(), r.getY() + 13.0f }, tint, (live() ? 1.0f : 0.45f) * (on ? 1.0f : hot ? 0.55f : 0.3f), false, false, 3.4f);
                g.setFont (uiFont (12.0f));
                g.setColour (on ? mat::paper : mat::smoke);
                g.drawText (juce::String (juce::CharPointer_UTF8 (swatch[c])), juce::Rectangle<float> (r.getX(), r.getY() + 23.0f, r.getWidth(), 16.0f),
                            juce::Justification::centred, false);
            };
            key.live = live;
        }
        P.text ({ x + 16.0f, Y + 140.0f, W - 32.0f, 14.0f }, uiFont (type::least), mat::ash, [this, id] {
            const int t = std::clamp (juce::roundToInt (raw (id + "Type")), 0, 4);
            if (t == 1)
                return juce::String ("a, i, u, e, o: one after another, on the beat");
            if (t == 2)
                return juce::String ("What passes leaves a fading ghost");
            if (t == 3)
                return juce::String ("Shards thrown later, some reversed or an octave up");
            if (t == 4)
                return juce::String();
            const int c = std::clamp (juce::roundToInt (raw (id + "Colour")), 0, 5);
            if (c == 5)
            {
                static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
                juce::StringArray notes;
                for (const auto pc : room.chordNow())
                    if (pc >= 0)
                        notes.add (names[pc % 12]);
                return "The chord's notes" + (notes.isEmpty() ? juce::String() : ": " + notes.joinIntoString (" "));
            }
            return juce::String ("Vowel ") + swatch[c] + ": " + formants[c];
        });
        auto& tintKnob = P.add<KnobWidget> ("Glass " + juce::String (i + 1) + " tint", val (id + "Amount", [] (float v) { return mat::pct (v / 100.0f); }),
                                            juce::Point<float> (x + 86.0f, Y + 214.0f), 30.0f, "Tint",
                                            [this, id] { return juce::String (juce::roundToInt (100.0f * std::min (0.95f, raw (id + "Amount") / 100.0f))) + " % of grains inside"; },
                                            116.0f);
        tintKnob.colour = colourNow;
        tintKnob.live = live;
        tintKnob.onTouch = touch;
        tintKnob.setTooltip ("How much of a grain inside it passes through the glass (at most 95 %; the rest as it was)");
        const auto bar = [&] (const juce::String& name, const juce::String& suffix, float y, std::function<juce::String (float)> words) {
            auto& b = P.add<BarWidget> ("Glass " + juce::String (i + 1) + " " + name, val (id + suffix, std::move (words)), x + 176.0f, y, W - 200.0f, name);
            b.colour = colourNow;
            b.live = live;
            b.onTouch = touch;
        };
        bar ("Size", "Size", Y + 190.0f, [] (float v) { return mat::pct (v / 100.0f); });
        bar ("Pan", "X", Y + 242.0f, [] (float v) { return mat::panText (v / 100.0f); });
        bar ("Distance", "Distance", Y + 294.0f, [] (float v) { return mat::pct (v / 100.0f); });
        P.text ({ x + 16.0f, Y + 326.0f, W - 32.0f, 36.0f }, uiFont (type::least), mat::smoke,
                [this, i, live] {
                    if (! live())
                        return juce::String ("Off: click its lamp, or drag it into the room");
                    juce::StringArray parts;
                    const int rows = classic ? 1 : layersShown();
                    for (int k = 0; k < rows; ++k)
                    {
                        const float share = room.takesFrom (SpaceView::paneObject + i, classic ? SpaceView::whole : k);
                        if (share > 0.01f)
                            parts.add ((classic ? juce::String ("Sound") : "Layer " + juce::String (k + 1)) + " **" + juce::String (juce::roundToInt (100.0f * share)) + " %**");
                    }
                    return parts.isEmpty() ? juce::String ("No layer in it now: drag it under a light") : "Through it now: " + parts.joinIntoString (", ");
                },
                juce::Justification::topLeft, true)
            .lineSpacing = 3.0f;
    }
}

// ---- FX · the presets (2026-11-10): opened by their key beside the title, the factory presets as
// cards with a picture each, in place of the page's controls; closed by the key again
void SpaceControls::buildSoundBrowser()
{
    auto& P = *panel;
    if (! classic)
    {
        P.text ({ 0.0f, bodyTop + 5.0f, 60.0f, 14.0f }, uiFont (type::least), mat::quiet, [] { return juce::String ("Apply to"); }, juce::Justification::centredLeft);
        auto& scope = P.add<SegWidget> ("Scope", juce::Point<float> (60.0f, bodyTop),
                                        std::vector<SegWidget::Item> { { "All layers", "The preset into every layer" }, { "This layer", "The preset into the layer chosen only" } },
                                        [this] { return sel.scopeAll ? 0 : 1; }, [this] (int i) { sel.scopeAll = i == 0; });
        scope.colour = [] { return mat::tungsten; };
        P.text ({ 270.0f, bodyTop + 5.0f, colW - 270.0f, 14.0f }, uiFont (type::least), mat::quiet,
                [this] {
                    if (sel.scopeAll)
                        return juce::String ("Into every layer");
                    if (sel.kind == Kind::layer)
                        return "Into **layer " + juce::String (sel.layer + 1) + "** only (another: its chip above)";
                    return juce::String ("Choose a layer's chip above (until then: every layer)");
                },
                juce::Justification::centredLeft);
    }
    else
        P.text ({ 0.0f, bodyTop + 5.0f, 400.0f, 14.0f }, uiFont (type::least), mat::quiet, [] { return juce::String ("A preset goes into the whole sound"); }, juce::Justification::centredLeft);
    const float gap = 6.0f, w = (colW - 2.0f * gap) / 3.0f, h = 86.0f, y0 = bodyTop + 32.0f;
    for (int i = 0; i < numSounds(); ++i)
    {
        const auto& preset = soundPresets()[static_cast<std::size_t> (i)];
        // (what the card shows: the defaults with the preset's own over them, as applying it sets them)
        std::vector<std::pair<juce::String, float>> values;
        for (const auto& [suffix, value] : effectDefaults())
            values.emplace_back (suffix, value);
        for (const auto& [suffix, value] : preset.set)
            values.emplace_back (suffix, value);
        const std::function<float (const char*)> valueOf = [values] (const char* key) {
            for (auto it = values.rbegin(); it != values.rend(); ++it)
                if (it->first == key)
                    return it->second;
            return 0.0f;
        };
        std::vector<int> shown;
        for (int e = 0; e < numEffects; ++e)
            if (valueOf ((juce::String (effectKeys[e]) + "On").toRawUTF8()) > 0.5f)
                shown.push_back (e);
        const juce::String name = preset.name, about = juce::String (juce::CharPointer_UTF8 (preset.about));
        auto& card = P.add<ApertureWidget> ("Sound " + name,
                                            juce::Rectangle<float> (static_cast<float> (i % 3) * (w + gap), y0 + static_cast<float> (i / 3) * (h + gap), w, h),
                                            [this, valueOf, shown, name, about] (juce::Graphics& g, juce::Rectangle<float> r, float, bool on, bool hot) {
                                                const double t = juce::Time::getMillisecondCounterHiRes() * 0.001;
                                                const float a = on ? 1.0f : hot ? 0.9f : 0.6f;
                                                const juce::Colour c = selectedColour();
                                                const int count = std::max (1, static_cast<int> (shown.size()));
                                                const float pw = (r.getWidth() - 16.0f - 6.0f * static_cast<float> (count - 1)) / static_cast<float> (count);
                                                for (int k = 0; k < count; ++k)
                                                {
                                                    const juce::Rectangle<float> pr (r.getX() + 8.0f + static_cast<float> (k) * (pw + 6.0f), r.getY() + 6.0f, pw, 26.0f);
                                                    juce::Graphics::ScopedSaveState save (g);
                                                    g.reduceClipRegion (pr.toNearestInt());
                                                    if (shown.empty())
                                                        effectPicture (g, pr, 0, false, a, c, valueOf, t);  // (all off: its partials as they are)
                                                    else
                                                        effectPicture (g, pr, shown[static_cast<std::size_t> (k)], true, a, c, valueOf, t);
                                                }
                                                cardWords (g, r.withTrimmedLeft (-4.0f).withTrimmedBottom (-2.0f), name, about, on, hot);
                                            },
                                            [this, i] { return sel.sound == i; }, [this, i] { applySound (i); });
        card.colour = [this] { return selectedColour(); };
        card.moves = [this, i] { return sel.sound == i; };
        card.setTooltip (name + ": " + about + " (click to set it)");
    }
}

namespace
{
// A room preset's picture: the floor, and each object the preset switches on where it puts it.
void roomPicture (juce::Graphics& g, juce::Rectangle<float> r, const std::function<float (const juce::String&, float)>& value, float a, double t)
{
    const float cx = r.getCentreX(), cy = r.getY() + 64.0f, rx = 100.0f, ry = 24.0f, tf = static_cast<float> (t);
    {
        juce::RectangleList<float> ring;
        for (int i = 0; i < 56; ++i)
        {
            const float th = static_cast<float> (i) / 56.0f * twoPi;
            ring.addWithoutMerging ({ cx + rx * std::cos (th), cy + ry * std::sin (th), 1.0f, 1.0f });
        }
        g.setColour (gssui::colours::sheen.withAlpha (0.22f * a));  // (the floor: an empty room still a room)
        g.fillRectList (ring);
    }
    const auto place = [cx, cy, rx, ry] (float pan, float distance) {
        return juce::Point<float> (cx + rx * 0.78f * std::clamp (pan / 100.0f, -1.0f, 1.0f), cy + ry * 0.7f - ry * 1.4f * std::clamp (distance / 100.0f, 0.0f, 1.0f));
    };
    const auto sizeAt = [] (float distance) { return 1.15f - 0.45f * std::clamp (distance / 100.0f, 0.0f, 1.0f); };
    if (value ("fogOn", 0.0f) > 0.5f)
    {
        const float amount = value ("fogAmount", 50.0f) / 100.0f;
        for (int j = 0; j < 7; ++j)
        {
            const float fj = static_cast<float> (j);
            mat::glow (g, { cx + (fj - 3.0f) * 27.0f + 5.0f * std::sin (tf * 0.3f + fj), cy - 12.0f + 5.0f * std::sin (fj * 1.7f + tf * 0.4f) }, mat::mist, a * (0.05f + 0.17f * amount), 22.0f);
        }
    }
    if (value ("stringsOn", 0.0f) > 0.5f)
    {
        const float d = value ("stringsDistance", 50.0f), sc = sizeAt (d), amount = value ("stringsAmount", 50.0f) / 100.0f;
        const auto p = place (0.0f, d);
        for (int j = 0; j < 6; ++j)
        {
            const float fj = static_cast<float> (j), ringing = 0.5f + 0.5f * std::sin (tf * 3.0f + fj * 1.3f);
            g.setColour (mat::tungsten.withAlpha (std::min (1.0f, a * (0.25f + 0.5f * amount * ringing))));
            g.fillRect (p.x + (fj - 2.5f) * 6.0f * sc - 0.4f, p.y - 36.0f * sc, 0.8f, 40.0f * sc);
        }
        mat::glow (g, { p.x, p.y - 36.0f * sc }, mat::tungsten, a * 0.3f * amount, 9.0f);
    }
    if (value ("wellOn", 0.0f) > 0.5f)
    {
        const float d = value ("wellDistance", 50.0f), sc = sizeAt (d) * (0.6f + 0.8f * value ("wellSize", 50.0f) / 100.0f), amount = value ("wellAmount", 50.0f) / 100.0f;
        const auto p = place (value ("wellX", 0.0f), d);
        mat::glow (g, p, mat::candle, a * 0.22f * amount, 14.0f * sc);
        g.setColour (gssui::colours::shade.withAlpha (0.9f * a));
        g.fillEllipse (p.x - 7.0f * sc, p.y - 3.0f * sc, 14.0f * sc, 6.0f * sc);
        for (int ringAt = 0; ringAt < 3; ++ringAt)
        {
            const float fr = static_cast<float> (ringAt), rr = (10.0f + 8.0f * fr) * sc;
            const int dots = 14 + 6 * ringAt;
            juce::RectangleList<float> list;
            for (int i = 0; i < dots; ++i)
            {
                const float th = static_cast<float> (i) / static_cast<float> (dots) * twoPi + tf * (0.9f - 0.25f * fr);
                list.addWithoutMerging ({ p.x + rr * std::cos (th) - 0.6f, p.y + 0.42f * rr * std::sin (th) - 0.6f, 1.2f, 1.2f });
            }
            g.setColour (mat::candle.withAlpha (std::min (1.0f, a * (0.2f + 0.6f * amount) * (1.0f - 0.25f * fr))));
            g.fillRectList (list);
        }
    }
    for (int pane = 0; pane < gss::Room::maxPanes; ++pane)
    {
        const juce::String id = "glass" + juce::String (pane + 1);
        if (value (id + "On", 0.0f) <= 0.5f)
            continue;
        const float d = value (id + "Distance", 50.0f), sc = sizeAt (d) * (0.7f + 0.6f * value (id + "Size", 50.0f) / 100.0f), amount = value (id + "Amount", 50.0f) / 100.0f;
        const auto p = place (value (id + "X", static_cast<float> (pane - 1) * 60.0f), d);
        const int type = juce::roundToInt (value (id + "Type", 0.0f));
        const juce::Colour c = type == 0 ? SpaceView::glassColour (static_cast<gss::GlassColour> (std::clamp (juce::roundToInt (value (id + "Colour", 0.0f)), 0, 5))) : mat::daylight;
        const juce::Rectangle<float> q (p.x - 9.0f * sc, p.y - 40.0f * sc, 18.0f * sc, 42.0f * sc);
        if (type == 4)  // (shifted: its double beside it)
        {
            g.setColour (c.withAlpha (0.28f * a));
            g.drawRect (q.translated (4.0f, -3.0f), 0.8f);
        }
        g.setColour (c.withAlpha (a * (0.06f + 0.16f * amount)));
        g.fillRect (q);
        g.setColour (c.withAlpha (0.6f * a));
        g.drawRect (q, 0.8f);
        if (type == 3)  // (shattered: its cracks)
        {
            g.setColour (c.withAlpha (0.45f * a));
            g.drawLine (q.getX(), q.getY() + q.getHeight() * 0.3f, q.getRight(), q.getY() + q.getHeight() * 0.55f, 0.7f);
            g.drawLine (q.getX() + q.getWidth() * 0.4f, q.getY(), q.getX() + q.getWidth() * 0.7f, q.getBottom(), 0.7f);
        }
    }
}
} // namespace

void SpaceControls::buildRoomBrowser()
{
    auto& P = *panel;
    const float gap = 6.0f, w = (colW - 2.0f * gap) / 3.0f, h = 116.0f;
    for (int i = 0; i < numRooms(); ++i)
    {
        const auto& preset = roomPresets()[static_cast<std::size_t> (i)];
        std::vector<std::pair<juce::String, float>> values;
        for (const auto& [id, value] : preset.set)
            values.emplace_back (id, value);
        const std::function<float (const juce::String&, float)> valueOf = [values] (const juce::String& id, float fallback) {
            for (const auto& v : values)
                if (v.first == id)
                    return v.second;
            return fallback;
        };
        const juce::String name = preset.name, about = juce::String (juce::CharPointer_UTF8 (preset.about));
        auto& card = P.add<ApertureWidget> ("Room " + name,
                                            juce::Rectangle<float> (static_cast<float> (i % 3) * (w + gap), bodyTop + static_cast<float> (i / 3) * (h + gap), w, h),
                                            [valueOf, name, about] (juce::Graphics& g, juce::Rectangle<float> r, float, bool on, bool hot) {
                                                {
                                                    // (its picture: drawn for a wider card, here at three fifths of its size)
                                                    constexpr float s = 0.6f;
                                                    juce::Graphics::ScopedSaveState save (g);
                                                    g.addTransform (juce::AffineTransform::scale (s, s, r.getX(), r.getY()));
                                                    roomPicture (g, r.withWidth (r.getWidth() / s), valueOf, on ? 1.0f : hot ? 0.9f : 0.6f, juce::Time::getMillisecondCounterHiRes() * 0.001);
                                                }
                                                cardWords (g, r.withTrimmedLeft (-4.0f).withTrimmedBottom (-2.0f), name, about, on, hot);
                                            },
                                            [this, i] { return sel.room == i; }, [this, i] { applyRoom (i); });
        card.colour = [] { return mat::mist; };
        card.moves = [this, i] { return sel.room == i; };
        card.setTooltip (name + ": " + about + " (click to set it)");
    }
}
} // namespace gssui
