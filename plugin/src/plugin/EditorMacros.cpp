// GssAudioProcessorEditor::Content: the macros' links in the interface (2026-11-14, docs/art/macro_link.html;
// UI_PLAN decisions 9 and 14). On MOD each macro has its name (clicked: changed), a Link key and its count of
// links. Linking: a lit band in the top bar and a line round the window; any control a macro can hold, turned,
// is held from the lowest to the highest place it was turned to (its own, turned again: its range set anew).
// A control held is not turned by hand: it is drawn as held and moves with its macro. The routes' section shows
// the routes or the chosen macro's links (their two ends exchanged, let go).

#include "plugin/EditorContent.h"

void GssAudioProcessorEditor::Content::buildMacros()
{
    auto& state = processor.getState();
    linking.began = [this] (const juce::String& id) { gestureBegan (id); };
    linking.moved = [this] (const juce::String& id, float place) { gestureMoved (id, place); };
    linking.ended = [this] (const juce::String& id) { gestureEnded (id); };
    spaceControls->linking = &linking;
    fxControls->linking = &linking;
    for (int k = 0; k < gssmod::numMacros; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        const juce::String number (k + 1);
        // Its name: the macro's own, clicked to change it.
        auto& name = macros[i].label;
        name.setComponentID ("macroName" + number);
        name.setText (processor.macroName (k), juce::dontSendNotification);
        name.setInterceptsMouseClicks (true, true);
        name.setEditable (true, false, false);
        name.setTooltip ("Click to name this macro");
        name.onTextChange = [this, k] {
            processor.setMacroName (k, macros[static_cast<std::size_t> (k)].label.getText());
            macros[static_cast<std::size_t> (k)].label.setText (processor.macroName (k), juce::dontSendNotification);
        };
        auto& key = macroLink[i];
        key.setButtonText ("Link");
        key.setComponentID ("macroLink" + number);
        key.setTooltip ("Link controls to this macro: press, then turn any control between the two places the macro should move it");
        key.onClick = [this, k] { setLinking (linking.macro == k ? -1 : k); };
        macroBar.addAndMakeVisible (key);
        auto& count = macroCount[i];
        count.getProperties().set ("gssText", true);
        count.setComponentID ("macroCount" + number);
        count.setTooltip ("What it holds: pressed, a list, each to let go");
        count.onClick = [this, k] { showMacroLinks (k); };
        macroBar.addAndMakeVisible (count);
    }
    // The macros' presets (names, links and where they stand, kept as files).
    macroPresets.setComponentID ("macroPresets");
    macroPresets.setTooltip ("The macros' presets: their names, what they hold and where they stand, kept as files");
    macroPresets.onClick = [this] { showPresets (PresetPanel::macros); };
    macroBar.addAndMakeVisible (macroPresets);  // (2026-11-25: under MACROS in the bar)
    spaceControls->onSavedMenu = [this] (bool fxPage, juce::Component&) { showPresets (fxPage ? PresetPanel::fx : PresetPanel::space); };
    fxControls->onSavedMenu = spaceControls->onSavedMenu;
    // The band of the linking, over the top bar's middle.
    banner.setComponentID ("linkBanner");
    banner.done.onClick = [this] {
        if (arming > 0)
            setArming (0);
        else
            setLinking (-1);
    };
    addChildComponent (banner);
    // The routes' section: the routes, or the chosen macro's links.
    for (auto* b : { &showRoutes, &showLinks })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (7);
        matrixSec->addAndMakeVisible (*b);
    }
    showRoutes.setToggleState (true, juce::dontSendNotification);
    showRoutes.onClick = [this] {
        if (showRoutes.getToggleState() && linksView)
        {
            linksView = false;
            linksSeen = -1;
        }
    };
    showLinks.onClick = [this] {
        if (showLinks.getToggleState() && ! linksView)
        {
            linksView = true;
            linksSeen = -1;
        }
    };
    // (2026-11-30, the user: only the last linked macro's links could be seen) Whose links: a box of
    // the eight (each with how many it holds), chosen without linking; Link on a macro chooses it too.
    linksMacro.setComponentID ("linksMacro");
    linksMacro.setTooltip ("Whose links are listed: any macro, without linking it");
    linksMacro.onChange = [this] {
        const int m = linksMacro.getSelectedItemIndex();
        if (m < 0 || (m == macroChosen && linksView))
            return;
        macroChosen = m;
        linksView = true;
        showLinks.setToggleState (true, juce::dontSendNotification);
        linksSeen = -1;
    };
    matrixSec->addAndMakeVisible (linksMacro);
    for (std::size_t i = 0; i < linkRows.size(); ++i)
    {
        auto& r = linkRows[i];
        const juce::String number (static_cast<int> (i) + 1);
        caption (r.where, {}, juce::Justification::centredLeft);
        r.where.setColour (juce::Label::textColourId, gssui::colours::text);
        caption (r.from, {}, juce::Justification::centredRight);
        caption (r.to, {}, juce::Justification::centredLeft);
        r.swap.setButtonText (juce::String (juce::CharPointer_UTF8 ("\xe2\x87\x84")));
        r.swap.setTooltip ("Its two ends exchanged: the macro moves it the other way");
        r.swap.setComponentID ("linkSwap" + number);
        r.swap.getProperties().set ("gssText", true);
        r.swap.onClick = [this, i] { processor.swapMacroLink (linkRows[i].id); };
        r.remove.setButtonText (juce::String (juce::CharPointer_UTF8 ("\xc3\x97")));
        r.remove.setTooltip ("Let go: the control is yours again");
        r.remove.setComponentID ("linkRemove" + number);
        r.remove.getProperties().set ("gssText", true);
        r.remove.onClick = [this, i] { processor.unlinkMacro (linkRows[i].id); };
        for (juce::Component* c : std::initializer_list<juce::Component*> { &r.where, &r.from, &r.bar, &r.to, &r.swap, &r.remove })
            matrixSec->body.addChildComponent (*c);
    }
    caption (linksHint, "No links yet: press Link on the macro, then turn the controls it should move", juce::Justification::centredLeft);
    linksHint.setFont (gssui::uiFont (gssui::type::note));
    matrixSec->body.addChildComponent (linksHint);
    // Every slider with a parameter a macro can hold: told to this when it is turned.
    const std::function<void (juce::Component&)> walk = [&] (juce::Component& parent) {
        for (auto* child : parent.getChildren())
        {
            if (dynamic_cast<gssui::SpaceControls*> (child) != nullptr || child == &banner)
                continue;
            if (auto* s = dynamic_cast<juce::Slider*> (child))
            {
                const auto id = s->getComponentID();
                if (id.isNotEmpty() && processor.macroCanHold (id))
                {
                    Linkable l;
                    l.slider = s;
                    l.id = id;
                    l.parameter = state.getParameter (id);
                    l.ownText = s->textFromValueFunction;
                    l.ownTip = s->getTooltip();
                    linkables.push_back (std::move (l));
                    s->addListener (this);
                }
                continue;
            }
            walk (*child);
        }
    };
    walk (*this);
}

