// GssAudioProcessorEditor::Content: the routes in the interface (2026-11-18, docs/art/mod_assign.html;
// the user: "lfo and env can both control the macros, set up and worked as in Phase Plant"). A source
// (an LFO, an envelope, what is played) has a plus key: pressed, a band in the top bar and a line
// round the window as when a macro is linked, and every control it can move wears a small knob.
// That knob dragged makes the route and sets how far; it stays by its source, where it is dragged
// again or double-clicked away. A control something moves shows where it is taken to outside its
// own ring, and what moves it in a tray (the mouse over it; the right button: kept open). MOD's
// routes are a list: a lamp (on or off), source and target, how far, a cross.

#include "plugin/EditorContent.h"

namespace
{
using Source = gssmod::Source;
constexpr Source routedSources[] { Source::lfo1, Source::lfo2, Source::lfo3, Source::lfo4, Source::env1, Source::env2,
                                   Source::velocity, Source::modWheel, Source::aftertouch, Source::key, Source::pitchBend };
constexpr int firstPlayed = 6;  // (those after the LFOs and the envelopes: in the routes' header)
constexpr float ringStart = 3.14159265f * 0.75f, ringEnd = 3.14159265f * 2.25f;  // (as the look's knobs)

int targetOfId (const juce::String& id)
{
    if (id.isEmpty())
        return -1;
    const juce::String wanted = id.startsWith ("mainMacro") ? "macro" + id.substring (9) : id;
    for (int t = 0; t < gssmod::numTargets; ++t)
        if (wanted == gssmod::targetId (t))
            return t;
    return -1;
}

const juce::String arrow (juce::CharPointer_UTF8 ("\xe2\x86\x92"));
} // namespace

juce::String GssAudioProcessorEditor::Content::targetSaid (int target) const
{
    if (gssmod::isMacroTarget (target))
    {
        const int m = target - gssmod::macroTarget1;
        const auto name = processor.macroName (m);
        return name == "Macro " + juce::String (m + 1) ? name : "M" + juce::String (m + 1) + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + name;
    }
    return gssmod::targetName (std::clamp (target, 0, gssmod::numTargets - 1));
}

void GssAudioProcessorEditor::Content::buildRoutes()
{
    const auto wire = [this] (RouteKnob& k) {
        k.onTurn = [this] (RouteKnob& knob, float depth) { routeTurned (knob.source, knob.target, depth); };
        k.onRelease = [this] (RouteKnob& knob) { routeReleased (knob.source, knob.target); };
        k.onRemove = [this] (RouteKnob& knob) { routeRemoved (knob.source, knob.target); };
    };
    for (std::size_t i = 0; i < sourceUi.size(); ++i)
    {
        auto& s = sourceUi[i];
        s.source = static_cast<int> (routedSources[i]);
        const juce::String said = gssmod::sourceNames[s.source];
        juce::Component& home = static_cast<int> (i) >= firstPlayed ? static_cast<juce::Component&> (*matrixSec) : mcoreSec->body;
        s.plus.setComponentID ("routePlus" + juce::String (s.source));
        s.plus.setTooltip ("Route " + said + ": press, then drag the small knob beside any control it should move");
        s.plus.onClick = [this, source = s.source] { setArming (arming == source ? 0 : source); };
        home.addAndMakeVisible (s.plus);
        if (static_cast<int> (i) >= firstPlayed)
        {
            caption (s.name, said, juce::Justification::centredRight);
            home.addAndMakeVisible (s.name);
        }
        for (auto& k : s.knobs)
        {
            wire (k);
            home.addChildComponent (k);
        }
        caption (s.more, {}, juce::Justification::centredLeft);
        s.more.setFont (gssui::uiFont (gssui::type::note));
        home.addChildComponent (s.more);
    }
    for (int k = 0; k < gssmod::numSlots; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        const juce::String id = "route" + juce::String (k + 1);
        auto& lamp = routeOnKey[i];
        lamp.getProperties().set ("gssLamp", true);
        lamp.setColour (juce::ToggleButton::tickColourId, gssui::colours::accent);
        lamp.setComponentID (id + "On");
        lamp.setTooltip ("On or off: off, it adds nothing and stays as it is");
        lamp.onClick = [this, k] { processor.setRouteOn (k, routeOnKey[static_cast<std::size_t> (k)].getToggleState()); };
        caption (routeSource[i], {}, juce::Justification::centredLeft);
        routeSource[i].setColour (juce::Label::textColourId, gssui::colours::text);
        routeSource[i].setComponentID (id + "Source");
        caption (routeTarget[i], {}, juce::Justification::centredLeft);
        routeTarget[i].setComponentID (id + "Target");
        for (juce::Component* c : std::initializer_list<juce::Component*> { &lamp, &routeSource[i], &routeTarget[i] })
            matrixSec->body.addChildComponent (*c);
    }
    caption (routesHint, "Nothing is routed yet: press + on a source, then drag the small knob beside a control", juce::Justification::centredLeft);
    routesHint.setFont (gssui::uiFont (gssui::type::note));
    routesHint.setComponentID ("routesHint");
    matrixSec->body.addChildComponent (routesHint);
    caption (routesCount, {}, juce::Justification::centredLeft);
    routesCount.setComponentID ("routesCount");
    matrixSec->addAndMakeVisible (routesCount);
    // The layer over everything: what the moved controls wear, the small knobs, the tray.
    overlay.onPaint = [this] (juce::Graphics& g) {
        paintHeldBy (g);  // (2026-11-25: under the routes' marks)
        paintRoutes (g);
    };
    addAndMakeVisible (overlay);
    overlay.addChildComponent (tray);
    tray.onSwitch = [this] (int slot, bool on) { processor.setRouteOn (slot, on); };
    tray.onRemove = [this] (int slot) { processor.removeRoute (slot); };
    for (auto& k : tray.knobs)
        wire (k);
    closer.owner = this;
    addMouseListener (&closer, true);
    // A macro something moves says where it is turned to and where it stands now.
    for (int m = 0; m < gssmod::numMacros; ++m)
        for (auto* slider : { static_cast<juce::Slider*> (&macros[static_cast<std::size_t> (m)].slider), static_cast<juce::Slider*> (&mainMacros[static_cast<std::size_t> (m)].slider) })
        {
            const auto own = slider->textFromValueFunction;
            slider->textFromValueFunction = [this, m, own] (double v) {
                if (! macroMoved[static_cast<std::size_t> (m)])
                    return own ? own (v) : juce::String (v, 1);
                return juce::String (juce::roundToInt (v)) + " % " + arrow + " " + juce::String (macroNowShown[static_cast<std::size_t> (m)]);
            };
        }
}

