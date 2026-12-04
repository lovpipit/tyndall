// GssAudioProcessorEditor::Content: the simple mode (2026-11-14, docs/art/simple_dome.html; UI_PLAN decisions
// 5-7, 12, 15, 22-26). A smaller window (900 x 520): the top bar (the whole preset with its two arrows, the
// key, the output, Simple / Pro, the look); the two tracks as in the full mode (their strips, the A/B fader,
// the gains); three pickers (the SPACE, FX and macro presets, each with its two arrows); the eight macros as
// large knobs on an arc; behind them the room's light, with no frame, fading into the window.
// The same content as the full mode, laid out otherwise: its pages are not shown.

#include "plugin/EditorContent.h"

namespace
{
constexpr int pickerY = 156, pickerW = 200;
constexpr int pickerX[3] { 136, 350, 564 };
const char* const pickerNames[3] { "Space", "FX", "Macros" };
} // namespace

void GssAudioProcessorEditor::Content::buildMode()
{
    // Simple / Pro (both modes' top bar).
    modeSimple.setComponentID ("modeSimple");
    modePro.setComponentID ("modePro");
    for (auto* b : { &modeSimple, &modePro })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (9);
        b->setTooltip ("Simple: eight knobs and the presets. Pro: every control");
        addAndMakeVisible (*b);
    }
    (simple ? modeSimple : modePro).setToggleState (true, juce::dontSendNotification);
    modeSimple.onClick = [this] {
        if (modeSimple.getToggleState() && ! simple && onModeSwitch)
            onModeSwitch (true);
    };
    modePro.onClick = [this] {
        if (modePro.getToggleState() && simple && onModeSwitch)
            onModeSwitch (false);
    };
    if (! simple)
        return;
    // The whole preset: its name between two arrows (the Presets key beside it: its menu).
    const juce::String left (juce::CharPointer_UTF8 ("\xe2\x80\xb9")), right (juce::CharPointer_UTF8 ("\xe2\x80\xba"));
    presetPrev.setButtonText (left);
    presetNext.setButtonText (right);
    presetPrev.setComponentID ("presetPrev");
    presetNext.setComponentID ("presetNext");
    presetPrev.setTooltip ("The preset before this one");
    presetNext.setTooltip ("The next preset");
    presetPrev.onClick = [this] { stepPreset (-1); };
    presetNext.onClick = [this] { stepPreset (1); };
    caption (presetName, juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x94")), juce::Justification::centred);
    presetName.setColour (juce::Label::textColourId, gssui::colours::text);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &presetPrev, &presetNext, &presetName })
        addAndMakeVisible (*c);
    for (auto* b : { &presetPrev, &presetNext })
        b->getProperties().set ("gssText", true);
    // The three pickers.
    for (int i = 0; i < 3; ++i)
    {
        auto& k = pickers[static_cast<std::size_t> (i)];
        caption (k.caption, pickerNames[i], juce::Justification::centredLeft);
        caption (k.name, juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x94")), juce::Justification::centredLeft);
        k.name.setColour (juce::Label::textColourId, gssui::colours::text);
        k.name.setComponentID (juce::String ("picked") + pickerNames[i]);
        k.name.setInterceptsMouseClicks (true, false);  // (pressed: its presets listed, EditorPresets.cpp)
        k.name.setMouseCursor (juce::MouseCursor::PointingHandCursor);
        k.name.setTooltip ("Its presets, listed: the built-in ones and yours");
        k.prev.setButtonText (left);
        k.next.setButtonText (right);
        k.prev.setComponentID (juce::String ("pickPrev") + pickerNames[i]);
        k.next.setComponentID (juce::String ("pickNext") + pickerNames[i]);
        k.prev.onClick = [this, i] { stepPicker (i, -1); };
        k.next.onClick = [this, i] { stepPicker (i, 1); };
        for (auto* b : { &k.prev, &k.next })
        {
            b->getProperties().set ("gssText", true);
            b->setTooltip (juce::String ("Another ") + (i == 0 ? "place and motion for every layer" : i == 1 ? "set of effects" : "set of macros") + ": yours (saved in Pro) after the built-in ones");
        }
        for (juce::Component* c : std::initializer_list<juce::Component*> { &k.caption, &k.name, &k.prev, &k.next })
            addAndMakeVisible (*c);
    }
    caption (simpleHint, "The knobs hold nothing yet: step the Macros picker for a set (Starter is the first), or link them in Pro", juce::Justification::centred);
    simpleHint.setFont (gssui::uiFont (gssui::type::note));
    simpleHint.setComponentID ("simpleHint");
    addChildComponent (simpleHint);
    // The macros: large, here; their names as they are (changed in Pro).
    for (auto& m : macros)
    {
        addAndMakeVisible (m.slider);
        addAndMakeVisible (m.label);
        m.label.setEditable (false, false, false);
        m.label.setInterceptsMouseClicks (false, false);
        m.label.setColour (juce::Label::textColourId, gssui::colours::text);
    }
    // The room's light behind them: no frame, not handled.
    spaceView.setBare (true);
    spaceView.setInterceptsMouseClicks (false, false);
    spaceView.toBack();
    // A new sound (no project or preset ever loaded into it), no macro holding anything yet: the starter
    // set by itself (each holds one control where it is now: nothing heard changes). Else it is asked for.
    processor.applyStarterMacros();
}