void GssAudioProcessorEditor::Content::layoutMacros()
{
    if (matrixSec == nullptr || macroLink[0].getParentComponent() == nullptr)
        return;
    layoutMacroBar();
    showRoutes.setBounds (152, 0, textWidth (showRoutes.getButtonText()) + 10, 20);
    showLinks.setBounds (showRoutes.getRight() + 12, 0, textWidth (showLinks.getButtonText()) + 10, 20);
    linksMacro.setBounds (showLinks.getRight() + 4, 0, 132, 20);
    matrixSec->heads.front().hairFrom = static_cast<float> (linksMacro.getRight() + 14);
    matrixSec->repaint();
    for (auto& r : linkRows)
        for (juce::Component* c : std::initializer_list<juce::Component*> { &r.where, &r.from, &r.bar, &r.to, &r.swap, &r.remove })
            c->setVisible (false);
    linksHint.setVisible (false);
    if (! linksView)
        return;
    // (the routes give their place to the links)
    for (int k = 0; k < gssmod::numSlots; ++k)
        for (auto* c : routeRowParts (k))
            c->setVisible (false);
    routesHint.setVisible (false);
    const auto links = processor.macroLinksOf (macroChosen);
    if (links.empty())
    {
        linksHint.setBounds (24, 36, 1100, 20);
        linksHint.setVisible (true);
        return;
    }
    const auto grid = gsslayout::routesLayout (routesShownCount());
    constexpr int between = 16;
    const int columnW = (1152 - (grid.columns - 1) * between) / grid.columns;
    const int valueW = 70, keyW = 22, whereW = std::min (190, columnW / 3), barW = std::max (40, columnW - whereW - 2 * valueW - 2 * keyW - 5 * 6);
    for (std::size_t i = 0; i < linkRows.size() && i < links.size(); ++i)
    {
        auto& r = linkRows[i];
        const int x0 = 24 + (static_cast<int> (i) / grid.rows) * (columnW + between), y = 36 + (static_cast<int> (i) % grid.rows) * 28;
        int x = x0;
        const auto next = [&] (juce::Component& c, int w) {
            c.setBounds (x, y, w, 20);
            c.setVisible (true);
            x += w + 6;
        };
        next (r.where, whereW);
        next (r.from, valueW);
        next (r.bar, barW);
        next (r.to, valueW);
        next (r.swap, keyW);
        next (r.remove, keyW);
    }
}