void GssAudioProcessorEditor::Content::Closer::mouseDown (const juce::MouseEvent& e)
{
    if (owner == nullptr)
        return;
    // (the simple mode: a picker's name pressed, its presets listed)
    if (owner->simple && ! e.mods.isPopupMenu())
        for (int i = 0; i < 3; ++i)
            if (e.eventComponent == &owner->pickers[static_cast<std::size_t> (i)].name)
            {
                owner->showPresets (PresetPanel::space + i);
                return;
            }
    // (2026-11-30: the top bar's list open: a press off it and its slot lets it go)
    if (owner->dropOpen() && e.eventComponent != owner->presetDrop.get() && ! owner->presetDrop->isParentOf (e.eventComponent)
        && e.eventComponent != &owner->presetSlot)
        owner->showDrop (false);
    // (2026-11-25: a held control's right button: let it go)
    if (e.mods.isPopupMenu() && owner->offerLetGo (e))
        return;
    // (the tray kept open: a press anywhere else lets it go)
    if (! owner->tray.isVisible() || ! owner->tray.pinned || e.mods.isPopupMenu())
        return;
    if (e.eventComponent != &owner->tray && ! owner->tray.isParentOf (e.eventComponent))
        owner->hideTray();
}

void GssAudioProcessorEditor::Content::setArming (int source)
{
    const bool can = std::any_of (std::begin (routedSources), std::end (routedSources), [source] (Source s) { return static_cast<int> (s) == source; });
    source = can && ! simple ? source : 0;
    if (source > 0 && linking.macro >= 0)
        setLinking (-1);
    arming = source;
    bannerNote.clear();
    if (arming > 0 && linksView)
    {
        // (the routes' list in view, not a macro's links)
        linksView = false;
        linksSeen = -1;
    }
    for (auto& s : sourceUi)
    {
        s.plus.armed = s.source == arming;
        s.plus.setTooltip (s.plus.armed ? juce::String ("Done") : "Route " + juce::String (gssmod::sourceNames[s.source])
                                                                      + ": press, then drag the small knob beside any control it should move");
        s.plus.repaint();
    }
    hideTray();
    anchorTick = 0;
    showBand();
}

void GssAudioProcessorEditor::Content::showBand()
{
    // (the band takes the top bar's middle: a macro being linked, or a source being routed)
    const bool on = linking.macro >= 0 || arming > 0;
    for (juce::Component* c : std::initializer_list<juce::Component*> { &presetSlot, &newKey, &libraryKey, &key.box, &mode.box, &outCaption, &outGain.slider, &limiter.button })
        c->setVisible (! on);
    load.setVisible (false);  // (2026-11-30: no Load sample key)
    if (on)
        showDrop (false);
    banner.setBounds (load.getX(), 11, modeSimple.getX() - 10 - load.getX(), 34);
    banner.routing = arming > 0;
    banner.tryIt.setVisible (arming <= 0);
    banner.done.setTooltip (arming > 0 ? "The routing done" : "The linking done");
    banner.setVisible (on);
    repaint();
}

void GssAudioProcessorEditor::Content::routeTurned (int source, int target, float depth)
{
    const int slot = processor.routeFor (source, target);
    if (slot >= 0)
    {
        // (2026-11-28: its range scaled, both ends: where it sits from the control goes with the depth,
        // from where the turn began, so a depth through 0 and back finds its offset again; an offset
        // with no depth stays as it is)
        if (turnFrom.source != source || turnFrom.target != target)
            for (const auto& r : processor.routes())
                if (r.slot == slot)
                    turnFrom = { source, target, r.offset, r.depth };
        const float offset = std::abs (turnFrom.depth) > 1.0e-4f ? std::clamp (turnFrom.offset * depth / turnFrom.depth, -1.0f, 1.0f) : turnFrom.offset;
        processor.setRouteRange (slot, offset, depth);
        return;
    }
    if (depth == 0.0f)
        return;
    if (processor.addRoute (source, target, depth) < 0)
        bannerNote = GssAudioProcessor::canRoute (source, target) ? "All sixteen routes are in use: take one away first" : "A macro does not move a macro";
    else
        bannerNote.clear();
}

