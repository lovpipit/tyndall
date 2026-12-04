#include "plugin/SpaceControlsParts.h"

// The rest: SpaceBuildSpace.cpp, SpaceBuildFx.cpp, SpacePanelStrip.cpp; the helpers in SpaceControlsParts.h.

namespace gssui
{
// ---------------------------------------------------------------------------------------------- the controls
SpaceControls::SpaceControls (GssAudioProcessor& p, SpaceView& r, SpaceSelection& s, bool fxPage)
    : processor (p), room (r), sel (s), fx (fxPage)
{
    panel = std::make_unique<Panel>();
    strip = std::make_unique<Strip> (*this);
    addAndMakeVisible (*panel);
    addAndMakeVisible (*strip);
    setInterceptsMouseClicks (false, true);
}

SpaceControls::~SpaceControls() = default;

void SpaceControls::resized()
{
    panel->setBounds (getLocalBounds());
    strip->setBounds (0, 0, width, static_cast<int> (railH));
}

juce::RangedAudioParameter* SpaceControls::param (const juce::String& id) const
{
    return processor.getState().getParameter (id);
}

std::vector<int> SpaceControls::glassKinds() const
{
    std::vector<int> kinds;
    if (fx)
        for (int i = 0; i < gss::Room::maxPanes; ++i)
            kinds.push_back (std::clamp (juce::roundToInt (raw ("glass" + juce::String (i + 1) + "Type")), 0, 4));
    return kinds;
}

float SpaceControls::raw (const juce::String& id) const
{
    // (as it is heard: its own value, or where a macro holds it)
    return processor.getState().getRawParameterValue (id) != nullptr ? processor.valueHeard (id) : 0.0f;
}

void SpaceControls::put (const juce::String& id, float real)
{
    if (auto* p = param (id))
        setOnce (*p, real);
}

Value SpaceControls::val (const juce::String& id, std::function<juce::String (float)> words) const
{
    if (auto* p = param (id))
    {
        auto v = valueOf (*p, std::move (words));
        // The macros' links: held, it shows where its macro has it and is not turned by hand (its
        // own macro's while that is linked: turned again); turned while a macro is linked, it tells.
        auto* self = const_cast<SpaceControls*> (this);
        const auto mine = [self, id] {
            const int m = self->processor.macroHolding (id);
            return m < 0 || (self->linking != nullptr && self->linking->macro == m);
        };
        v.heldBy = [self, id] { return self->processor.macroHolding (id); };
        v.get = [self, id, p, get = v.get] { return self->processor.macroHolding (id) >= 0 ? p->convertTo0to1 (self->processor.valueHeard (id)) : get(); };
        v.begin = [self, id, mine, begin = v.begin] {
            if (! mine())
                return;
            if (self->linking != nullptr && self->linking->macro >= 0 && self->linking->began)
                self->linking->began (id);
            begin();
        };
        v.set = [self, id, mine, set = v.set] (float x) {
            if (! mine())
                return;
            set (x);
            if (self->linking != nullptr && self->linking->macro >= 0 && self->linking->moved)
                self->linking->moved (id, std::clamp (x, 0.0f, 1.0f));
        };
        v.end = [self, id, mine, end = v.end] {
            if (! mine())
                return;
            end();
            if (self->linking != nullptr && self->linking->macro >= 0 && self->linking->ended)
                self->linking->ended (id);
        };
        return v;
    }
    jassertfalse;
    Value v;
    v.get = [] { return 0.0f; };
    v.set = [] (float) {};
    return v;
}

void SpaceControls::putAll (const std::vector<std::pair<juce::String, float>>& list)
{
    // (begun together, set, ended together: the host records one change, the audio thread never
    // reads half of it for long)
    std::vector<std::pair<juce::RangedAudioParameter*, float>> changes;
    for (const auto& [id, value] : list)
        if (auto* p = param (id))
            if (const float to = p->convertTo0to1 (value); std::abs (p->getValue() - to) > 1.0e-6f)
                changes.emplace_back (p, to);
    for (auto& [p, to] : changes)
        p->beginChangeGesture();
    for (auto& [p, to] : changes)
        p->setValueNotifyingHost (to);
    for (auto& [p, to] : changes)
        p->endChangeGesture();
}

int SpaceControls::layersShown() const noexcept
{
    return std::clamp (layers, 0, SpaceView::maxLayers);
}

juce::Colour SpaceControls::cloudColour (int layer) const
{
    return colours::layer (layer, std::max (1, layers));
}

std::vector<juce::Colour> SpaceControls::layerColours() const
{
    std::vector<juce::Colour> out;
    if (classic)
        return { mat::tungsten };
    const int n = layersShown() > 0 ? layersShown() : 6;
    for (int k = 0; k < n; ++k)
        out.push_back (colours::layer (k, n));
    return out;
}

juce::Colour SpaceControls::objectColour (Kind k) const
{
    switch (k)
    {
        case Kind::well: return mat::candle;
        case Kind::fog: return mat::mist;
        case Kind::strings: return mat::tungsten;
        case Kind::glass:
        {
            for (int p = 0; p < gss::Room::maxPanes; ++p)
                if (raw ("glass" + juce::String (p + 1) + "On") > 0.5f)
                    return SpaceView::glassColour (static_cast<gss::GlassColour> (std::clamp (juce::roundToInt (raw ("glass" + juce::String (p + 1) + "Colour")), 0, 5)));
            return SpaceView::glassColour (gss::GlassColour::chord);
        }
        default: break;
    }
    return mat::tungsten;
}

juce::Colour SpaceControls::selectedColour() const
{
    switch (sel.kind)
    {
        case Kind::layer: return cloudColour (sel.layer);
        case Kind::attacks: return mat::daylight;
        case Kind::all:
        case Kind::whole: return mat::tungsten;
        default: return objectColour (sel.kind);
    }
}

juce::Colour SpaceControls::chipColour (const Chip& c) const
{
    if (c.kind == Kind::layer)
        return cloudColour (c.layer);
    if (c.kind == Kind::attacks)
        return mat::daylight;
    if (c.kind == Kind::all || c.kind == Kind::whole)
        return mat::tungsten;
    return objectColour (c.kind);
}

juce::String SpaceControls::cloudId() const
{
    return sel.kind == Kind::layer ? "layer" + juce::String (sel.layer + 1) : juce::String ("whole");
}

bool SpaceControls::anySolo() const
{
    for (int k = 0; k < layersShown(); ++k)
        if (raw ("layer" + juce::String (k + 1) + "Solo") > 0.5f)
            return true;
    return false;
}

bool SpaceControls::silent (int k) const
{
    const juce::String id = "layer" + juce::String (k + 1);
    return raw (id + "Mute") > 0.5f || (anySolo() && raw (id + "Solo") <= 0.5f);
}

bool SpaceControls::effectOn (const juce::String& cloud, int e) const
{
    return raw (cloud + effectKeys[e] + "On") > 0.5f;
}

float SpaceControls::effectAmount (const juce::String& cloud, int e) const
{
    if (e >= numEffects)  // (a glitch: its chance)
        return raw (cloud + effectKeys[e]) / 100.0f;
    switch (e)
    {
        case 0: return std::abs (raw (cloud + "Stretch")) / 100.0f;
        case 1: return raw (cloud + "StripAmount") / 100.0f;
        case 2: return raw (cloud + "Excite") / 100.0f;
        case 3: return raw (cloud + "Disperse") / 300.0f;
        default: return raw (cloud + "PrismAmount") / 100.0f;
    }
}

int SpaceControls::effectsOn (const juce::String& cloud) const
{
    int n = 0;
    for (int e = 0; e < numRows; ++e)
        n += effectOn (cloud, e) ? 1 : 0;
    return n;
}

juce::String SpaceControls::effectsSaid (const juce::String& cloud) const
{
    juce::StringArray on;
    for (int e = 0; e < numRows; ++e)
        if (effectOn (cloud, e))
            on.add (effectNames[e]);
    return on.joinIntoString (dotSep);
}

bool SpaceControls::objectOn (Kind k) const
{
    switch (k)
    {
        case Kind::well: return raw ("wellOn") > 0.5f;
        case Kind::fog: return raw ("fogOn") > 0.5f;
        case Kind::strings: return raw ("stringsOn") > 0.5f;
        case Kind::glass:
            for (int p = 0; p < gss::Room::maxPanes; ++p)
                if (raw ("glass" + juce::String (p + 1) + "On") > 0.5f)
                    return true;
            return false;
        default: return false;
    }
}

void SpaceControls::setEffect (const juce::String& cloud, int e, bool on)
{
    std::vector<std::pair<juce::String, float>> changes { { cloud + effectKeys[e] + "On", on ? 1.0f : 0.0f } };
    if (on)
    {
        // (its amount where the switch alone is heard: an old project's 0 to the default)
        const auto byDefault = [this, &changes] (const juce::String& id) {
            if (auto* p = param (id); p != nullptr && std::abs (raw (id)) < 1.0e-4f)
                changes.emplace_back (id, p->convertFrom0to1 (p->getDefaultValue()));
        };
        if (e == 0)
            byDefault (cloud + "Stretch");
        else if (e == 1 && juce::roundToInt (raw (cloud + "Strip")) == 0)
            changes.emplace_back (cloud + "Strip", 1.0f);
        else if (e == 2)
            byDefault (cloud + "Excite");
        else if (e == 3)
            byDefault (cloud + "Disperse");
        else if (e == 4 && juce::roundToInt (raw (cloud + "Prism")) == 0)
            changes.emplace_back (cloud + "Prism", 1.0f);
        else if (e >= numEffects)
            byDefault (cloud + effectKeys[e]);
    }
    putAll (changes);
}

void SpaceControls::setObject (int object, bool on)
{
    juce::String id;
    if (object == SpaceView::wellObject)
        id = "well";
    else if (object == SpaceView::fogObject)
        id = "fog";
    else if (object == SpaceView::stringsObject)
        id = "strings";
    else if (object >= SpaceView::paneObject && object < SpaceView::fogObject)
        id = "glass" + juce::String (object - SpaceView::paneObject + 1);
    else
        return;
    std::vector<std::pair<juce::String, float>> changes { { id + "On", on ? 1.0f : 0.0f } };
    if (auto* p = param (id + "Amount"); on && p != nullptr && raw (id + "Amount") < 1.0e-4f)
        changes.emplace_back (id + "Amount", p->convertFrom0to1 (p->getDefaultValue()));
    putAll (changes);
}

juce::String SpaceControls::chipSub (const Chip& c) const
{
    const auto motionOf = [this] (const juce::String& id) {
        const int kind = std::clamp (juce::roundToInt (raw (id + "Motion")), 0, 9), flow = juce::roundToInt (raw (id + "Flow"));
        const juce::String f = flow == 1 ? "Fall" : flow == 2 ? "Rise" : "";
        if (kind == 0)
            return f.isEmpty() ? juce::String ("Still") : "Still" + dotSep + f;
        return titleCase (motionNamesUpper[kind]) + " " + juce::String (juce::roundToInt (raw (id + "MotionAmount"))) + " %" + (f.isEmpty() ? juce::String() : dotSep + f);
    };
    switch (c.kind)
    {
        case Kind::all:
        {
            if (! fx)
            {
                int n = 0;
                for (int k = 0; k < layersShown(); ++k)
                    n += juce::roundToInt (raw ("layer" + juce::String (k + 1) + "Motion")) > 0 ? 1 : 0;
                return n > 0 ? juce::String (n) + " of " + juce::String (layersShown()) + " moving" : juce::String ("All still");
            }
            int n = 0;
            for (int k = 0; k < layersShown(); ++k)
                n += effectsOn ("layer" + juce::String (k + 1));
            return n > 0 ? juce::String (n) + " effects on" : juce::String ("No effects");
        }
        case Kind::layer:
        case Kind::whole:
        {
            const juce::String id = c.kind == Kind::whole ? juce::String ("whole") : "layer" + juce::String (c.layer + 1);
            if (c.kind == Kind::layer && raw (id + "Mute") > 0.5f)
                return "Muted";
            if (c.kind == Kind::layer && silent (c.layer))
                return "Silent (solo)";
            if (! fx)
                return motionOf (id);
            const auto said = effectsSaid (id);
            return said.isEmpty() ? juce::String ("No effects") : said;
        }
        case Kind::attacks: return raw ("attackOwnPlace") > 0.5f ? "Own place" : "With the layers";
        case Kind::glass:
        {
            int n = 0;
            for (int p = 0; p < gss::Room::maxPanes; ++p)
                n += raw ("glass" + juce::String (p + 1) + "On") > 0.5f ? 1 : 0;
            return n > 0 ? juce::String (n) + " of 3 on" : juce::String ("Off");
        }
        case Kind::well: return objectOn (c.kind) ? "Pull " + juce::String (juce::roundToInt (raw ("wellAmount"))) + " %" : juce::String ("Off");
        case Kind::fog: return objectOn (c.kind) ? "Density " + juce::String (juce::roundToInt (raw ("fogAmount"))) + " %" : juce::String ("Off");
        case Kind::strings:
            return objectOn (c.kind) ? juce::String (juce::roundToInt (raw ("stringsTuning")) == 1 ? "Chord" : "Key") + dotSep
                                           + juce::String (juce::roundToInt (raw ("stringsAmount"))) + " %"
                                     : juce::String ("Off");
    }
    return {};
}

// ---------------------------------------------------------------------------------------------- selecting
int SpaceControls::roomThing() const noexcept
{
    switch (sel.kind)
    {
        case Kind::layer: return sel.layer;
        case Kind::whole: return SpaceView::whole;
        case Kind::attacks: return SpaceView::attacks;
        case Kind::well: return SpaceView::wellObject;
        case Kind::fog: return SpaceView::fogObject;
        case Kind::strings: return SpaceView::stringsObject;
        case Kind::glass: return SpaceView::paneObject + std::clamp (sel.pane, 0, gss::Room::maxPanes - 1);
        case Kind::all: break;
    }
    return -1;
}

int SpaceControls::hotObject() const noexcept
{
    if (strip != nullptr && strip->hover >= 0 && strip->hover < static_cast<int> (strip->chips.size()))
    {
        const auto& c = strip->chips[static_cast<std::size_t> (strip->hover)];
        if (c.kind == Kind::well)
            return SpaceView::wellObject;
        if (c.kind == Kind::fog)
            return SpaceView::fogObject;
        if (c.kind == Kind::strings)
            return SpaceView::stringsObject;
        if (c.kind == Kind::glass)
            return SpaceView::paneObject + std::clamp (sel.pane, 0, gss::Room::maxPanes - 1);
    }
    if (fx && sel.kind != Kind::all && sel.kind != Kind::layer && sel.kind != Kind::whole && sel.kind != Kind::attacks)
        return roomThing();
    return -1;
}

void SpaceControls::select (Kind kind, int layer)
{
    if (kind == Kind::layer && (classic || layer < 0 || layer >= std::max (1, layersShown())))
        return;
    // (the presets open: choosing what is chosen already closes them; choosing another closes them
    // too unless its page has the same presets, the sound presets from ALL LAYERS to a layer)
    if (kind == sel.kind && (kind != Kind::layer || layer == sel.layer))
    {
        if (sel.browse != SpaceSelection::Browse::none)
        {
            sel.browse = SpaceSelection::Browse::none;
            ++sel.version;
        }
        return;
    }
    const bool wasLayer = sel.kind == Kind::layer;
    sel.kind = kind;
    if (kind == Kind::layer)
        sel.layer = layer;
    sel.browse = browsing();  // (none unless the page chosen shows the ones open)
    // (the sound presets kept open from ALL LAYERS to a layer or back: for what the page shows now,
    // as when opened there; from a layer to another the scope chosen stays)
    if (sel.browse == SpaceSelection::Browse::sounds && wasLayer != (kind == Kind::layer))
        sel.scopeAll = kind != Kind::layer;
    ++sel.version;  // (made again on the next update: never under the widget whose click chose it)
    strip->repaint();
    room.setSelected (roomThing());
}

void SpaceControls::selectFromRoom (int which)
{
    if (which >= 0 && which < SpaceView::maxLayers)
        select (Kind::layer, which);
    else if (which == SpaceView::whole)
        select (Kind::whole);
    else if (which == SpaceView::attacks)
    {
        if (! fx)
            select (Kind::attacks);
    }
    else if (which == SpaceView::wellObject)
        select (Kind::well);
    else if (which == SpaceView::fogObject)
        select (Kind::fog);
    else if (which == SpaceView::stringsObject)
        select (Kind::strings);
    else if (which >= SpaceView::paneObject && which < SpaceView::fogObject)
    {
        const int pane = which - SpaceView::paneObject;
        // (its own sub-section the one open, and it the pane in focus)
        const juce::StringArray its ("pane" + juce::String (pane + 1));
        const bool same = sel.kind == Kind::glass && sel.pane == pane && sel.open["F:glass"] == its;
        sel.pane = pane;
        sel.open["F:glass"] = its;
        sel.seen.addIfNotAlreadyThere ("F:glass");
        if (sel.kind == Kind::glass)
        {
            if (! same)
                ++sel.version;
            return;
        }
        select (Kind::glass);
    }
}

void SpaceControls::update (int layers_, bool classic_, int bands_)
{
    layers = std::clamp (layers_, 0, 16);
    classic = classic_;
    bands = std::max (1, bands_);
    // (what this page can show: its own home else; only a page that shows fixes it: the owner
    // updates the shown pages only, the other page makes itself again from the shared version)
    const auto home = classic ? Kind::whole : Kind::all;
    bool fix = false;
    if (classic && (sel.kind == Kind::all || sel.kind == Kind::layer))
        fix = true;
    if (! classic && sel.kind == Kind::whole)
        fix = true;
    if (sel.kind == Kind::layer && sel.layer >= layersShown())
        fix = true;
    if (! fx && (sel.kind == Kind::well || sel.kind == Kind::fog || sel.kind == Kind::strings || sel.kind == Kind::glass))
        fix = true;
    if (fx && sel.kind == Kind::attacks)
        fix = true;
    if (fix && getParentComponent() != nullptr && getParentComponent()->isVisible())
    {
        sel.kind = home;
        ++sel.version;
    }
    if (builtVersion != sel.version || builtLayers != layersShown() || builtClassic != classic || builtGlass != glassKinds())
        rebuild();
    checkMarks();
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const bool animate = now - lastAnimation > 1.0 / 30.0;
    if (animate)
        lastAnimation = now;
    const bool states = now - lastStates > 1.0 / 15.0;
    if (states)
        lastStates = now;
    panel->tick (now, animate, states);
    if (states)
        strip->tick();
    if (panel->getAlpha() < 1.0f)
        panel->setAlpha (std::min (1.0f, panel->getAlpha() + 0.08f));
}

// ---------------------------------------------------------------------------------------------- presets
SpaceSelection::Browse SpaceControls::browsing() const
{
    using Browse = SpaceSelection::Browse;
    // (only where this page has their key: SPACE's scenes at its home; FX's sounds there and on a
    // layer, its rooms at its home)
    const bool home = sel.kind == Kind::all || sel.kind == Kind::whole;
    if (! fx)
        return sel.browse == Browse::scenes && home ? Browse::scenes : Browse::none;
    if (sel.browse == Browse::sounds && (home || sel.kind == Kind::layer))
        return Browse::sounds;
    if (sel.browse == Browse::rooms && home)
        return Browse::rooms;
    return Browse::none;
}

int SpaceControls::numSounds() noexcept
{
    return static_cast<int> (soundPresets().size());
}

juce::String SpaceControls::soundName (int index)
{
    return index >= 0 && index < numSounds() ? juce::String (soundPresets()[static_cast<std::size_t> (index)].name) : juce::String();
}

void SpaceControls::applySoundToAll (int index)
{
    const bool all = sel.scopeAll;
    const auto kind = sel.kind;
    sel.scopeAll = true;
    sel.kind = Kind::all;
    applySound (index);
    sel.scopeAll = all;
    sel.kind = kind;
}

int SpaceControls::numRooms() noexcept
{
    return static_cast<int> (roomPresets().size());
}

void SpaceControls::applyScene (int index)
{
    if (index < 0 || index >= gss::numSpaceScenes)
        return;
    // (the layers the sample has: these controls know them only while their page shows, 2026-11-14:
    // from the simple mode a scene fanned sixteen, and a sample's six all stood on the left)
    int n = layersShown();
    if (n <= 0)
        if (const auto overview = processor.getOverview (GssAudioProcessor::slotA); overview != nullptr && overview->layers > 0)
            n = std::min (overview->layers, gss::InstrumentSettings::maxLayers);
    if (n <= 0)
        n = gss::InstrumentSettings::maxLayers;
    const gss::SpaceScene scene = gss::spaceScene (index, n);
    std::vector<std::pair<juce::String, float>> changes;
    const auto cloud = [&changes] (const juce::String& id, const gss::GrainPlace& place, const gss::GrainMotion& motion) {
        changes.emplace_back (id + "Pan", place.x * 100.0f);
        changes.emplace_back (id + "Distance", place.z * 100.0f);
        changes.emplace_back (id + "Spread", place.spread * 100.0f);
        changes.emplace_back (id + "Motion", static_cast<float> (motion.kind));
        changes.emplace_back (id + "Flow", static_cast<float> (motion.flow));
        changes.emplace_back (id + "MotionAmount", motion.amount * 100.0f);
        changes.emplace_back (id + "Clock", static_cast<float> (motion.clock));
    };
    for (int k = 0; k < GssAudioProcessor::spaceLayers; ++k)
        cloud ("layer" + juce::String (k + 1), scene.places[static_cast<std::size_t> (k)], scene.motions[static_cast<std::size_t> (k)]);
    cloud ("whole", scene.whole, scene.wholeMotion);
    changes.emplace_back ("attackOwnPlace", 0.0f);
    changes.emplace_back ("motionStagger", scene.stagger * 100.0f);
    putAll (changes);
    sel.scene = index;
    markScene();
}

void SpaceControls::applySound (int index)
{
    if (index < 0 || index >= numSounds())
        return;
    std::vector<juce::String> targets;
    if (classic)
        targets.push_back ("whole");
    else if (sel.scopeAll || sel.kind != Kind::layer)
        for (int k = 0; k < GssAudioProcessor::spaceLayers; ++k)
            targets.push_back ("layer" + juce::String (k + 1));
    else
        targets.push_back ("layer" + juce::String (sel.layer + 1));
    std::vector<std::pair<juce::String, float>> changes;
    for (const auto& id : targets)
    {
        for (const auto& [suffix, value] : effectDefaults())
            changes.emplace_back (id + suffix, value);
        for (const auto& [suffix, value] : soundPresets()[static_cast<std::size_t> (index)].set)
            changes.emplace_back (id + suffix, value);
    }
    putAll (changes);
    sel.sound = index;
    markSound();
}

void SpaceControls::applyRoom (int index)
{
    if (index < 0 || index >= numRooms())
        return;
    std::vector<std::pair<juce::String, float>> changes;
    for (const char* id : objectSwitches)
        changes.emplace_back (id, 0.0f);
    for (const auto& [id, value] : roomPresets()[static_cast<std::size_t> (index)].set)
    {
        for (auto& c : changes)
            if (c.first == id)
                c.first = {};
        changes.emplace_back (id, value);
    }
    changes.erase (std::remove_if (changes.begin(), changes.end(), [] (const auto& c) { return c.first.isEmpty(); }), changes.end());
    putAll (changes);
    sel.room = index;
    markRoom();
}

void SpaceControls::markScene()
{
    sel.sceneMark.clear();
    const auto mark = [this] (const juce::String& id) {
        if (auto* p = param (id))
            sel.sceneMark.emplace_back (p, p->getValue());
    };
    for (int k = 0; k <= GssAudioProcessor::spaceLayers; ++k)
    {
        const juce::String id = k < GssAudioProcessor::spaceLayers ? "layer" + juce::String (k + 1) : juce::String ("whole");
        for (const char* s : { "Pan", "Distance", "Spread", "Motion", "Flow", "MotionAmount", "Clock" })
            mark (id + s);
    }
    mark ("motionStagger");
    mark ("attackOwnPlace");
}

void SpaceControls::markSound()
{
    sel.soundMark.clear();
    for (int k = 0; k <= GssAudioProcessor::spaceLayers; ++k)
    {
        const juce::String id = k < GssAudioProcessor::spaceLayers ? "layer" + juce::String (k + 1) : juce::String ("whole");
        for (const auto& [suffix, value] : effectDefaults())
            if (auto* p = param (id + suffix))
                sel.soundMark.emplace_back (p, p->getValue());
    }
}

void SpaceControls::markRoom()
{
    sel.roomMark.clear();
    const auto mark = [this] (const juce::String& id) {
        if (auto* p = param (id))
            sel.roomMark.emplace_back (p, p->getValue());
    };
    for (const char* id : roomIds)
        mark (id);
    for (int i = 0; i < gss::Room::maxPanes; ++i)
        for (const char* s : { "On", "Amount", "X", "Distance", "Size", "Colour", "Type", "Tone", "Shift", "ShiftMode", "Tuning" })
            mark ("glass" + juce::String (i + 1) + s);
}

void SpaceControls::checkMarks()
{
    const auto changed = [] (const std::vector<std::pair<juce::RangedAudioParameter*, float>>& mark) {
        for (const auto& [p, v] : mark)
            if (std::abs (p->getValue() - v) > 1.0e-5f)
                return true;
        return false;
    };
    if (sel.scene >= 0 && changed (sel.sceneMark))
        sel.scene = -1;
    if (sel.sound >= 0 && changed (sel.soundMark))
        sel.sound = -1;
    if (sel.room >= 0 && changed (sel.roomMark))
        sel.room = -1;
}

void SpaceControls::copyToAll()
{
    const juce::String from = cloudId();
    std::vector<std::pair<juce::String, float>> changes;
    for (int k = 0; k < GssAudioProcessor::spaceLayers; ++k)
    {
        const juce::String to = "layer" + juce::String (k + 1);
        if (to == from)
            continue;
        if (! fx)
            for (const char* s : { "Motion", "Flow", "MotionAmount", "Clock", "Doppler" })
                changes.emplace_back (to + s, raw (from + s));
        else
            for (const auto& [suffix, value] : effectDefaults())
                changes.emplace_back (to + suffix, raw (from + suffix));
    }
    putAll (changes);
    copiedUntil = juce::Time::getMillisecondCounterHiRes() * 0.001 + 1.4;
}


// ---------------------------------------------------------------------------------------------- the column's sub-sections
juce::String SpaceControls::viewKey() const
{
    static const char* const kinds[] { "all", "layer", "whole", "attacks", "well", "fog", "strings", "glass" };
    return juce::String (fx ? "F:" : "S:") + kinds[static_cast<int> (sel.kind)];
}

SpaceControls::Panel& SpaceControls::group (const juce::String& id, const juce::String& label, const juce::String& note, juce::Rectangle<float> from,
                                            std::function<juce::String()> summary, bool openAtFirst)
{
    auto& g = panel->groups.emplace_back();
    g.id = id;
    g.label = label;
    g.note = note;
    g.summary = std::move (summary);
    g.from = from;
    g.wanted = openAtFirst;
    g.holder = std::make_unique<juce::Component>();
    g.holder->setInterceptsMouseClicks (false, true);
    g.body = std::make_unique<Panel>();
    g.holder->addAndMakeVisible (*g.body);
    panel->addChildComponent (*g.holder);
    return *g.body;
}

float SpaceControls::groupsHeight (const juce::StringArray& openIds) const
{
    const auto n = static_cast<float> (panel->groups.size());
    float h = n * groupHead + std::max (0.0f, n - 1.0f) * groupGap;
    for (const auto& g : panel->groups)
        if (openIds.contains (g.id))
            h += g.from.getHeight() + groupPad;
    return h;
}

void SpaceControls::toggleGroup (const juce::String& id)
{
    auto& open = sel.open[viewKey()];
    if (open.contains (id))
        open.removeString (id);
    else
    {
        // (opened: the ones opened longest ago fold until it has its room)
        open.add (id);
        while (groupsHeight (open) > colH - bodyTop && open.size() > 1)
            open.remove (0);
        // (the glass: the pane whose sub-section is opened is the pane in focus, the room's too)
        if (fx && sel.kind == Kind::glass && id.startsWith ("pane"))
            sel.pane = std::clamp (id.substring (4).getIntValue() - 1, 0, gss::Room::maxPanes - 1);
    }
    ++sel.version;  // (made again on the next update)
}

void SpaceControls::layoutGroups()
{
    auto& P = *panel;
    if (P.groups.empty())
        return;
    const juce::String key = viewKey();
    auto& open = sel.open[key];
    if (! sel.seen.contains (key))
    {
        // A view shown for the first time: the ones it wants open, as many from the top as fit.
        sel.seen.add (key);
        open.clear();
        for (const auto& g : P.groups)
            if (g.wanted)
                open.add (g.id);
        while (groupsHeight (open) > colH - bodyTop && open.size() > 1)
            open.remove (open.size() - 1);
    }
    // (ids of ones no longer there: forgotten)
    for (int i = open.size(); --i >= 0;)
    {
        bool there = false;
        for (const auto& g : P.groups)
            there = there || g.id == open[i];
        if (! there)
            open.remove (i);
    }
    // (what is there now: more layers can make one too high to stay open beside the others)
    while (groupsHeight (open) > colH - bodyTop && open.size() > 1)
        open.remove (0);
    float y = bodyTop;
    for (auto& g : P.groups)
    {
        const bool isOpen = open.contains (g.id);
        const juce::Rectangle<float> row (0.0f, y, colW, groupHead);
        P.painters.push_back ({ row,
                                [row, label = g.label, note = g.note, summary = g.summary, isOpen] (juce::Graphics& gr) {
                                    // its chevron (down: open), its name, the etched line, a word at the right
                                    const float cx = row.getX() + 5.0f, cy = row.getCentreY();
                                    juce::Path chevron;
                                    if (isOpen)
                                    {
                                        chevron.startNewSubPath (cx - 3.5f, cy - 1.8f);
                                        chevron.lineTo (cx, cy + 1.8f);
                                        chevron.lineTo (cx + 3.5f, cy - 1.8f);
                                    }
                                    else
                                    {
                                        chevron.startNewSubPath (cx - 1.8f, cy - 3.5f);
                                        chevron.lineTo (cx + 1.8f, cy);
                                        chevron.lineTo (cx - 1.8f, cy + 3.5f);
                                    }
                                    gr.setColour (mat::smoke);
                                    gr.strokePath (chevron, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                                    mat::section (gr, row.withTrimmedLeft (16.0f).withSizeKeepingCentre (row.getWidth() - 16.0f, 12.0f).withX (row.getX() + 16.0f), label,
                                                  isOpen || ! summary ? note : summary());
                                },
                                false,
                                [summary = g.summary, isOpen] { return isOpen || ! summary ? juce::String() : summary(); } });
        auto& hit = P.add<HitWidget> ("Fold " + g.label, row, [this, id = g.id] { toggleGroup (id); });
        hit.setTooltip (isOpen ? "Fold this away" : "Open this (if there is no room, the one opened longest ago folds)");
        y += groupHead;
        g.holder->setVisible (isOpen);
        if (isOpen)
        {
            g.holder->setBounds (juce::Rectangle<float> (0.0f, y + groupPad, colW, g.from.getHeight()).toNearestInt());
            // (its panel: from its own numbers' origin to the end of what it shows)
            g.body->setBounds (-juce::roundToInt (g.from.getX()), -juce::roundToInt (g.from.getY()), juce::roundToInt (g.from.getRight()) + 8,
                               juce::roundToInt (g.from.getBottom()) + 8);
            y += g.from.getHeight() + groupPad;
        }
        y += groupGap;
    }
}

// ---------------------------------------------------------------------------------------------- tests
std::vector<Words> SpaceControls::wordsForTests() const
{
    std::vector<Words> all;
    const std::function<void (const Panel&)> take = [&] (const Panel& from) {
        all.insert (all.end(), from.words.begin(), from.words.end());
        for (const auto& g : from.groups)
            if (g.body != nullptr && g.holder != nullptr && g.holder->isVisible())
                take (*g.body);
    };
    take (*panel);
    return all;
}

juce::StringArray SpaceControls::openSections() const
{
    juce::StringArray ids;
    if (const auto it = sel.open.find (viewKey()); it != sel.open.end())
        for (const auto& id : it->second)
            for (const auto& g : panel->groups)
                if (g.id == id && g.holder->isVisible())
                    ids.add (id);
    return ids;
}

float SpaceControls::sectionsHeight() const
{
    return groupsHeight (openSections());
}

juce::String SpaceControls::headerSaid() const
{
    juce::StringArray parts;
    for (const auto& w : panel->words)
        if (w.area.getY() >= titleY - 3.0f && w.area.getY() < titleY + 27.0f && w.text)
            parts.add (w.text());
    return parts.joinIntoString (" | ");
}

juce::Rectangle<int> SpaceControls::chipArea (Kind kind, int layer) const
{
    for (const auto& c : strip->chips)
        if (c.kind == kind && (kind != Kind::layer || c.layer == layer))
            return (c.r + strip->getPosition().toFloat() + getPosition().toFloat()).toNearestInt();
    return {};
}

juce::Component* SpaceControls::stripForTests() const
{
    return strip.get();
}

juce::Rectangle<float> SpaceControls::chipPartForTests (int layer, int part) const
{
    for (const auto& c : strip->chips)
        if (c.kind == Kind::layer && c.layer == layer)
            return part == 1 ? strip->muteArea (c) : part == 2 ? strip->soloArea (c) : c.r;
    return {};
}

juce::StringArray SpaceControls::controlNames() const
{
    juce::StringArray out;
    panel->names (out);
    return out;
}

juce::Component* SpaceControls::controlForTests (const juce::String& name) const
{
    return panel->find (name);
}

juce::Point<int> SpaceControls::controlAt (const juce::String& name) const
{
    if (auto* w = panel->find (name))
    {
        // (a knob: its collar's centre, a bar: its groove's middle, both in their panel's numbers;
        // else its own middle. In the content's px, wherever its panel is in the column.)
        const auto* in = w->getParentComponent();
        juce::Point<float> at = w->getBounds().getCentre().toFloat();
        if (auto* k = dynamic_cast<KnobWidget*> (w))
            at = k->centre();
        else if (auto* b = dynamic_cast<BarWidget*> (w))
            at = b->groove();
        return (getLocalPoint (in, at) + getPosition().toFloat()).toInt();
    }
    return {};
}

} // namespace gssui
