// SpaceControls: building the pages, the header and the SPACE pages (all layers, a layer, the attacks,
// the motion presets' cards), split from SpaceControls.cpp 2026-11-09.

#include "plugin/SpaceControlsParts.h"

namespace gssui
{
// ---------------------------------------------------------------------------------------------- building
void SpaceControls::rebuild()
{
    using Browse = SpaceSelection::Browse;
    builtVersion = sel.version;
    builtLayers = layersShown();
    builtClassic = classic;
    builtGlass = glassKinds();
    panel->clear();
    strip->layout();
    buildHeader();
    // (the presets, opened by their key beside the title, in place of the page's controls)
    const auto browse = browsing();
    if (browse == Browse::scenes)
        buildSceneBrowser();
    else if (browse == Browse::sounds)
        buildSoundBrowser();
    else if (browse == Browse::rooms)
        buildRoomBrowser();
    else if (! fx)
    {
        if (sel.kind == Kind::all)
            buildSpaceAll();
        else if (sel.kind == Kind::attacks)
            buildAttacks();
        else
            buildSpaceCloud (sel.kind == Kind::whole);
    }
    else
    {
        if (sel.kind == Kind::all)
            buildFxAll();
        else if (sel.kind == Kind::glass)
            buildGlass();
        else if (sel.kind == Kind::well || sel.kind == Kind::fog || sel.kind == Kind::strings)
            buildObject (sel.kind);
        else
            buildFxCloud (sel.kind == Kind::whole);
    }
    layoutGroups();  // (the view's sub-sections down the column)
    panel->setAlpha (0.0f);  // (fading in: update)
    panel->repaint();
    room.setSelected (roomThing());
}

void SpaceControls::buildHeader()
{
    auto& P = *panel;
    const auto colour = [this] { return selectedColour(); };
    struct Action
    {
        juce::String name;
        std::function<juce::String()> words;
        std::function<bool()> on, off;
        std::function<void()> click;
        float width = 68.0f;
        bool solo = false;
        juce::String tip;
    };
    const auto actions = [this, &P] (std::vector<Action> list) {
        float x = colW;
        for (auto it = list.rbegin(); it != list.rend(); ++it)
        {
            x -= it->width;
            auto& k = P.add<KeyWidget> (it->name, juce::Rectangle<float> (x, titleY, it->width, 24.0f), 12.0f, it->words, it->click);
            k.isOn = it->on;
            k.isDisabled = it->off;
            k.soloStyle = it->solo;
            k.colour = [this] { return selectedColour(); };
            k.setTooltip (it->tip);
            x -= 8.0f;
        }
    };
    // The presets' keys, beside the title: SPACE's at its home (ALL LAYERS, Classic's whole sound);
    // FX's sounds there and on a layer, its rooms at its home. Each opens its presets in place of
    // the page's controls, and closes them again.
    using Browse = SpaceSelection::Browse;
    struct PresetKey
    {
        juce::String name;
        Browse what;
        juce::String tip;
        juce::String label;  // (as its key says it)
        bool saved = false;  // (the user's own, kept as files: a menu, not a browser)
    };
    std::vector<PresetKey> presetKeys;
    const bool home = sel.kind == Kind::all || sel.kind == Kind::whole;
    if (! fx && home)
        presetKeys.push_back ({ "Presets", Browse::scenes, classic ? "The factory presets: the whole sound's place and motion" : "The factory presets: every layer's place and motion at once", "Presets" });
    if (fx && (home || sel.kind == Kind::layer))
        presetKeys.push_back ({ "Sound presets", Browse::sounds, "The factory presets for the effects", "Sounds" });
    if (fx && home)
        presetKeys.push_back ({ "Room presets", Browse::rooms, "The factory presets for the room's objects", "Rooms" });
    if (home)
        presetKeys.push_back ({ "Saved presets", Browse::none, fx ? "Your own FX presets (every layer's effects and the room's objects), kept as files: save this one, load one"
                                                                  : "Your own SPACE presets (every place and motion), kept as files: save this one, load one",
                                "Saved", true });
    // (the title first, its keys, then what it says up to the actions on the right)
    const auto title = [this, &P] (float x, const juce::String& name, std::function<juce::String()> status, const std::vector<PresetKey>& keys = {}, float right = colW) {
        const auto f = mat::font (13.0f, 2.5f);
        const float w = mat::widthOf (f, name.toUpperCase());
        P.text ({ x, titleY, w + 6.0f, 24.0f }, f, mat::paper, [name] { return name.toUpperCase(); }, juce::Justification::centredLeft);
        float at = x + w + 14.0f;
        for (const auto& key : keys)
        {
            const float kw = std::ceil (mat::widthOf (uiFont (type::value), key.label)) + 36.0f;
            const auto what = key.what;
            if (key.saved)
            {
                auto* made = &P.add<KeyWidget> (key.name, juce::Rectangle<float> (at, titleY, kw, 24.0f), 12.0f, [n = key.label] { return n; }, [] {});
                auto& k = P.add<HitWidget> ({}, juce::Rectangle<float> (at, titleY, kw, 24.0f), [this, made] {
                    if (onSavedMenu)
                        onSavedMenu (fx, *made);
                });
                k.setTooltip (key.tip);
                made->colour = [] { return mat::tungsten; };
                at += kw + 8.0f;
                continue;
            }
            auto& k = P.add<KeyWidget> (key.name, juce::Rectangle<float> (at, titleY, kw, 24.0f), 12.0f, [n = key.label] { return n; }, [this, what] {
                sel.browse = browsing() == what ? Browse::none : what;
                if (sel.browse == Browse::sounds)
                    sel.scopeAll = sel.kind != Kind::layer;  // (opened on a layer's page: into that layer)
                ++sel.version;  // (made again on the next update)
            });
            k.isOn = [this, what] { return browsing() == what; };
            k.colour = [] { return mat::tungsten; };
            k.overlay = [n = key.label] (juce::Graphics& g, juce::Rectangle<float> r, bool on, bool hot) {
                g.setFont (uiFont (type::value));
                g.setColour (on || hot ? mat::paper : mat::smoke);
                g.drawText (n, r.withTrimmedLeft (11.0f).withTrimmedRight (20.0f), juce::Justification::centredLeft, false);
                // (its arrow: down to open them, up to close them)
                const float cx = r.getRight() - 13.0f, cy = r.getCentreY(), d = on ? -1.0f : 1.0f;
                juce::Path arrow;
                arrow.startNewSubPath (cx - 3.5f, cy - 1.8f * d);
                arrow.lineTo (cx, cy + 1.8f * d);
                arrow.lineTo (cx + 3.5f, cy - 1.8f * d);
                g.strokePath (arrow, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            };
            k.setTooltip (key.tip);
            at += kw + 8.0f;
        }
        if (! keys.empty())
            at += 6.0f;
        if (right - 12.0f - at >= 84.0f)  // (said only where there is room to say it)
            P.text ({ at + 2.0f, titleY, right - 12.0f - at, 24.0f }, uiFont (type::least), mat::smoke, std::move (status), juce::Justification::centredLeft);
    };
    if (sel.kind == Kind::all)
    {
        P.painters.push_back ({ { 0.0f, titleY, 24.0f, 24.0f },
                                [this] (juce::Graphics& g) {
                                    const auto cols = layerColours();
                                    float lit = 0.0f;
                                    for (int k = 0; k < layersShown(); ++k)
                                        lit += room.cloudLight (k);
                                    const std::array<std::size_t, 3> pick { 0, cols.size() / 2, cols.size() - 1 };
                                    const float dx[] { -4.0f, 4.0f, 0.0f }, dy[] { 2.2f, 2.2f, -4.4f };
                                    for (int b = 0; b < 3; ++b)
                                        mat::bead (g, { 12.0f + dx[b], titleY + 12.0f + dy[b] }, cols[std::min (pick[static_cast<std::size_t> (b)], cols.size() - 1)],
                                                   0.3f + 0.7f * std::min (1.0f, lit * 2.0f), false, false, 2.6f);
                                },
                                false,
                                [this] {
                                    float lit = 0.0f;
                                    for (int k = 0; k < layersShown(); ++k)
                                        lit += room.cloudLight (k);
                                    return juce::String (std::min (1.0f, lit * 2.0f), 2);
                                } });
        title (28.0f, "All layers", [this] {
            if (! fx)
            {
                int n = 0;
                for (int k = 0; k < layersShown(); ++k)
                    n += juce::roundToInt (raw ("layer" + juce::String (k + 1) + "Motion")) > 0 ? 1 : 0;
                return juce::String (layersShown()) + " layers" + dotSep + (n > 0 ? juce::String (n) + " moving" : juce::String ("all still"))
                     + (anySolo() ? dotSep + "solo on" : juce::String());
            }
            int n = 0, o = 0;
            for (int k = 0; k < layersShown(); ++k)
                n += effectsOn ("layer" + juce::String (k + 1));
            for (auto k : { Kind::well, Kind::fog, Kind::strings })
                o += objectOn (k) ? 1 : 0;
            for (int p = 0; p < gss::Room::maxPanes; ++p)
                o += raw ("glass" + juce::String (p + 1) + "On") > 0.5f ? 1 : 0;
            juce::ignoreUnused (o);  // (the room's objects: on their chips, above)
            return n > 0 ? juce::String (n) + " effects on" : juce::String ("No effects on");
        }, presetKeys, colW - 152.0f);
        actions ({ { "Clear solo", [] { return juce::String ("Clear solo"); }, [] { return false; }, [this] { return ! anySolo(); },
                     [this] {
                         std::vector<std::pair<juce::String, float>> c;
                         for (int k = 0; k < GssAudioProcessor::spaceLayers; ++k)
                             c.emplace_back ("layer" + juce::String (k + 1) + "Solo", 0.0f);
                         putAll (c);
                     },
                     72.0f, false, "Every layer heard again" },
                   { "Clear mute", [] { return juce::String ("Clear mute"); }, [] { return false; },
                     [this] {
                         for (int k = 0; k < layersShown(); ++k)
                             if (raw ("layer" + juce::String (k + 1) + "Mute") > 0.5f)
                                 return false;
                         return true;
                     },
                     [this] {
                         std::vector<std::pair<juce::String, float>> c;
                         for (int k = 0; k < GssAudioProcessor::spaceLayers; ++k)
                             c.emplace_back ("layer" + juce::String (k + 1) + "Mute", 0.0f);
                         putAll (c);
                     },
                     72.0f, false, "Every layer unmuted" } });
        return;
    }
    if (sel.kind == Kind::layer || sel.kind == Kind::whole)
    {
        const bool layer = sel.kind == Kind::layer;
        const int k = sel.layer;
        P.painters.push_back ({ { 2.0f, titleY + 2.0f, 20.0f, 20.0f },
                                [this, layer, k] (juce::Graphics& g) {
                                    const float lit = room.cloudLight (layer ? k : SpaceView::whole);
                                    mat::bead (g, { 12.0f, titleY + 12.0f }, selectedColour(), 0.35f + 0.65f * std::min (1.0f, lit), layer && silent (k),
                                               layer && raw ("layer" + juce::String (k + 1) + "Solo") > 0.5f, 4.0f);
                                },
                                false,
                                [this, layer, k] {
                                    return juce::String (room.cloudLight (layer ? k : SpaceView::whole), 2) + (layer && silent (k) ? "s" : "")
                                         + (layer ? juce::String (raw ("layer" + juce::String (k + 1) + "Solo")) : juce::String());
                                } });
        title (28.0f, layer ? "Layer " + juce::String (k + 1) : juce::String ("Whole sound"), [this, layer, k] {
            const juce::String id = cloudId();
            if (layer && raw (id + "Mute") > 0.5f)
                return juce::String ("Muted");
            if (! fx)
            {
                const int kind = std::clamp (juce::roundToInt (raw (id + "Motion")), 0, 9);
                gss::GrainMotion m;
                m.kind = static_cast<gss::Motion> (kind);
                m.clock = static_cast<gss::MotionClock> (std::clamp (juce::roundToInt (raw (id + "Clock")), 0, 2));
                return (layer ? juce::String() : "Classic" + dotSep + juce::String (bands) + " bands, low warm to high cool" + dotSep)
                     + (kind == 0 ? juce::String ("Still") : titleCase (motionNamesUpper[kind]) + " " + juce::String (juce::roundToInt (raw (id + "MotionAmount"))) + " %")
                     + (m.movesCloud() ? dotSep + (m.runsFree() ? "runs on" : "from each note") : juce::String());
            }
            const auto said = effectsSaid (id);
            return (layer ? juce::String() : "Classic" + dotSep + "the whole sound" + dotSep) + (said.isEmpty() ? juce::String ("No effects on") : said);
        }, presetKeys, layer ? colW - 236.0f : colW);
        if (! layer)
            return;
        const juce::String id = "layer" + juce::String (k + 1);
        actions ({ { "Solo", [] { return juce::String ("Solo"); }, [this, id] { return raw (id + "Solo") > 0.5f; }, {},
                     [this, id] { put (id + "Solo", raw (id + "Solo") > 0.5f ? 0.0f : 1.0f); }, 62.0f, true, "Hear only the soloed layers (Alt-click its light)" },
                   { "Mute", [] { return juce::String ("Mute"); }, [this, id] { return raw (id + "Mute") > 0.5f; }, {},
                     [this, id] { put (id + "Mute", raw (id + "Mute") > 0.5f ? 0.0f : 1.0f); }, 62.0f, false, "Silence this layer" },
                   { "Copy to all layers",
                     [this] { return juce::Time::getMillisecondCounterHiRes() * 0.001 < copiedUntil ? juce::String ("Copied") : juce::String ("Copy to all"); },
                     [this] { return juce::Time::getMillisecondCounterHiRes() * 0.001 < copiedUntil; }, {}, [this] { copyToAll(); }, 96.0f, false,
                     fx ? "Give every layer these effects" : "Give every layer this motion" } });
        return;
    }
    if (sel.kind == Kind::attacks)
    {
        P.painters.push_back ({ { 2.0f, titleY + 2.0f, 20.0f, 20.0f },
                                [this] (juce::Graphics& g) {
                                    const float a = 0.4f + 0.6f * std::min (1.0f, raw ("attackOwnPlace") > 0.5f ? room.cloudLight (SpaceView::attacks) : 0.3f);
                                    star (g, { 12.0f, titleY + 12.0f }, a, mat::daylight, 5.0f);
                                },
                                false, [this] { return juce::String (room.cloudLight (SpaceView::attacks), 2); } });
        title (28.0f, "Attacks", [] { return juce::String ("Each note's short onset, as it is: no motion, no effects"); });
        return;
    }
    if (sel.kind == Kind::glass)
    {
        title (0.0f, "Coloured glass", [] { return juce::String ("Grains inside a pane take on its colour"); });
        return;
    }
    // an object: its switch, On / Off, its name, what it does
    const juce::String name = sel.kind == Kind::well ? "Gravity well" : sel.kind == Kind::fog ? "Fog" : "Strings";
    const juce::String about = sel.kind == Kind::well  ? "Grains born near it slow down and fall in pitch, slide into it and fade"
                             : sel.kind == Kind::fog   ? "The further back a grain is, the more of it goes into the fog, and rings on after it"
                                                       : "A row of strings across the room; the layers near their depth set them ringing";
    const int object = sel.kind == Kind::well ? SpaceView::wellObject : sel.kind == Kind::fog ? SpaceView::fogObject : SpaceView::stringsObject;
    const auto kind = sel.kind;
    auto& pw = P.add<PowerWidget> ("On", juce::Point<float> (14.0f, titleY + 12.0f), [this, kind] { return objectOn (kind); },
                                   [this, object] (bool on) { setObject (object, on); }, true);
    pw.colour = colour;
    pw.setTooltip ("Put it in the room or take it out");
    P.add<HitWidget> ("", juce::Rectangle<float> (30.0f, titleY + 4.0f, 32.0f, 16.0f), [this, kind, object] { setObject (object, ! objectOn (kind)); });
    P.text ({ 34.0f, titleY, 30.0f, 24.0f }, uiFont (type::note), mat::ash, [this, kind] { return objectOn (kind) ? juce::String ("On") : juce::String ("Off"); },
            juce::Justification::centredLeft)
        .tint = [this, kind] { return objectOn (kind) ? mat::paper : mat::ash; };
    title (74.0f, name, [about] { return about; });
}

// ---- SPACE · ALL LAYERS: the room for all of them, their motion together, each one's in a list
void SpaceControls::buildSpaceAll()
{
    const auto col = [] { return mat::tungsten; };
    const auto pctOf = [] (float v) { return juce::String (juce::roundToInt (v)) + " %"; };
    const int n = std::max (1, layersShown());
    {
        // (past ten layers their list needs the column: the room's three knobs start folded)
        auto& P = group ("room", "The room", "every layer", { 0.0f, 0.0f, colW, 134.0f },
                         [this, pctOf] {
                             return "Width " + pctOf (raw ("spaceWidth")) + dotSep + "Depth " + mat::pct (raw ("spaceDepth") / 100.0f, true) + dotSep + "Spread "
                                  + pctOf (raw ("spaceSpread"));
                         },
                         n <= 10);
        auto& width = P.add<KnobWidget> ("Width", val ("spaceWidth", pctOf), juce::Point<float> (72.0f, 36.0f), 26.0f, "Width",
                                         [this] {
                                             const float w = raw ("spaceWidth");
                                             return w < 98.0f ? juce::String ("Closer to the middle") : w > 102.0f ? juce::String ("Out to the sides") : juce::String ("As each is placed");
                                         },
                                         116.0f);
        auto& depth = P.add<KnobWidget> ("Depth", val ("spaceDepth", [] (float v) { return mat::pct (v / 100.0f, true); }), juce::Point<float> (200.0f, 36.0f), 26.0f,
                                         "Depth",
                                         [this] {
                                             const float d = raw ("spaceDepth");
                                             return d > 2.0f ? juce::String ("All further back") : d < -2.0f ? juce::String ("All nearer") : juce::String ("As each is placed");
                                         },
                                         116.0f);
        auto& spread = P.add<KnobWidget> ("Spread", val ("spaceSpread", pctOf), juce::Point<float> (328.0f, 36.0f), 26.0f, "Spread",
                                          [this] {
                                              const float s = raw ("spaceSpread");
                                              return s < 98.0f ? juce::String ("Each cloud tighter") : s > 102.0f ? juce::String ("Each cloud wider") : juce::String ("As each is set");
                                          },
                                          116.0f);
        for (auto* k : { &width, &depth, &spread })
            k->colour = col;
        width.setTooltip ("Every layer's place closer to the middle (left) or out to the sides (right): each layer's pan scaled");
        depth.setTooltip ("Every layer further back (right) or nearer (left), each from its own place");
        spread.setTooltip ("Every layer's cloud tighter or wider: each layer's spread scaled");
        P.text ({ 412.0f, 12.0f, 160.0f, 80.0f }, uiFont (type::least), mat::quiet, [] { return juce::String ("On top of each layer's own place: every layer keeps where it is"); },
                juce::Justification::topLeft, true)
            .lineSpacing = 3.0f;
    }
    {
        const float rowH = 26.0f, listX = 124.0f;
        auto& P = group ("motion", "Motion", "every layer", { 0.0f, 0.0f, colW, std::max (200.0f, 8.0f + rowH * static_cast<float> (n)) },
                         [this, pctOf] { return "Amount " + pctOf (raw ("motionMaster")) + dotSep + "Stagger " + pctOf (raw ("motionStagger")); });
        auto& amount = P.add<KnobWidget> ("Motion amount", val ("motionMaster", pctOf), juce::Point<float> (56.0f, 30.0f), 24.0f, "Amount");
        amount.colour = col;
        amount.setTooltip ("Every layer's motion scaled: its own amount times this");
        auto& stagger = P.add<KnobWidget> ("Stagger", val ("motionStagger", pctOf), juce::Point<float> (56.0f, 132.0f), 20.0f, "Stagger");
        stagger.colour = col;
        stagger.setTooltip ("The layers' clouds moving together (0) or each further along its path (a wave across them, a vortex's tail)");
        // each layer's motion, a row each: its light and number, its motion (a click: that layer's
        // page), its own amount, whether it runs on between notes
        for (int k = 0; k < layersShown(); ++k)
        {
            const float y = 4.0f + rowH * static_cast<float> (k), cy = y + rowH * 0.5f;
            const juce::String id = "layer" + juce::String (k + 1);
            P.painters.push_back ({ { listX, y, 22.0f, rowH },
                                    [this, k, listX, cy] (juce::Graphics& g) {
                                        mat::bead (g, { listX + 10.0f, cy }, cloudColour (k), 0.35f + 0.65f * std::min (1.0f, room.cloudLight (k)), silent (k),
                                                   raw ("layer" + juce::String (k + 1) + "Solo") > 0.5f, 3.0f);
                                    },
                                    false,
                                    [this, k] {
                                        return juce::String (room.cloudLight (k), 2) + (silent (k) ? "s" : "") + juce::String (raw ("layer" + juce::String (k + 1) + "Solo"));
                                    } });
            P.text ({ listX + 22.0f, cy - 8.0f, 20.0f, 16.0f }, uiFont (12.0f), mat::paper, [k] { return juce::String (k + 1); }, juce::Justification::centredLeft)
                .tint = [this, k] { return silent (k) ? mat::ash : mat::paper; };
            auto& key = P.add<KeyWidget> ("Layer " + juce::String (k + 1) + " motion", juce::Rectangle<float> (listX + 44.0f, y + 2.0f, 112.0f, rowH - 4.0f), 8.0f,
                                          [this, id] {
                                              const int kind = std::clamp (juce::roundToInt (raw (id + "Motion")), 0, 9);
                                              return kind == 0 ? juce::String ("Still") : titleCase (motionNamesUpper[kind]);
                                          },
                                          [this, k] { select (Kind::layer, k); });
            key.colour = [this, k] { return cloudColour (k); };
            key.isOn = [this, id, k] { return juce::roundToInt (raw (id + "Motion")) > 0 && ! silent (k); };
            key.setTooltip ("Layer " + juce::String (k + 1) + ": click to change its motion");
            auto& b = P.add<BarWidget> ("", val (id + "MotionAmount", [] (float v) { return mat::pct (v / 100.0f); }), listX + 172.0f, cy, 150.0f, "");
            b.valueBeside = true;
            b.setBounds (b.getBounds().withWidth (b.getWidth() + 62));  // (its value beside it)
            b.colour = [this, k] { return cloudColour (k); };
            b.live = [this, id, k] { return juce::roundToInt (raw (id + "Motion")) > 0 && ! silent (k); };
            b.setTooltip ("Layer " + juce::String (k + 1) + ": how much it moves (times Amount, at the left)");
            P.text ({ listX + 400.0f, cy - 7.0f, 52.0f, 14.0f }, uiFont (type::least), mat::ash,
                    [this, id] {
                        gss::GrainMotion m;
                        m.kind = static_cast<gss::Motion> (std::clamp (juce::roundToInt (raw (id + "Motion")), 0, 9));
                        m.clock = static_cast<gss::MotionClock> (std::clamp (juce::roundToInt (raw (id + "Clock")), 0, 2));
                        return m.movesCloud() ? (m.runsFree() ? juce::String ("runs on") : juce::String ("each note")) : juce::String();
                    },
                    juce::Justification::centredLeft);
        }
    }
}

// ---- SPACE · a layer (or Classic's whole sound): its place, its motion, its options
void SpaceControls::buildSpaceCloud (bool whole)
{
    const juce::String id = whole ? juce::String ("whole") : "layer" + juce::String (sel.layer + 1);
    const auto col = [this] { return selectedColour(); };
    const auto kindNow = [this, id] { return std::clamp (juce::roundToInt (raw (id + "Motion")), 0, 9); };
    // (what is heard: the place under ALL LAYERS' master, a layer's)
    const auto heard = [this, id, whole] {
        gss::GrainPlace own { raw (id + "Pan") / 100.0f, raw (id + "Distance") / 100.0f, raw (id + "Spread") / 100.0f };
        return whole ? own : GssAudioProcessor::underMaster (own, raw ("spaceWidth"), raw ("spaceDepth"), raw ("spaceSpread"));
    };
    constexpr float barX = 86.0f, barW = 250.0f, nameW = 78.0f, noteW = 164.0f;
    {
        auto& P = group ("place", "Place", "or drag its light in the room", { 0.0f, 0.0f, colW, 98.0f }, [this, id] {
            return "Pan " + mat::panText (raw (id + "Pan") / 100.0f) + dotSep + "Distance " + mat::pct (raw (id + "Distance") / 100.0f) + dotSep + "Spread "
                 + mat::pct (raw (id + "Spread") / 100.0f);
        });
        auto& pan = P.add<BarWidget> ("Pan", val (id + "Pan", [] (float v) { return mat::panText (v / 100.0f); }), barX, 16.0f, barW, "Pan");
        auto& dist = P.add<BarWidget> ("Distance", val (id + "Distance", [] (float v) { return mat::pct (v / 100.0f); }), barX, 46.0f, barW, "Distance", [heard] {
            const float z = heard().z;
            if (z < 0.005f)
                return juce::String ("In front: as it is");
            return minus + juce::String (9.0f * z, 1) + " dB" + dotSep + juce::String (juce::roundToInt (100.0f * z * (2.0f - z))) + " % darker" + dotSep
                 + juce::String (juce::roundToInt (25.0f * z)) + " ms later";
        });
        auto& spread = P.add<BarWidget> ("Spread", val (id + "Spread", [] (float v) { return mat::pct (v / 100.0f); }), barX, 76.0f, barW, "Spread", [heard] {
            const float s = heard().spread;
            return s < 0.01f ? juce::String ("Every grain on one point") : "Over " + juce::String (juce::roundToInt (50.0f * s)) + " % of the room's width";
        });
        for (auto* b : { &pan, &dist, &spread })
        {
            b->asRow (nameW, noteW);
            b->colour = col;
        }
        pan.setTooltip ("Left (-) or right (+) in the room");
        dist.setTooltip ("Near (0) to far at the back (quieter, darker, later, narrower)");
        spread.setTooltip ("How widely its grains scatter round its place");
    }
    {
        auto& P = group ("motion", "Motion", {}, { 0.0f, 0.0f, colW, 214.0f }, [this, id, kindNow] {
            const int k = kindNow();
            return k == 0 ? juce::String ("Still") : titleCase (motionNamesUpper[k]) + " " + juce::String (juce::roundToInt (raw (id + "MotionAmount"))) + " %";
        });
        // its motion: ten windows, each a little picture of it
        for (int i = 0; i < 10; ++i)
        {
            const float tw = 108.0f, th = 54.0f, tx = static_cast<float> (i % 5) * (tw + 9.0f), ty = static_cast<float> (i / 5) * (th + 8.0f);
            auto& ap = P.add<ApertureWidget> (juce::String (motionNamesUpper[i]),
                                              juce::Rectangle<float> (tx, ty, tw, th),
                                              [this, id, i] (juce::Graphics& g, juce::Rectangle<float> r, float, bool on, bool hot) {
                                                  const auto c = selectedColour();
                                                  glyph (g, r.getCentreX(), r.getY() + 20.0f, 30.0f, 10.0f, static_cast<gss::Motion> (i),
                                                         on ? std::max (0.35f, raw (id + "MotionAmount") / 100.0f) : 0.7f,
                                                         { on ? c : mat::paper.interpolatedWith (c, 0.4f) }, on ? 1.0f : (hot ? 0.8f : 0.5f), 0.0f, 0.0f, 0.0f,
                                                         juce::Time::getMillisecondCounterHiRes() * 0.001);
                                              },
                                              [kindNow, i] { return kindNow() == i; },
                                              [this, id, i] {
                                                  gss::GrainMotion m;
                                                  m.kind = static_cast<gss::Motion> (i);
                                                  std::vector<std::pair<juce::String, float>> c { { id + "Motion", static_cast<float> (i) } };
                                                  if (! m.movesCloud())
                                                      c.emplace_back (id + "Clock", 0.0f);
                                                  putAll (c);
                                              });
            ap.colour = col;
            ap.moves = [kindNow, i] { return kindNow() == i; };
            ap.name = [i] { return titleCase (motionNamesUpper[i]); };
            ap.setTooltip (motionAbout[i]);
        }
        const auto moving = [this, id] { return juce::roundToInt (raw (id + "Motion")) > 0 || juce::roundToInt (raw (id + "Flow")) > 0; };
        auto& amount = P.add<BarWidget> ("Amount", val (id + "MotionAmount", [] (float v) { return mat::pct (v / 100.0f); }), barX, 138.0f, barW, "Amount");
        amount.asRow (nameW);
        amount.colour = col;
        amount.live = moving;
        amount.setTooltip ("How much it moves");
        // what that amount comes to, then what the motion is
        P.text ({ 0.0f, 154.0f, colW, 14.0f }, uiFont (type::least), mat::ash, [this, id, whole] {
            const float a = std::min (1.0f, raw (id + "MotionAmount") / 100.0f * (whole ? 1.0f : raw ("motionMaster") / 100.0f));
            switch (std::clamp (juce::roundToInt (raw (id + "Motion")), 0, 9))
            {
                case 1: return "A circle " + juce::String (juce::roundToInt (100.0f * (0.25f + 0.6f * a))) + " % of the room wide, once every " + juce::String (4.0f - 2.5f * a, 1) + " s";
                case 2: return "Out to " + juce::String (juce::roundToInt (100.0f * std::min (1.0f, 0.35f + 0.65f * a))) + " % each side, a swing every 4.8 s";
                case 3: return juce::String (juce::roundToInt (100.0f * (0.3f + 0.7f * a))) + " % across and back again in 10 s";
                case 4: return juce::String (juce::roundToInt (100.0f * (0.2f + 0.6f * a))) + " % back into the room and forward, once a bar";
                case 5: return "Each grain opens to " + juce::String (1.2f + 3.0f * a, 1) + juce::String (juce::CharPointer_UTF8 (" \xc3\x97")) + " its spread";
                case 6: return "Each grain goes " + juce::String (juce::roundToInt (100.0f * (0.4f + 0.6f * a))) + " % back over its life";
                case 7: return "Each grain comes " + juce::String (juce::roundToInt (100.0f * (0.4f + 0.6f * a))) + " % forward over its life";
                case 8: return "Wandering " + juce::String (juce::roundToInt (100.0f * (0.2f + 0.6f * a))) + " % wide, " + juce::String (juce::roundToInt (100.0f * (0.15f + 0.45f * a))) + " % deep";
                case 9: return "Lows to highs over " + juce::String (juce::roundToInt (50.0f * (0.8f + 1.2f * a))) + " % of the room";
                default: break;
            }
            return juce::roundToInt (raw (id + "Flow")) > 0 ? juce::String ("How strongly its grains darken or brighten") : juce::String ("Choose a motion above");
        });
        P.text ({ 0.0f, 174.0f, colW, 40.0f }, uiFont (type::least), mat::smoke,
                [this, id, kindNow] {
                    const int k = kindNow();
                    gss::GrainMotion m;
                    m.kind = static_cast<gss::Motion> (k);
                    m.clock = static_cast<gss::MotionClock> (std::clamp (juce::roundToInt (raw (id + "Clock")), 0, 2));
                    const int flow = juce::roundToInt (raw (id + "Flow"));
                    return "**" + titleCase (motionNamesUpper[k]) + ".** " + motionAbout[k]
                         + (m.movesCloud() ? (m.runsFree() ? juce::String ("; it runs on between notes.") : juce::String ("; it starts again with each note.")) : juce::String ("."))
                         + (flow == 1 ? " Each grain darkens as it sounds." : flow == 2 ? " Each grain brightens as it sounds." : "");
                },
                juce::Justification::topLeft, true)
            .lineSpacing = 3.0f;
    }
    {
        static const char* const flows[] { "none", "fall", "rise" };
        static const char* const clocks[] { "auto", "retrig", "free" };
        auto& P = group ("options", "Options", {}, { 0.0f, 0.0f, colW, 84.0f }, [this, id] {
            return juce::String ("Flow ") + flows[std::clamp (juce::roundToInt (raw (id + "Flow")), 0, 2)] + dotSep + "Clock "
                 + clocks[std::clamp (juce::roundToInt (raw (id + "Clock")), 0, 2)] + dotSep + "Doppler " + (raw (id + "Doppler") > 0.5f ? "on" : "off");
        });
        const auto cap = [&P] (float x, float y, const juce::String& t) {
            P.text ({ x, y, 70.0f, 14.0f }, uiFont (type::name), mat::smoke, [t] { return t; });
        };
        cap (0.0f, 10.0f, "Flow");
        auto& flow = P.add<SegWidget> ("Flow", juce::Point<float> (64.0f, 4.0f),
                                       std::vector<SegWidget::Item> { { "None", {} }, { "Fall", "Each grain darker as it sounds" }, { "Rise", "Each grain darker at first, then brighter" } },
                                       [this, id] { return std::clamp (juce::roundToInt (raw (id + "Flow")), 0, 2); }, [this, id] (int i) { put (id + "Flow", static_cast<float> (i)); });
        flow.colour = col;
        cap (286.0f, 10.0f, "Clock");
        auto& clock = P.add<SegWidget> ("Clock", juce::Point<float> (350.0f, 4.0f),
                                        std::vector<SegWidget::Item> { { "Auto", "By the motion: Drift with each note; Orbit, Swing, Breathe and Swarm running on" },
                                                                       { "Retrig", "From the start with each note: every note the same gesture" },
                                                                       { "Free", "Running on: each note joins it where it has got to" } },
                                        [this, id] { return std::clamp (juce::roundToInt (raw (id + "Clock")), 0, 2); }, [this, id] (int i) { put (id + "Clock", static_cast<float> (i)); });
        clock.colour = col;
        clock.live = [kindNow] {
            gss::GrainMotion m;
            m.kind = static_cast<gss::Motion> (kindNow());
            return m.movesCloud();
        };
        cap (0.0f, 50.0f, "Doppler");
        auto& doppler = P.add<SegWidget> ("Doppler", juce::Point<float> (64.0f, 44.0f),
                                          std::vector<SegWidget::Item> { { "Off", {} }, { "On", "Its movement in depth heard in its pitch: higher coming nearer, lower going away" } },
                                          [this, id] { return raw (id + "Doppler") > 0.5f ? 1 : 0; }, [this, id] (int i) { put (id + "Doppler", static_cast<float> (i)); });
        doppler.colour = col;
        doppler.live = [kindNow] { return kindNow() != 0 && kindNow() != 9; };
        if (! whole)
        {
            // (the layers' one stagger: here too, beside the motion it spreads)
            auto& stagger = P.add<BarWidget> ("Stagger", val ("motionStagger", [] (float v) { return mat::pct (v / 100.0f); }), 356.0f, 56.0f, 150.0f, "Stagger");
            stagger.asRow (70.0f);
            stagger.colour = [] { return mat::tungsten; };
            stagger.live = [this] {
                for (int k = 0; k < layersShown(); ++k)
                {
                    gss::GrainMotion m;
                    m.kind = static_cast<gss::Motion> (std::clamp (juce::roundToInt (raw ("layer" + juce::String (k + 1) + "Motion")), 0, 9));
                    if (m.movesCloud())
                        return true;
                }
                return false;
            };
            stagger.setTooltip ("Every layer: their clouds moving together (0) or each further along its path");
        }
    }
}

void SpaceControls::buildAttacks()
{
    const auto col = [] { return mat::daylight; };
    const auto isOwn = [this] { return raw ("attackOwnPlace") > 0.5f; };
    auto& P = group ("place", "Where they sound", {}, { 0.0f, 0.0f, colW, 176.0f },
                     [isOwn] { return isOwn() ? juce::String ("in a place of their own") : juce::String ("with the layers"); });
    auto& own = P.add<SegWidget> ("Own place", juce::Point<float> (0.0f, 4.0f),
                                  std::vector<SegWidget::Item> { { "With the layers", "Each attack where its layer is" }, { "In a place of their own", "All the attacks in one place" } },
                                  [this] { return raw ("attackOwnPlace") > 0.5f ? 1 : 0; }, [this] (int i) { put ("attackOwnPlace", static_cast<float> (i)); });
    own.colour = col;
    constexpr float barX = 86.0f, barW = 250.0f;
    auto& pan = P.add<BarWidget> ("Pan", val ("attackPan", [] (float v) { return mat::panText (v / 100.0f); }), barX, 56.0f, barW, "Pan");
    auto& dist = P.add<BarWidget> ("Distance", val ("attackDistance", [] (float v) { return mat::pct (v / 100.0f); }), barX, 86.0f, barW, "Distance", [this] {
        const float z = raw ("attackDistance") / 100.0f;
        return minus + juce::String (9.0f * z, 1) + " dB" + dotSep + juce::String (juce::roundToInt (25.0f * z)) + " ms later";
    });
    auto& spread = P.add<BarWidget> ("Spread", val ("attackSpread", [] (float v) { return mat::pct (v / 100.0f); }), barX, 116.0f, barW, "Spread");
    for (auto* b : { &pan, &dist, &spread })
    {
        b->asRow (78.0f, 164.0f);
        b->colour = col;
        b->live = isOwn;
    }
    P.text ({ 0.0f, 138.0f, colW, 38.0f }, uiFont (type::least), mat::smoke,
            [isOwn] {
                return isOwn() ? juce::String ("**Own place.** Every attack flashes at one point of the room: a crisp front edge apart from the clouds. Drag its star in the room.")
                               : juce::String ("**With the layers.** Each attack flashes where its layer is, moving with it.");
            },
            juce::Justification::topLeft, true)
        .lineSpacing = 3.0f;
}

// ---- SPACE · the presets (opened by the key beside the title): a card each, its picture moving
void SpaceControls::buildSceneBrowser()
{
    auto& P = *panel;
    const int n = layersShown() > 0 ? layersShown() : 6;
    // (two across, down the column: its picture at the left, its name and what it is beside it)
    constexpr float gap = 6.0f, w = (colW - gap) / 2.0f, h = 92.0f;
    for (int i = 0; i < gss::numSpaceScenes; ++i)
    {
        const auto scene = gss::spaceScene (i, n);
        const float x = static_cast<float> (i % 2) * (w + gap), y = bodyTop + static_cast<float> (i / 2) * (h + gap);
        const float fan = n > 1 ? 0.5f * (scene.places[static_cast<std::size_t> (n - 1)].x - scene.places[0].x) : 0.0f;
        const float x0c = n > 1 ? 0.5f * (scene.places[static_cast<std::size_t> (n - 1)].x + scene.places[0].x) : scene.places[0].x;
        const auto motion = scene.motions[0];
        const float stagger = scene.stagger;
        const juce::String name (scene.name), about (scene.about);
        auto& card = P.add<ApertureWidget> ("Scene " + name, juce::Rectangle<float> (x, y, w, h),
                                            [this, motion, fan, x0c, stagger, name, about] (juce::Graphics& g, juce::Rectangle<float> r, float, bool on, bool hot) {
                                                glyph (g, r.getX() + 60.0f, r.getCentreY(), 44.0f, 15.0f, motion.kind, motion.amount, layerColours(),
                                                       on ? 1.0f : hot ? 0.9f : 0.6f, classic ? 0.0f : fan, classic ? 0.0f : stagger, x0c,
                                                       juce::Time::getMillisecondCounterHiRes() * 0.001);
                                                cardWords (g, r.withTrimmedLeft (106.0f).withTrimmedBottom (6.0f), name, about, on, hot);
                                            },
                                            [this, i] { return sel.scene == i; }, [this, i] { applyScene (i); });
        card.colour = [] { return mat::tungsten; };
        card.moves = [this, i] { return sel.scene == i; };
        card.setTooltip (classic ? "The whole sound's place and motion change; the effects and the room's objects stay as they are"
                                 : "Every layer's place and motion change at once; the effects and the room's objects stay as they are");
    }
}
} // namespace gssui