void GssAudioProcessorEditor::Content::routeReleased (int source, int target)
{
    turnFrom = {};
    // (left at nothing: no route)
    for (const auto& r : processor.routes())
        if (r.source == source && r.target == target && std::abs (r.depth) < 0.005f && std::abs (r.offset) < 0.005f)
            processor.removeRoute (r.slot);
}

void GssAudioProcessorEditor::Content::routeRemoved (int source, int target)
{
    processor.removeRoute (processor.routeFor (source, target));
}

void GssAudioProcessorEditor::Content::controlAsked (juce::Slider& slider)
{
    if (simple)
        return;
    const int target = targetOfId (slider.getComponentID());
    const int holder = processor.macroHolding (slider.getComponentID());
    if (target < 0 && holder < 0)
        return;
    if (holder >= 0)
        return;  // (2026-11-25: a macro holds it: its menu, to let it go, is what the right button opens)
    scanAnchors();
    const auto box = getLocalArea (&slider, slider.getLocalBounds());
    showTray (target, slider.getComponentID(), box, true);
}

void GssAudioProcessorEditor::Content::askControl (const juce::String& id)
{
    // (tests: the control of that id, as shown now, asked as by the right button)
    const std::function<juce::Slider* (juce::Component&)> find = [&] (juce::Component& parent) -> juce::Slider* {
        for (auto* child : parent.getChildren())
        {
            if (! child->isVisible() || child == &overlay)
                continue;
            if (auto* s = dynamic_cast<juce::Slider*> (child))
            {
                if (s->getComponentID() == id)
                    return s;
                continue;
            }
            if (auto* found = find (*child))
                return found;
        }
        return nullptr;
    };
    if (auto* slider = find (*this))
        controlAsked (*slider);
}

void GssAudioProcessorEditor::Content::showTray (int target, const juce::String& id, juce::Rectangle<int> by, bool pin)
{
    std::vector<RouteTray::Row> rows;
    if (target >= 0)
        for (const auto& r : processor.routes())
            if (r.target == target)
                rows.push_back ({ r.slot, r.source, r.depth, r.on, r.offset });
    const int holder = id.isNotEmpty() ? processor.macroHolding (id) : -1;
    juce::String foot;
    if (holder >= 0)
        foot = processor.macroName (holder) + " holds it: it follows that macro";
    else if (target < 0)
        foot = "Nothing can be routed to it";
    else if (pin)
        foot = "Press + on a source to route it here";
    juce::String title = target >= 0 ? targetSaid (target) : juce::String();
    if (title.isEmpty())
        if (auto* parameter = processor.getState().getParameter (id))
            title = parameter->getName (40);
    tray.show (target, title, rows, foot);
    tray.pinned = pin;
    trayId = id;
    trayBy = by;
    int x = by.getCentreX() - tray.getWidth() / 2, y = by.getY() - tray.getHeight() - 4;
    if (y < 4)
        y = by.getBottom() + 4;
    tray.setTopLeftPosition (std::clamp (x, 4, std::max (4, getWidth() - tray.getWidth() - 4)), std::clamp (y, 4, std::max (4, getHeight() - tray.getHeight() - 4)));
    tray.setVisible (true);
    tray.toFront (false);
}

void GssAudioProcessorEditor::Content::hideTray()
{
    tray.setVisible (false);
    tray.pinned = false;
    hoverTarget = -1;
}