void GssAudioProcessorEditor::Content::setLinking (int macro)
{
    gestureDropped();
    if (macro >= 0 && arming > 0)
        setArming (0);  // (one band: a source being routed gives way)
    linking.macro = std::clamp (macro, -1, gssmod::numMacros - 1);
    const bool on = linking.macro >= 0;
    bannerNote.clear();
    if (on)
    {
        macroChosen = linking.macro;
        linksView = true;
        banner.tryAttachment.reset();
        banner.tryAttachment = std::make_unique<Apvts::SliderAttachment> (processor.getState(), "macro" + juce::String (linking.macro + 1), banner.tryIt);
    }
    for (int k = 0; k < gssmod::numMacros; ++k)
    {
        auto& linkKey = macroLink[static_cast<std::size_t> (k)];
        linkKey.setButtonText (k == linking.macro ? "Done" : "Link");
        linkKey.getProperties().set ("gssLit", k == linking.macro);  // (2026-11-30: the one being linked, lit)
        linkKey.repaint();
    }
    showBand();
    linksSeen = -1;
    homesSeen = -1;  // (the Try fader's attachment made anew: its double click sent home again)
}

void GssAudioProcessorEditor::Content::gestureDropped()
{
    if (gesture.id.isNotEmpty() && gesture.wasMine && linking.macro >= 0)
        processor.linkMacro (linking.macro, gesture.id, gesture.oldFrom, gesture.oldTo);
    gesture = {};
}

void GssAudioProcessorEditor::Content::gestureBegan (const juce::String& id)
{
    gestureDropped();
    if (linking.macro < 0 || ! processor.macroCanHold (id))
        return;
    const int holder = processor.macroHolding (id);
    if (holder >= 0 && holder != linking.macro)
    {
        bannerNote = processor.macroName (holder) + " holds it";
        return;
    }
    gesture.id = id;
    if (holder == linking.macro)
    {
        // (its own, turned again: let go while it is turned, its range set anew at the end)
        for (const auto& l : processor.macroLinksOf (holder))
            if (l.id == id)
            {
                gesture.oldFrom = l.from;
                gesture.oldTo = l.to;
            }
        gesture.wasMine = true;
        processor.suspendMacroLink (id);
    }
}

void GssAudioProcessorEditor::Content::gestureMoved (const juce::String& id, float place)
{
    if (gesture.id.isEmpty() || id != gesture.id)
        return;
    gesture.low = std::min (gesture.low, place);
    gesture.high = std::max (gesture.high, place);
}

void GssAudioProcessorEditor::Content::gestureEnded (const juce::String& id)
{
    if (gesture.id.isEmpty() || id != gesture.id)
        return;
    const auto g = gesture;
    gesture = {};
    if (linking.macro < 0)
        return;
    if (g.high - g.low > 0.005f)
    {
        bannerNote = processor.linkMacro (linking.macro, id, g.low, g.high) ? juce::String() : processor.macroName (linking.macro) + " has its eight";
        if (bannerNote.isNotEmpty() && g.wasMine)
            processor.linkMacro (linking.macro, id, g.oldFrom, g.oldTo);
    }
    else if (g.wasMine)
        processor.linkMacro (linking.macro, id, g.oldFrom, g.oldTo);  // (not turned: as it was)
}

void GssAudioProcessorEditor::Content::linkGesture (const juce::String& id, const std::vector<float>& places)
{
    gestureBegan (id);
    for (const float place : places)
        gestureMoved (id, place);
    gestureEnded (id);
}