void GssAudioProcessorEditor::Content::layoutSimple()
{
    for (auto& pg : pages)
        pg.setVisible (false);
    for (auto& tab : pageTabs)
        tab.setVisible (false);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &load, &limiter.button, &targetCaption, &sample, &sampleB, &relocate, &sampleCaption, &sampleKey.box, &alignCaption,
                                                                        &align.box, &sampleCaptionB, &sampleKeyB.box, &alignCaptionB, &alignB.box, &clearB, &loadB })
        c->setVisible (false);
    // The top bar: the preset between its arrows and its menu's key; the key; the output; the mode; the look.
    int x = load.getX();
    const auto next = [&x] (juce::Component& c, int w, int h, int gap) {
        c.setBounds (x, 28 - h / 2, w, h);
        x += w + gap;
    };
    next (presetSlot, 200, 28, 6);  // (2026-11-18: the preset's slot, as in the full mode; 2026-11-30: its two keys)
    next (newKey, 26, 24, 4);
    next (libraryKey, 26, 24, 12);
    gearKey.setVisible (false);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &presetPrev, &presetNext, &presetName })
        c->setVisible (false);
    next (key.box, 46, 20, 6);
    next (mode.box, 82, 20, 12);
    next (outCaption, textWidth (outCaption.getText()) + 2, 20, 4);
    next (outGain.slider, 112, 20, 0);
    themeSwitch.setBounds (900 - 16 - 28, 14, 28, 28);
    modePro.setBounds (themeSwitch.getX() - 6 - (textWidth ("Pro") + 10), 14, textWidth ("Pro") + 10, 28);
    modeSimple.setBounds (modePro.getX() - 6 - (textWidth ("Simple") + 10), 14, textWidth ("Simple") + 10, 28);
    // The tracks.
    mixFader->setBounds (16, 56, 46, 88);
    stripA.setBounds (70, 56, 618, 41);
    stripB.setBounds (70, 103, 618, 41);
    layoutPresets();
    gainACaption.setBounds (698, 66, 34, 20);
    gainA.slider.setBounds (734, 66, 112, 20);
    gainBCaption.setBounds (698, 113, 34, 20);
    gainB.slider.setBounds (734, 113, 112, 20);
    match.button.setBounds (850, 90, 46, 20);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &stripA, &stripB, mixFader.get(), &match.button, &gainACaption, &gainA.slider, &gainBCaption, &gainB.slider })
    {
        c->setAlpha (1.0f);
        c->setVisible (true);
    }
    // The pickers.
    for (int i = 0; i < 3; ++i)
    {
        auto& k = pickers[static_cast<std::size_t> (i)];
        const int px = pickerX[i];
        k.caption.setBounds (px, pickerY, 50, 22);
        k.name.setBounds (px + 52, pickerY, pickerW - 52 - 44, 22);
        k.prev.setBounds (px + pickerW - 42, pickerY, 20, 22);
        k.next.setBounds (px + pickerW - 20, pickerY, 20, 22);
    }
    // The macros on their arc; the room's light behind everything under the tracks.
    for (int i = 0; i < gssmod::numMacros; ++i)
    {
        const float u = (static_cast<float> (i) - 3.5f) / 3.5f;
        macros[static_cast<std::size_t> (i)].placeRing (102.0f + 99.4f * static_cast<float> (i), 428.0f - 58.0f * u * u, 28.0f, Knob::lineHeight, 98);
    }
    simpleHint.setBounds (136, 186, 628, 18);
    spaceView.setBounds (0, 150, 900, 370);
    spaceView.setVisible (true);
    spaceView.setAlpha (1.0f);
    spaceShown = true;
    spectrumOn = false;
    mainShown = 0.0f;
}