// Every control shown that a route can move: where it is (content px), and what the routes on it
// make of it. A slider by its parameter's id (MAIN's macros as the macros), SPACE's and FX's
// widgets by theirs, the A / B fader.
void GssAudioProcessorEditor::Content::scanAnchors()
{
    std::vector<Anchor> found;
    const std::function<void (juce::Component&, float, juce::Rectangle<int>)> walk = [&] (juce::Component& parent, float alpha, juce::Rectangle<int> clip) {
        for (auto* child : parent.getChildren())
        {
            if (! child->isVisible() || child == &overlay || child == &banner || child == presetPanel.get())
                continue;
            const float a = alpha * child->getAlpha();
            const auto whole = getLocalArea (child, child->getLocalBounds());
            Anchor anchor;
            anchor.control = child;
            if (auto* s = dynamic_cast<juce::Slider*> (child))
            {
                anchor.target = targetOfId (s->getComponentID());
                if (anchor.target >= 0)
                {
                    const auto area = getLocalArea (s, s->getLookAndFeel().getSliderLayout (*s).sliderBounds.toFloat());
                    anchor.id = s->getComponentID().startsWith ("mainMacro") ? "macro" + s->getComponentID().substring (9) : s->getComponentID();
                    if (s->isRotary())
                    {
                        const auto ring = gssui::knobRing (area);
                        anchor.kind = Anchor::Kind::knob;
                        anchor.centre = ring.centre;
                        anchor.radius = ring.radius;
                        const float body = ring.radius + 5.0f;
                        anchor.box = juce::Rectangle<float> (ring.centre.x - body, ring.centre.y - body, 2.0f * body, 2.0f * body).getSmallestIntegerContainer();
                    }
                    else if (s->getSliderStyle() == juce::Slider::LinearHorizontal)
                    {
                        anchor.kind = Anchor::Kind::line;
                        anchor.centre = { area.getX(), area.getCentreY() };
                        anchor.radius = area.getWidth();
                        anchor.box = area.getSmallestIntegerContainer();
                    }
                    else
                        anchor.target = -1;
                }
            }
            else if (auto* knob = dynamic_cast<gssui::KnobWidget*> (child))
            {
                anchor.target = targetOfId (knob->value.id);
                anchor.id = knob->value.id;
                anchor.box = whole;
            }
            else if (auto* bar = dynamic_cast<gssui::BarWidget*> (child))
            {
                anchor.target = targetOfId (bar->value.id);
                anchor.id = bar->value.id;
                anchor.box = whole;
                if (auto* home = bar->getParentComponent())
                {
                    // (its groove, as a slider's line)
                    const auto left = getLocalPoint (home, juce::Point<float> (bar->grooveLeft(), bar->groove().y));
                    anchor.kind = Anchor::Kind::line;
                    anchor.centre = left;
                    anchor.radius = bar->grooveWidth();
                    anchor.box = juce::Rectangle<float> (left.x, left.y - 7.0f, bar->grooveWidth(), 14.0f).getSmallestIntegerContainer();
                }
            }
            else if (auto* fader = dynamic_cast<gssui::MixFader*> (child))
            {
                // (its travel, down it: A at the top, B at the bottom)
                const auto travel = fader->travel();
                anchor.target = gssmod::mixB;
                anchor.id = "mixB";
                anchor.box = whole;
                anchor.kind = Anchor::Kind::fader;
                anchor.centre = getLocalPoint (fader, juce::Point<float> (travel.getCentreX(), travel.getY()));
                anchor.radius = travel.getHeight();
            }
            else
            {
                walk (*child, a, clip.getIntersection (whole));
                continue;
            }
            if (anchor.target >= 0 && a > 0.6f && clip.contains (anchor.box) && ! (presetsOpen() && presetPanel->getBounds().intersects (anchor.box)))
                found.push_back (anchor);
        }
    };
    walk (*this, 1.0f, getLocalBounds());
    // (what each wore: kept, so only a change is drawn again)
    for (auto& f : found)
        for (const auto& old : anchors)
            if (old.control == f.control && old.box == f.box)
            {
                f.moved = old.moved;
                f.low = old.low;
                f.high = old.high;
                f.now = old.now;
            }
    for (const auto& old : anchors)
        if (old.moved && std::none_of (found.begin(), found.end(), [&] (const Anchor& f) { return f.control == old.control && f.box == old.box; }))
            overlay.repaint (old.box.expanded (14));
    anchors = std::move (found);
}

std::vector<int> GssAudioProcessorEditor::Content::routeAnchorTargets()
{
    scanAnchors();
    std::vector<int> targets;
    for (const auto& a : anchors)
        targets.push_back (a.target);
    return targets;
}

std::vector<std::pair<int, int>> GssAudioProcessorEditor::Content::routeAnchorKinds()
{
    scanAnchors();
    std::vector<std::pair<int, int>> kinds;
    for (const auto& a : anchors)
        kinds.emplace_back (a.target, static_cast<int> (a.kind));
    return kinds;
}

// Where a moved control's bright mark stands for a place 0..1 of its range: outside a knob's ring,
// under a line, left of a fader's travel; a control that shows no more than that it is moved: at its
// top right corner.
juce::Point<float> GssAudioProcessorEditor::Content::routeMarkAt (const Anchor& a, float place)
{
    const float u = std::clamp (place, 0.0f, 1.0f);
    if (a.kind == Anchor::Kind::knob)
    {
        const float r = a.radius + 9.0f, angle = ringStart + (ringEnd - ringStart) * u;
        return { a.centre.x + std::cos (angle) * r, a.centre.y + std::sin (angle) * r };
    }
    if (a.kind == Anchor::Kind::line)
        return { a.centre.x + u * a.radius, a.centre.y + 6.0f };
    if (a.kind == Anchor::Kind::fader)
        return { a.centre.x - 13.0f, a.centre.y + u * a.radius };
    return { static_cast<float> (a.box.getRight()) - 5.0f, static_cast<float> (a.box.getY()) + 5.0f };
}

juce::Point<float> GssAudioProcessorEditor::Content::routeMark (int target) const
{
    for (const auto& a : anchors)
        if (a.target == target && a.moved)
            return routeMarkAt (a, a.now);
    return { -1.0f, -1.0f };
}

std::array<float, 3> GssAudioProcessorEditor::Content::routeShown (int target) const
{
    for (const auto& a : anchors)
        if (a.target == target && a.moved)
            return { a.low, a.high, a.now };
    return { -1.0f, -1.0f, -1.0f };
}

int GssAudioProcessorEditor::Content::routeKnobsBy (int source) const
{
    for (const auto& s : sourceUi)
        if (s.source == source)
            return s.shown;
    return 0;
}