void GssAudioProcessorEditor::Content::sliderDragStarted (juce::Slider* s)
{
    if (linking.macro < 0)
        return;
    gestureBegan (s->getComponentID());
    gestureMoved (s->getComponentID(), static_cast<float> (s->valueToProportionOfLength (s->getValue())));
}

void GssAudioProcessorEditor::Content::sliderValueChanged (juce::Slider* s)
{
    if (gesture.id.isNotEmpty() && s->getComponentID() == gesture.id)
        gestureMoved (gesture.id, static_cast<float> (s->valueToProportionOfLength (s->getValue())));
}

void GssAudioProcessorEditor::Content::sliderDragEnded (juce::Slider* s)
{
    gestureEnded (s->getComponentID());
}

void GssAudioProcessorEditor::Content::refreshMacros()
{
    const int version = processor.macroLinksVersion();
    const bool changed = version != linksSeen || linking.macro != linkingSeen;
    // A macro's knobs, double-clicked: home (where the last preset left it), not its default 0.
    // (MOD's or the simple mode's, MAIN's, and the band's Try fader: made anew with each linking.)
    if (const int homes = processor.macroHomesVersion(); homes != homesSeen || linking.macro != linkingSeen)
    {
        homesSeen = homes;
        for (int k = 0; k < gssmod::numMacros; ++k)
            if (const auto* macro = processor.getState().getParameter ("macro" + juce::String (k + 1)))
            {
                const double home = macro->convertFrom0to1 (processor.macroHome (k));
                macros[static_cast<std::size_t> (k)].slider.setDoubleClickReturnValue (true, home);
                mainMacros[static_cast<std::size_t> (k)].slider.setDoubleClickReturnValue (true, home);
                if (k == linking.macro)
                    banner.tryIt.setDoubleClickReturnValue (true, home);
            }
    }
    for (auto& l : linkables)
    {
        if (changed)
        {
            const int m = processor.macroHolding (l.id);
            auto& properties = l.slider->getProperties();
            if (m >= 0)
            {
                for (const auto& link : processor.macroLinksOf (m))
                    if (link.id == l.id)
                    {
                        properties.set ("gssFrom", link.from);
                        properties.set ("gssTo", link.to);
                    }
                properties.set ("gssMacro", m + 1);
                l.slider->setTooltip (processor.macroName (m) + " (macro " + juce::String (m + 1) + ") holds this: it moves with the macro. Let it go on MOD to turn it yourself");
                // (a knob: where the macro has it, in its value's place; a line: its macro's number)
                if (l.slider->isRotary())
                    l.slider->textFromValueFunction = [this, id = l.id, parameter = l.parameter] (double) {
                        return parameter->getText (parameter->convertTo0to1 (processor.valueHeard (id)), 32);
                    };
                else
                    l.slider->textFromValueFunction = [m] (double) { return "M" + juce::String (m + 1); };
                l.shownAt = -1.0f;
            }
            else if (l.held >= 0)
            {
                properties.remove ("gssMacro");
                properties.remove ("gssFrom");
                properties.remove ("gssTo");
                properties.remove ("gssHeldAt");
                l.slider->setTooltip (l.ownTip);
                l.slider->textFromValueFunction = l.ownText;
                l.slider->setEnabled (true);
            }
            if (m >= 0 || l.held >= 0)
            {
                l.slider->updateText();
                l.slider->repaint();
            }
            l.held = m;
        }
        if (l.held < 0)
            continue;
        // (held: not turned by hand, but its own macro's while linking it: turned again, its range set anew)
        const bool mine = l.held == linking.macro;
        if (l.slider->isEnabled() != mine)
            l.slider->setEnabled (mine);
        const float at = l.parameter->convertTo0to1 (processor.valueHeard (l.id));
        if (std::abs (at - l.shownAt) > 0.0015f)
        {
            l.shownAt = at;
            l.slider->getProperties().set ("gssHeldAt", at);
            l.slider->updateText();
            l.slider->repaint();
        }
    }
    // (MAIN's macros: each one's value beside it)
    for (std::size_t i = 0; i < mainMacros.size(); ++i)
        if (const auto said = mainMacros[i].slider.getTextFromValue (mainMacros[i].slider.getValue()); said != mainMacroValue[i].getText())
            mainMacroValue[i].setText (said, juce::dontSendNotification);
    // The macros' names (a preset loaded) and counts; the band; the list.
    if (changed)
    {
        for (int k = 0; k < gssmod::numMacros; ++k)
        {
            const auto i = static_cast<std::size_t> (k);
            if (! macros[i].label.isBeingEdited() && macros[i].label.getText() != processor.macroName (k))
                macros[i].label.setText (processor.macroName (k), juce::dontSendNotification);
            macros[i].name = processor.macroName (k);
            mainMacros[i].name = processor.macroName (k);
            if (mainMacros[i].label.getText() != processor.macroName (k))
                mainMacros[i].label.setText (processor.macroName (k), juce::dontSendNotification);
            macroCount[i].setButtonText (juce::String (static_cast<int> (processor.macroLinksOf (k).size())) + " / " + juce::String (gss::MacroLinks::maxPerMacro));
        }
        const auto links = processor.macroLinksOf (macroChosen);
        for (std::size_t i = 0; i < linkRows.size() && i < links.size(); ++i)
        {
            auto& r = linkRows[i];
            auto* parameter = processor.getState().getParameter (links[i].id);
            const auto words = [parameter] (float place) {
                return parameter == nullptr ? juce::String() : parameter->getText (place, 16) + (parameter->getLabel().isNotEmpty() ? " " + parameter->getLabel() : juce::String());
            };
            r.id = links[i].id;
            r.where.setText (parameter != nullptr ? parameter->getName (40) : links[i].id, juce::dontSendNotification);
            r.from.setText (words (links[i].from), juce::dontSendNotification);
            r.to.setText (words (links[i].to), juce::dontSendNotification);
            r.bar.from = links[i].from;
            r.bar.to = links[i].to;
        }
        linksShown = static_cast<int> (links.size());
        {
            // (the box: each macro's name and how many it holds; the chosen one shown)
            juce::StringArray names;
            for (int k = 0; k < gssmod::numMacros; ++k)
                names.add (processor.macroName (k) + "  (" + juce::String (static_cast<int> (processor.macroLinksOf (k).size())) + ")");
            bool same = linksMacro.getNumItems() == names.size();
            for (int k = 0; same && k < names.size(); ++k)
                same = linksMacro.getItemText (k) == names[k];
            if (! same)
            {
                linksMacro.clear (juce::dontSendNotification);
                linksMacro.addItemList (names, 1);
            }
            linksMacro.setSelectedItemIndex (macroChosen, juce::dontSendNotification);
        }
        (linksView ? showLinks : showRoutes).setToggleState (true, juce::dontSendNotification);
        linksSeen = version;
        linkingSeen = linking.macro;
        layoutBodies();
        layoutAll();
    }
    for (std::size_t i = 0; i < linkRows.size() && static_cast<int> (i) < linksShown; ++i)
        if (auto& r = linkRows[i]; r.bar.isVisible())
            if (auto* parameter = processor.getState().getParameter (r.id))
                if (const float at = parameter->convertTo0to1 (processor.valueHeard (r.id)); std::abs (at - r.bar.now) > 0.0015f)
                {
                    r.bar.now = at;
                    r.bar.repaint();
                }
    if (linking.macro >= 0)
    {
        const juce::String said = "Linking   M" + juce::String (linking.macro + 1) + "   " + processor.macroName (linking.macro);
        const juce::String count = juce::String (static_cast<int> (processor.macroLinksOf (linking.macro).size())) + " / " + juce::String (gss::MacroLinks::maxPerMacro);
        const juce::String hint = bannerNote.isNotEmpty() ? bannerNote : juce::String ("Turn any control across the range it should move");
        if (banner.said != said || banner.count != count || banner.hint != hint)
        {
            banner.said = said;
            banner.count = count;
            banner.hint = hint;
            banner.repaint();
        }
    }
}