void GssAudioProcessorEditor::Content::refreshSimple()
{
    bool holding = false;
    for (int k = 0; k < gssmod::numMacros && ! holding; ++k)
        holding = ! processor.macroLinksOf (k).empty();
    simpleHint.setVisible (! holding);
    // (the macros' names: a preset loaded, a set picked)
    for (int k = 0; k < gssmod::numMacros; ++k)
        if (auto& label = macros[static_cast<std::size_t> (k)].label; label.getText() != processor.macroName (k))
            label.setText (processor.macroName (k), juce::dontSendNotification);
}

juce::StringArray GssAudioProcessorEditor::Content::pickerList (int which) const
{
    using Part = GssAudioProcessor::Part;
    juce::StringArray names;
    if (which == 0)
        for (int i = 0; i < gss::numSpaceScenes; ++i)
            names.add (gss::spaceScene (i, gss::InstrumentSettings::maxLayers).name);
    else if (which == 1)
        for (int i = 0; i < gssui::SpaceControls::numSounds(); ++i)
            names.add (gssui::SpaceControls::soundName (i));
    else
    {
        names.add ("Starter");
        names.add ("Layers in and out");  // (2026-11-25)
    }
    for (const auto& file : GssAudioProcessor::partFiles (which == 0 ? Part::space : which == 1 ? Part::fx : Part::macros))
        names.add (file.getFileNameWithoutExtension());
    return names;
}

void GssAudioProcessorEditor::Content::stepPicker (int which, int direction)
{
    using Part = GssAudioProcessor::Part;
    if (which < 0 || which > 2)
        return;
    auto& k = pickers[static_cast<std::size_t> (which)];
    const auto names = pickerList (which);
    if (names.isEmpty())
        return;
    // (from the one picked last, here or in the presets' panel)
    const auto part = which == 0 ? Part::space : which == 1 ? Part::fx : Part::macros;
    if (const int picked = names.indexOf (processor.partPicked (part)); picked >= 0)
        k.at = picked;
    k.at = k.at < 0 ? (direction > 0 ? 0 : names.size() - 1) : (k.at + direction + names.size()) % names.size();
    const int builtIn = which == 0 ? gss::numSpaceScenes : which == 1 ? gssui::SpaceControls::numSounds() : 2;
    juce::String error;
    if (k.at >= builtIn)
    {
        const auto files = GssAudioProcessor::partFiles (part);
        if (k.at - builtIn < files.size() && ! processor.loadPart (part, files[k.at - builtIn], error))
            report (error);
    }
    else if (which == 0)
        controlsOf (false).applyScene (k.at);
    else if (which == 1)
        controlsOf (true).applySoundToAll (k.at);
    else if (k.at == 1)
        processor.applyLayerMacros();
    else
        processor.applyStarterMacros (true);
    if (k.at < builtIn)
        processor.setPartPicked (part, names[k.at]);
    k.name.setText (names[k.at], juce::dontSendNotification);
}

void GssAudioProcessorEditor::Content::stepPreset (int direction)
{
    // (2026-11-23: those the panel lists: its source, its kind and style)
    if (presetPanel != nullptr)
        presetPanel->letGoOfNotes();
    const auto found = presetsListed();
    if (found.isEmpty())
    {
        say (presetSourceNow() == "yours" ? "No presets kept yet" : "No presets here", false);
        return;
    }
    // (from the one this sound came from, if it is still there)
    const auto now = processor.presetNameNow();
    presetAt = -1;
    for (int i = 0; i < found.size(); ++i)
        if (found[i].getFileNameWithoutExtension() == now)
            presetAt = i;
    presetAt = presetAt < 0 ? (direction > 0 ? 0 : found.size() - 1) : (presetAt + direction + found.size()) % found.size();
    juce::String error;
    if (! processor.loadPreset (found[presetAt], error))
        report (error);
}