juce::Point<int> GssAudioProcessorEditor::Content::smallKnobPlace (const Anchor& a)
{
    if (a.kind == Anchor::Kind::knob)
    {
        const float body = a.radius + 5.0f;
        return { juce::roundToInt (a.centre.x + body) - 14, juce::roundToInt (a.centre.y - body) - 10 };
    }
    if (a.kind == Anchor::Kind::line)
        return { a.box.getRight() + 2, a.box.getCentreY() - RouteKnob::side / 2 };
    // (the A / B fader, a widget of SPACE's or FX's: at its right, half way up)
    return { a.box.getRight() - RouteKnob::side + 4, a.box.getCentreY() - RouteKnob::side / 2 };
}

void GssAudioProcessorEditor::Content::paintRoutes (juce::Graphics& g)
{
    const auto light = gssui::colours::accent.get();
    for (const auto& a : anchors)
    {
        if (! a.moved)
            continue;
        if (a.kind == Anchor::Kind::knob)
        {
            // Outside its own ring: a line of beads as far as the routes take it, a bright one where it is now.
            const float r = a.radius + 9.0f;
            const int n = std::max (24, juce::roundToInt (r * 1.7f));
            const auto at = [&] (float u) {
                const float angle = ringStart + (ringEnd - ringStart) * u;
                return juce::Point<float> (a.centre.x + std::cos (angle) * r, a.centre.y + std::sin (angle) * r);
            };
            g.setColour (light.withAlpha (0.55f));
            for (int i = 0; i < n; ++i)
            {
                const float u = static_cast<float> (i) / static_cast<float> (n - 1);
                if (u < a.low - 0.012f || u > a.high + 0.012f)
                    continue;
                const auto p = at (u);
                g.fillRect (p.x - 0.6f, p.y - 0.6f, 1.2f, 1.2f);
            }
            const auto p = routeMarkAt (a, a.now);
            g.setGradientFill (juce::ColourGradient (light.withAlpha (0.35f), p.x, p.y, light.withAlpha (0.0f), p.x + 5.5f, p.y, true));
            g.fillEllipse (p.x - 5.5f, p.y - 5.5f, 11.0f, 11.0f);
            g.setColour (light);
            g.fillEllipse (p.x - 2.1f, p.y - 2.1f, 4.2f, 4.2f);
        }
        else if (a.kind == Anchor::Kind::line)
        {
            // Under its own line: the same.
            const float y = a.centre.y + 6.0f, x0 = a.centre.x, w = a.radius;
            g.setColour (light.withAlpha (0.55f));
            for (float px = 0.0f; px <= w; px += 3.0f)
            {
                const float u = px / std::max (1.0f, w);
                if (u >= a.low - 0.012f && u <= a.high + 0.012f)
                    g.fillRect (x0 + px - 0.6f, y - 0.6f, 1.2f, 1.2f);
            }
            const auto p = routeMarkAt (a, a.now);
            g.setColour (light);
            g.fillEllipse (p.x - 1.9f, p.y - 1.9f, 3.8f, 3.8f);
        }
        else if (a.kind == Anchor::Kind::fader)
        {
            // Beside its travel, down it: the same (2026-11-21: the A / B mix wore a mark that stood still).
            const float x = a.centre.x - 13.0f, y0 = a.centre.y, h = a.radius;
            g.setColour (light.withAlpha (0.55f));
            for (float py = 0.0f; py <= h + 0.01f; py += 3.0f)
            {
                const float u = py / std::max (1.0f, h);
                if (u >= a.low - 0.012f && u <= a.high + 0.012f)
                    g.fillRect (x - 0.6f, y0 + py - 0.6f, 1.2f, 1.2f);
            }
            const auto p = routeMarkAt (a, a.now);
            g.setGradientFill (juce::ColourGradient (light.withAlpha (0.35f), p.x, p.y, light.withAlpha (0.0f), p.x + 5.5f, p.y, true));
            g.fillEllipse (p.x - 5.5f, p.y - 5.5f, 11.0f, 11.0f);
            g.setColour (light);
            g.fillEllipse (p.x - 2.1f, p.y - 2.1f, 4.2f, 4.2f);
        }
        else
        {
            // (a widget of SPACE's or FX's that is neither a knob nor a bar: a lit mark)
            const auto p = routeMarkAt (a, a.now);
            g.setGradientFill (juce::ColourGradient (light.withAlpha (0.35f), p.x, p.y, light.withAlpha (0.0f), p.x + 5.5f, p.y, true));
            g.fillEllipse (p.x - 5.5f, p.y - 5.5f, 11.0f, 11.0f);
            g.setColour (light);
            g.fillEllipse (p.x - 2.1f, p.y - 2.1f, 4.2f, 4.2f);
        }
    }
}