void GssAudioProcessorEditor::Content::paintOverChildren (juce::Graphics& g)
{
    if (linking.macro < 0 && arming <= 0)
        return;
    // (linking, or routing a source: a line of light round the window)
    g.setColour (gssui::colours::accent);
    g.drawRect (getLocalBounds().toFloat().reduced (0.75f), 1.5f);
}

// ---- (2026-11-25, docs/art/macro_bar.html) The macros' bar under every page (Pro).

void GssAudioProcessorEditor::Content::layoutMacroBar()
{
    if (simple)
    {
        macroBar.setVisible (false);
        return;
    }
    macroBar.setVisible (true);
    macroBar.setBounds (0, juce::roundToInt (gsslayout::macroBarTop), juce::roundToInt (gsslayout::width), juce::roundToInt (gsslayout::macroBarHeight));
    // (over the pages, under the presets' panel and the overlay, whatever was brought forward last)
    if (presetPanel != nullptr && presetPanel->getParentComponent() == this)
        macroBar.toBehind (presetPanel.get());
    macroPresets.setBounds (24, 34, textWidth (macroPresets.getButtonText()) + 26, 18);
    for (int k = 0; k < gssmod::numMacros; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        const int x = MacroBar::cellLeft + MacroBar::cellWidth * k;
        auto& m = macros[i];
        m.slider.getProperties().set ("gssLabelGap", 0);
        m.slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        m.slider.setBounds (x, 10, 40, 40);
        m.label.setJustificationType (juce::Justification::centredLeft);
        m.label.setBounds (x + 42, 9, 88, 16);
        m.label.setVisible (true);
        mainMacroValue[i].setBounds (x + 42, 25, 46, 14);
        macroLink[i].setBounds (x + 92, 25, 38, 16);
        macroCount[i].setBounds (x + 42, 41, 46, 14);
    }
}