// (2026-11-28, docs/art/mod_drunk_polarity.html) A moved control's range, its two ends dragged where
// they are drawn: the one route on it (the source being routed's, while one is), a knob, a line or
// the A / B fader. Kept where it is while one is dragged.
void GssAudioProcessorEditor::Content::placeGrips (const std::vector<GssAudioProcessor::Route>& now)
{
    if (std::any_of (grips.begin(), grips.end(), [] (const auto& g) { return g->held(); }))
    {
        for (auto& g : grips)
            if (g->held())
                for (const auto& r : now)
                    if (r.slot == g->slot && (std::abs (r.offset - g->offset) > 1.0e-5f || std::abs (r.depth - g->depth) > 1.0e-5f))
                    {
                        g->offset = r.offset;
                        g->depth = r.depth;
                        g->repaint();
                    }
        return;
    }
    std::size_t used = 0;
    bool raised = false;
    for (const auto& a : anchors)
    {
        if (simple || ! gripsShown || a.kind == Anchor::Kind::other || ! a.moved)
            continue;
        const GssAudioProcessor::Route* route = nullptr;
        int count = 0;
        for (const auto& r : now)
            if (r.target == a.target && r.on && r.adds() && ! (gssmod::isMacroTarget (a.target) && gssmod::isMacroSource (r.source)))
            {
                ++count;
                if (arming <= 0 || r.source == arming)
                    route = &r;
            }
        if (route == nullptr || (arming <= 0 && count != 1))
            continue;
        if (used == grips.size())
        {
            auto g = std::make_unique<RangeGrip>();
            g->onChange = [this] (int slot, float offset, float depth) { processor.setRouteRange (slot, offset, depth); };
            overlay.addChildComponent (*g);
            grips.push_back (std::move (g));
        }
        auto& g = *grips[used++];
        const auto box = a.box.expanded (20);
        const auto kind = a.kind == Anchor::Kind::knob ? RangeGrip::Kind::knob : a.kind == Anchor::Kind::line ? RangeGrip::Kind::line : RangeGrip::Kind::fader;
        const auto centre = a.centre - box.getPosition().toFloat();
        if (g.getBounds() != box || g.kind != kind || g.slot != route->slot || g.source != route->source || std::abs (g.offset - route->offset) > 1.0e-5f
            || std::abs (g.depth - route->depth) > 1.0e-5f || std::abs (g.base - a.base) > 1.0e-4f || g.centre != centre || g.radius != a.radius)
        {
            g.setBounds (box);
            g.kind = kind;
            g.centre = centre;
            g.radius = a.radius;
            g.base = a.base;
            g.slot = route->slot;
            g.source = route->source;
            g.offset = route->offset;
            g.depth = route->depth;
            g.repaint();
        }
        if (! g.isVisible())
        {
            g.setVisible (true);
            g.toFront (false);
            raised = true;
        }
    }
    for (std::size_t i = used; i < grips.size(); ++i)
        grips[i]->hide();
    if (raised && tray.isVisible())
        tray.toFront (false);
}

void GssAudioProcessorEditor::Content::layoutRoutes()
{
    if (mcoreSec == nullptr || sourceUi[0].plus.getParentComponent() == nullptr)
        return;
    overlay.setBounds (getLocalBounds());
    overlay.toFront (false);
    const auto strip = [] (SourceUi& s, int x, int y, int room) {
        // (its routes' small knobs in a row; those that have no room: how many more)
        const int step = RouteKnob::side + 1, fit = std::max (0, std::min (static_cast<int> (s.knobs.size()), room / step));
        const int show = std::min (s.count, s.count > fit ? std::max (0, fit - 1) : fit);
        for (int i = 0; i < static_cast<int> (s.knobs.size()); ++i)
        {
            auto& k = s.knobs[static_cast<std::size_t> (i)];
            k.setVisible (i < show);
            k.setTopLeftPosition (x + i * step, y);
        }
        s.shown = show;
        s.more.setVisible (s.count > show);
        s.more.setText ("+" + juce::String (s.count - show), juce::dontSendNotification);
        s.more.setBounds (x + show * step + 2, y, 26, RouteKnob::side);
        return x + show * step + (s.count > show ? 28 : 0);
    };
    // The LFOs: the key after the shape, the small knobs under Drunk. The envelopes: beside the name, under it.
    for (int k = 0; k < gssmod::numLfos; ++k)
    {
        auto& s = sourceUi[static_cast<std::size_t> (k)];
        const int x = 24 + k * 182;
        s.plus.setBounds (x + 148, 31, 22, 22);
        strip (s, x + 68, 136, 106);
    }
    for (int k = 0; k < gssmod::numEnvelopes; ++k)
    {
        auto& s = sourceUi[static_cast<std::size_t> (gssmod::numLfos + k)];
        const int y = 58 + 62 * k;
        s.plus.setBounds (826, y - 11, 22, 22);
        strip (s, 784, y + 14, 64);
    }
    // What is played: in the routes' header, from its right end.
    int right = 1176;
    for (int i = static_cast<int> (sourceUi.size()) - 1; i >= firstPlayed; --i)
    {
        auto& s = sourceUi[static_cast<std::size_t> (i)];
        const int knobs = s.count > 1 ? 2 * (RouteKnob::side + 1) + 8 : s.count == 1 ? RouteKnob::side + 1 : 0;
        const int nameW = textWidth (s.name.getText()) + 2;
        const int x = right - knobs - 22 - 4 - nameW;
        s.name.setBounds (x, 0, nameW, 20);
        s.plus.setBounds (x + nameW + 4, -1, 22, 22);
        strip (s, x + nameW + 4 + 24, 0, knobs);
        right = x - 16;
    }
    routesCount.setBounds (linksMacro.getRight() + 14, 0, textWidth ("16 / 16") + 4, 20);
    matrixSec->heads.front().hairFrom = static_cast<float> (routesCount.getRight() + 12);
    matrixSec->heads.front().end = static_cast<float> (right);
    matrixSec->repaint();
}