void GssAudioProcessorEditor::Content::hoverMacro (int macro)
{
    hoveredMacro = macro;
    overlay.repaint();
}

// The controls the macro under the mouse holds, on the page shown: lit, the rest of the page
// dimmed; each wears "M" and the macro's number.
void GssAudioProcessorEditor::Content::paintHeldBy (juce::Graphics& g)
{
    if (simple || hoveredMacro < 0)
        return;
    juce::StringArray ids;
    for (const auto& link : processor.macroLinksOf (hoveredMacro))
        ids.add (link.id);
    std::vector<juce::Rectangle<int>> boxes;
    const std::function<void (juce::Component&)> walk = [&] (juce::Component& parent) {
        for (auto* child : parent.getChildren())
        {
            if (! child->isVisible() || child->getAlpha() < 0.05f || child == &overlay || child == &macroBar || child == presetPanel.get())
                continue;
            juce::String id;
            juce::Rectangle<float> area;
            if (auto* s = dynamic_cast<juce::Slider*> (child); s != nullptr && ids.contains (s->getComponentID()))
            {
                id = s->getComponentID();
                area = getLocalArea (s, s->getLookAndFeel().getSliderLayout (*s).sliderBounds.toFloat());
                if (s->isRotary())
                {
                    const auto ring = gssui::knobRing (area);
                    area = juce::Rectangle<float> (ring.centre.x - ring.radius - 5.0f, ring.centre.y - ring.radius - 5.0f, 2.0f * ring.radius + 10.0f,
                                                   2.0f * ring.radius + 10.0f);
                }
            }
            else if (auto* knob = dynamic_cast<gssui::KnobWidget*> (child); knob != nullptr && ids.contains (knob->value.id))
            {
                id = knob->value.id;
                area = getLocalArea (child, child->getLocalBounds()).toFloat();
            }
            else if (auto* bar = dynamic_cast<gssui::BarWidget*> (child); bar != nullptr && ids.contains (bar->value.id))
            {
                id = bar->value.id;
                area = getLocalArea (child, child->getLocalBounds()).toFloat();
            }
            if (id.isNotEmpty() && ! area.isEmpty())
                boxes.push_back (area.expanded (3.0f).getSmallestIntegerContainer());
            walk (*child);
        }
    };
    walk (*this);
    // (the page dimmed but for them; the top bar and the bar not)
    const auto page = juce::Rectangle<int> (0, 44, getWidth(), juce::roundToInt (gsslayout::macroBarTop) - 44);
    {
        juce::Graphics::ScopedSaveState keep (g);
        for (const auto& b : boxes)
            g.excludeClipRegion (b);
        g.setColour (gssui::colours::background.withAlpha (0.55f));
        g.fillRect (page);
    }
    const auto tag = "M" + juce::String (hoveredMacro + 1);
    g.setFont (gssui::uiFont (gssui::type::least));
    for (const auto& b : boxes)
    {
        g.setColour (gssui::colours::accent.withAlpha (0.85f));
        g.drawRoundedRectangle (b.toFloat(), 6.0f, 1.0f);
        const auto t = juce::Rectangle<float> (static_cast<float> (b.getRight()) - 22.0f, static_cast<float> (b.getY()) - 7.0f, 22.0f, 13.0f);
        g.fillRoundedRectangle (t, 4.0f);
        g.setColour (gssui::colours::background);
        g.drawText (tag, t, juce::Justification::centred, false);
    }
    // (none here: said in the page's foot)
    if (boxes.empty())
    {
        g.setColour (gssui::colours::hint);
        g.drawText (processor.macroName (hoveredMacro) + (ids.isEmpty() ? juce::String (" holds nothing") : juce::String (" holds nothing on this page")),
                    juce::Rectangle<int> (24, juce::roundToInt (gsslayout::macroBarTop) - 20, 600, 16), juce::Justification::centredLeft, false);
    }
}

// A macro's count pressed: what it holds, each a line that lets it go; all of them at the foot.
void GssAudioProcessorEditor::Content::showMacroLinks (int macro)
{
    macroBar.clearHover();  // (the menu over the bar: nothing lit under it)
    const auto links = processor.macroLinksOf (macro);
    juce::PopupMenu menu;
    menu.addSectionHeader (processor.macroName (macro) + " (macro " + juce::String (macro + 1) + ") holds");
    if (links.empty())
        menu.addItem (-1, "Nothing yet: press Link, then turn a control", false);
    const juce::String arrow (juce::CharPointer_UTF8 (" \xe2\x86\x92 "));
    for (std::size_t i = 0; i < links.size(); ++i)
    {
        auto* p = processor.getState().getParameter (links[i].id);
        const juce::String name = p != nullptr ? p->getName (40) : links[i].id;
        const juce::String range = p != nullptr ? p->getText (links[i].from, 0) + arrow + p->getText (links[i].to, 0) : juce::String();
        menu.addItem (static_cast<int> (i) + 1, juce::String (juce::CharPointer_UTF8 ("\xc3\x97  ")) + name + "   " + range);
    }
    if (links.size() > 1)
    {
        menu.addSeparator();
        menu.addItem (100, "Let go of all of them");
    }
    juce::Component::SafePointer<Content> self (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&macroCount[static_cast<std::size_t> (std::clamp (macro, 0, gssmod::numMacros - 1))]),
                        [self, links, macro] (int chosen) {
                            if (self == nullptr || chosen <= 0)
                                return;
                            for (std::size_t i = 0; i < links.size(); ++i)
                                if ((chosen == 100 || chosen == static_cast<int> (i) + 1) && self->processor.macroHolding (links[i].id) == macro)
                                    self->processor.unlinkMacro (links[i].id);  // (still that macro's: what the menu said)
                        });
}

// A control a macro holds, pressed with the right button: a menu to let it go (or turn its range).
bool GssAudioProcessorEditor::Content::offerLetGo (const juce::MouseEvent& e)
{
    if (simple)
        return false;
    juce::String id;
    for (auto* c = e.eventComponent; c != nullptr && c != this && id.isEmpty(); c = c->getParentComponent())
    {
        if (auto* s = dynamic_cast<juce::Slider*> (c))
            id = s->getComponentID();
        else if (auto* knob = dynamic_cast<gssui::KnobWidget*> (c))
            id = knob->value.id;
        else if (auto* bar = dynamic_cast<gssui::BarWidget*> (c))
            id = bar->value.id;
    }
    if (id.startsWith ("mainMacro"))
        return false;
    const int m = id.isNotEmpty() ? processor.macroHolding (id) : -1;
    if (m < 0)
        return false;
    auto* p = processor.getState().getParameter (id);
    juce::PopupMenu menu;
    menu.addSectionHeader ((p != nullptr ? p->getName (40) : id) + ": held by " + processor.macroName (m) + " (macro " + juce::String (m + 1) + ")");
    menu.addItem (1, "Let go of macro " + juce::String (m + 1));
    menu.addItem (2, "Turn its range the other way");
    juce::Component::SafePointer<Content> self (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> (e.getScreenX(), e.getScreenY(), 1, 1)), [self, id, m] (int chosen) {
        if (self == nullptr || self->processor.macroHolding (id) != m)
            return;  // (let go, or another macro's, meanwhile)
        if (chosen == 1)
            self->processor.unlinkMacro (id);
        else if (chosen == 2)
            self->processor.swapMacroLink (id);
    });
    return true;
}