void GssAudioProcessorEditor::Content::refreshRoutes()
{
    if (mcoreSec == nullptr || sourceUi[0].plus.getParentComponent() == nullptr)
        return;
    const auto now = processor.routes();
    const int names = processor.macroLinksVersion();
    const bool open = folds[5].open && ! simple;
    bool changed = now.size() != routesSeen.size() || names != routeNamesSeen || open != playedShown;
    for (std::size_t i = 0; i < now.size() && ! changed; ++i)
        changed = now[i].slot != routesSeen[i].slot || now[i].source != routesSeen[i].source || now[i].target != routesSeen[i].target
                  || std::abs (now[i].depth - routesSeen[i].depth) > 1.0e-4f || std::abs (now[i].offset - routesSeen[i].offset) > 1.0e-4f
                  || now[i].on != routesSeen[i].on;
    if (changed)
    {
        routesSeen = now;
        routeNamesSeen = names;
        playedShown = open;
        // The list's rows; each source's small knobs; how many of the sixteen.
        for (const auto& r : now)
        {
            const auto i = static_cast<std::size_t> (r.slot);
            routeOnKey[i].setToggleState (r.on, juce::dontSendNotification);
            routeSource[i].setText (gssmod::sourceNames[r.source], juce::dontSendNotification);
            routeSource[i].setColour (juce::Label::textColourId, r.on ? gssui::colours::text.get() : gssui::colours::ash.get());
            routeTarget[i].setText (targetSaid (r.target), juce::dontSendNotification);
            routeTarget[i].setColour (juce::Label::textColourId, r.on ? gssui::colours::dim.get() : gssui::colours::ash.get());
            slotUi[i].depth.slider.setAlpha (r.on ? 1.0f : 0.4f);
        }
        for (auto& s : sourceUi)
        {
            int count = 0;
            for (const auto& r : now)
                if (r.source == s.source)
                {
                    if (count < static_cast<int> (s.knobs.size()))
                    {
                        auto& k = s.knobs[static_cast<std::size_t> (count)];
                        k.set (r.source, r.target, r.slot, r.depth, r.on);
                        k.setTooltip (juce::String (gssmod::sourceNames[r.source]) + " " + arrow + " " + targetSaid (r.target) + "   " + routeRangeText (r.source, r.offset, r.depth)
                                      + (r.on ? "" : "   (off)") + ". Drag: how far. Double click: gone");
                    }
                    ++count;
                }
            s.count = count;
            const bool played = &s >= &sourceUi[firstPlayed];
            s.plus.setVisible (! played || open);
            s.name.setVisible (played && open);
            if (played && ! open)
                s.count = 0;
        }
        routesCount.setText (juce::String (static_cast<int> (now.size())) + " / " + juce::String (gssmod::numSlots), juce::dontSendNotification);
        routesCount.setVisible (open);
        routesHint.setVisible (now.empty() && ! linksView);
        layoutRoutes();
        if (tray.isVisible())
            showTray (tray.target, trayId, trayBy, tray.pinned);
    }

    // The macros something moves: where each stands now, said by its knobs.
    for (int m = 0; m < gssmod::numMacros; ++m)
    {
        const auto i = static_cast<std::size_t> (m);
        const bool moved = std::any_of (now.begin(), now.end(), [m] (const GssAudioProcessor::Route& r) {
            return r.target == gssmod::macroTarget1 + m && r.on && r.adds() && ! gssmod::isMacroSource (r.source);
        });
        const int stands = juce::roundToInt (processor.macroNow (m) * 100.0f);
        if (moved != macroMoved[i] || (moved && stands != macroNowShown[i]))
        {
            macroMoved[i] = moved;
            macroNowShown[i] = stands;
            macros[i].slider.updateText();
        }
    }

    // (2026-11-28) Each row's range, and where its route has its control now.
    for (const auto& r : now)
        slotUi[static_cast<std::size_t> (r.slot)].range.set (r.source, r.offset, r.depth, processor.routeNowAdds (r.slot), r.on);

    // The controls shown that a route can move (looked for again a few times a second, and at once
    // when a source is taken up or put down); what each wears.
    if (anchorTick++ % 6 == 0 || anchorsStale)
    {
        // (a fold opening, a page fading in: every tick it moves, so the marks keep up with the
        // controls; the macro under the mouse's frames too)
        if (anchorsStale && hoveredMacro >= 0)
            overlay.repaint();
        anchorsStale = false;
        scanAnchors();
    }
    for (auto& a : anchors)
    {
        float low = 0.0f, high = 0.0f;
        bool moved = false;
        for (const auto& r : now)
            if (r.target == a.target && r.on && r.adds() && ! (gssmod::isMacroTarget (a.target) && gssmod::isMacroSource (r.source)))
            {
                moved = true;
                const auto e = gssmod::routeEnds (r.source, r.offset, r.depth);  // (2026-11-28: its two ends, as dragged)
                low += std::min (e.atLowest, e.atHighest);
                high += std::max (e.atLowest, e.atHighest);
            }
        float base = 0.0f, stands = 0.0f;
        if (moved)
        {
            if (gssmod::isMacroTarget (a.target))
            {
                const int m = a.target - gssmod::macroTarget1;
                if (auto* macro = processor.getState().getParameter (a.id))
                    base = macro->getValue();
                stands = processor.macroNow (m);
            }
            else if (auto* parameter = processor.getState().getParameter (a.id))
            {
                base = parameter->convertTo0to1 (processor.valueHeard (a.id));
                stands = std::clamp (base + processor.targetOffset (a.target), 0.0f, 1.0f);
            }
            low = std::clamp (base + low, 0.0f, 1.0f);
            high = std::clamp (base + high, 0.0f, 1.0f);
        }
        a.base = base;
        if (moved != a.moved || (moved && (std::abs (low - a.low) > 0.002f || std::abs (high - a.high) > 0.002f || std::abs (stands - a.now) > 0.002f)))
        {
            a.moved = moved;
            a.low = low;
            a.high = high;
            a.now = stands;
            overlay.repaint (a.box.expanded (14));
        }
    }

    placeGrips (now);

    // A source being routed: its small knob by every one of them.
    const std::size_t wanted = arming > 0 ? anchors.size() : 0;
    while (armKnobs.size() < wanted)
    {
        auto k = std::make_unique<RouteKnob>();
        k->onTurn = [this] (RouteKnob& knob, float depth) { routeTurned (knob.source, knob.target, depth); };
        k->onRelease = [this] (RouteKnob& knob) { routeReleased (knob.source, knob.target); };
        k->onRemove = [this] (RouteKnob& knob) { routeRemoved (knob.source, knob.target); };
        overlay.addChildComponent (*k);
        armKnobs.push_back (std::move (k));
    }
    // (one being turned keeps its place among them: the controls do not come and go under the hand)
    const bool turning = std::any_of (armKnobs.begin(), armKnobs.end(), [] (const auto& k) { return k->turning(); });
    if (! turning)
        for (std::size_t i = 0; i < armKnobs.size(); ++i)
        {
            auto& k = *armKnobs[i];
            const bool used = i < wanted && GssAudioProcessor::canRoute (arming, anchors[i].target);
            if (used)
            {
                const auto& a = anchors[i];
                int slot = -1;
                float depth = 0.0f;
                bool on = true;
                for (const auto& r : now)
                    if (r.source == arming && r.target == a.target)
                    {
                        slot = r.slot;
                        depth = r.depth;
                        on = r.on;
                    }
                k.set (arming, a.target, slot, depth, on);
                k.setTopLeftPosition (smallKnobPlace (a));
                k.setTooltip (juce::String (gssmod::sourceNames[arming]) + " " + arrow + " " + targetSaid (a.target)
                              + (slot >= 0 ? "   " + routeDepthText (depth) + ". Drag: how far. Double click: gone" : juce::String (": drag up to add, down to take away")));
            }
            k.setVisible (used);
        }
    else
        for (auto& k : armKnobs)
            if (k->turning())
                for (const auto& r : now)
                    if (r.source == k->source && r.target == k->target)
                        k->set (r.source, r.target, r.slot, r.depth, r.on);

    // The band while a source is routed.
    if (bannerNote.startsWith ("All sixteen") && static_cast<int> (now.size()) < gssmod::numSlots)
        bannerNote.clear();
    if (arming > 0)
    {
        const juce::String said = "Routing   " + juce::String (gssmod::sourceNames[arming]);
        const juce::String count = juce::String (static_cast<int> (now.size())) + " / " + juce::String (gssmod::numSlots);
        const juce::String hint = bannerNote.isNotEmpty() ? bannerNote : juce::String ("Drag the small knob beside a control: up adds, down takes away");
        if (banner.said != said || banner.count != count || banner.hint != hint)
        {
            banner.said = said;
            banner.count = count;
            banner.hint = hint;
            banner.repaint();
        }
    }

    // The tray: over a moved control while the mouse rests on it (on the screen only), until it has
    // left both; one asked for stays until a press elsewhere.
    if (simple || ! isShowing() || arming > 0)
    {
        if (tray.isVisible() && ! tray.pinned)
            hideTray();
        return;
    }
    if (tray.pinned || juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
        return;
    // (2026-11-28: on a range's handles: no tray over them)
    if (std::any_of (grips.begin(), grips.end(), [] (const auto& g) { return g->isVisible() && (g->over() || g->held()); }))
    {
        hoverTarget = -1;
        if (tray.isVisible())
            hideTray();
        return;
    }
    const auto mouse = getMouseXYRelative();
    const double time = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const Anchor* over = nullptr;
    if (getLocalBounds().contains (mouse))
        for (const auto& a : anchors)
            if (a.moved && a.box.expanded (5).contains (mouse))
                over = &a;
    if (tray.isVisible() && (tray.getBounds().expanded (5).contains (mouse) || (over != nullptr && over->target == tray.target)))
    {
        hoverLeft = time;
        return;
    }
    if (over != nullptr)
    {
        if (hoverTarget != over->target)
        {
            hoverTarget = over->target;
            hoverSince = time;
        }
        else if (time - hoverSince > 0.35)
        {
            showTray (over->target, over->id, over->box, false);
            hoverLeft = time;
        }
        return;
    }
    hoverTarget = -1;
    if (tray.isVisible() && time - hoverLeft > 0.3)
        hideTray();
}
