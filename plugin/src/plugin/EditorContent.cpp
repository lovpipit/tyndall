// GssAudioProcessorEditor::Content: the content's constructor, its pages (VOICE, MOD), folds, routes, presets and other actions (split from PluginEditor.cpp, 2026-11-09).

#include "plugin/EditorContent.h"

GssAudioProcessorEditor::Content::Content (GssAudioProcessor& p, gssui::LookAndFeel& look, bool simpleMode)
    : simple (simpleMode), lookAndFeel (look), processor (p)
{
    setLookAndFeel (&look);  // before the controls make their value boxes
    auto& state = p.getState();
    const auto accent = gssui::colours::accent;
    load.onClick = [this] {
        showSlot (GssAudioProcessor::slotA);  // (stage 4: the top bar's Load is A's; B's is on its window)
        choose();
    };
    addAndMakeVisible (load);
    themeSwitch.onClick = [this] {
        if (onThemeSwitch)
            onThemeSwitch();
    };
    addAndMakeVisible (themeSwitch);
    // Which sample the view (and Load, a drop, the sample key) is about: A or B.
    for (int s = 0; s < GssAudioProcessor::numSlots; ++s)
    {
        auto& tab = tabs[static_cast<std::size_t> (s)];
        tab.setClickingTogglesState (true);
        tab.setRadioGroupId (1);
        tab.setColour (juce::TextButton::buttonOnColourId, accent.withAlpha (0.55f));
        tab.onClick = [this, s] {
            if (tabs[static_cast<std::size_t> (s)].getToggleState())
                showSlot (s);
        };
        addAndMakeVisible (tab);
    }
    tabs[0].setTooltip ("Sample A: the one that plays");
    tabs[1].setTooltip ("Sample B: mixed in grain by grain (A/B mix), at the same place in it as A");
    tabs[0].setToggleState (true, juce::dontSendNotification);
    clearB.setTooltip ("Sample B out");
    clearB.onClick = [this] {
        for (int s = GssAudioProcessor::slotB; s < GssAudioProcessor::numSlots; s += 2)
            processor.clearSample (s);
    };
    addChildComponent (clearB);
    relocate.onClick = [this] { choose (true); };
    relocate.setTooltip ("The sample's file is missing: find it");
    addChildComponent (relocate);
    status.setFont (gssui::uiFont (12.5f));
    status.setColour (juce::Label::textColourId, gssui::colours::dim);
    addAndMakeVisible (status);
    for (auto* l : { &caption (targetCaption, "Target key"), &caption (sampleCaption, "Sample key"), &caption (alignCaption, "Align") })
        addAndMakeVisible (*l);
    key.attach (*this, state, "keyRoot", "The key everything is snapped into (MIDI keys play its scale steps)");
    mode.attach (*this, state, "keyMode");
    sampleKey.attach (*this, state, "sampleKey", "The sample's own key: detected (if confidently), or set by hand");
    align.attach (*this, state, "align", "How the sample moves into the target key before snapping: onto the relative key that shares its "
                                         "notes, tonic onto tonic, or not at all");
    sampleKeyB.attach (*this, state, "sampleKeyB", "Sample B's own key: detected (if confidently), or set by hand");
    alignB.attach (*this, state, "alignB", "How sample B moves into the target key before snapping");
    sampleKeyB.box.setVisible (false);
    alignB.box.setVisible (false);

    // Layers: Modern / Classic, how many, split again.
    layerMode.attach (*this, state, "layerMode", "Modern: timbre layers, each its own playhead. Classic: the whole sound in bands, "
                                                 "each band's playhead from the curves");
    layersCount.setSliderStyle (juce::Slider::IncDecButtons);
    layersCount.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 34, 26);
    layersCount.setTooltip ("Timbre layers (2..16; more than 8 follow the curves). Analyses again");
    layersAttachment = std::make_unique<Apvts::SliderAttachment> (state, "layers", layersCount);
    addAndMakeVisible (layersCount);
    splitAgain.setTooltip ("Draw the timbre layers anew (another split of the same sound; analyses again)");
    splitAgain.onClick = [this] { processor.splitAgain(); };
    addAndMakeVisible (splitAgain);
    // The curves (Classic, or past eight layers).
    for (int i = 0; i < gss::PlayheadCurves::count; ++i)
    {
        auto& tab = curveTabs[static_cast<std::size_t> (i)];
        tab.setButtonText (GssAudioProcessor::curveNames()[i]);
        tab.setClickingTogglesState (true);
        tab.setRadioGroupId (2);
        tab.setColour (juce::TextButton::buttonOnColourId, accent.withAlpha (0.55f));
        tab.onClick = [this, i] {
            if (curveTabs[static_cast<std::size_t> (i)].getToggleState())
                showCurve (i);
        };
        addChildComponent (tab);
    }
    curveTabs[0].setToggleState (true, juce::dontSendNotification);
    curveView.onPointsChanged = [this] (std::vector<juce::Point<float>> points) { processor.setCurvePoints (curveShown, std::move (points)); };
    addChildComponent (curveView);
    clearPoints.setTooltip ("This curve's points out: back to its tilt and bend");
    clearPoints.onClick = [this] { processor.setCurvePoints (curveShown, {}); };
    addChildComponent (clearPoints);
    caption (curveHint, "Click: a point. Drag: move it. Double-click: remove it. Right-click: all out.", juce::Justification::topLeft);
    curveHint.setFont (gssui::uiFont (gssui::type::note));
    addChildComponent (curveHint);
    showCurve (0);

    // A / B.
    for (auto* l : { &caption (gainACaption, "Gain"), &caption (gainBCaption, "Gain") })
        addAndMakeVisible (*l);
    mixFader = std::make_unique<gssui::MixFader> (*state.getParameter ("mixB"));
    mixFader->setTooltip ("How many of the grains come from B (each layer can push it further below)");
    addAndMakeVisible (*mixFader);
    match.attach (*this, state, "matchLevels", "Match", accent, "B brought to A's loudness (else each as it is)");
    gainA.attach (*this, state, "gainA", accent, 64, "Sample A's level (with Match B to A off)");
    gainB.attach (*this, state, "gainB", accent, 64, "Sample B's level (with Match B to A off)");
    addAndMakeVisible (sample);
    addAndMakeVisible (sampleB);
    for (auto* s : { &stripA, &stripB })
    {
        s->onClip = [this] (int slot, const gss::Clip& clip) { processor.setClip (slot, clip); };
        s->onRemoveClip = [this] (int slot) { processor.clearSample (slot); };
        s->onClick = [this] (int track) { pickTrack (track); };
        addAndMakeVisible (*s);
    }
    stripA.setHint ("A      Drop an audio file here (wav, aiff, flac, mp3), or click to load one");
    stripB.setHint ("B      Drop a second sample here to blend with A, or click to load one");
    sample.setSlot (GssAudioProcessor::slotA, "Drop an audio file here (wav, aiff, flac, mp3), or click an empty track");
    sampleB.setSlot (GssAudioProcessor::slotB, "B      Drop a second sample here to blend with A, or choose B and press Load");
    for (auto* v : { &sample, &sampleB })
    {
        v->onPress = [this] (int slot, float x) { pressWindow (slot, x); };
        v->onClip = [this] (int slot, const gss::Clip& clip) { processor.setClip (slot, clip); };  // (the tracks: moved, stretched, trimmed, reset)
        v->onRemoveClip = [this] (int slot) { processor.clearSample (slot); };
        v->onDrag = [this] (int, float x) { dragWindow (x); };
        v->onRelease = [this] (int) { releaseWindow(); };
    }

    shape.attach (*this, state, "shape", "", accent, 18, "Grain shape: short grains (vertical) to long spectral tiles (horizontal)");
    shape.slider.getProperties().set ("gssKind", "hero");
    for (auto* l : { &vertical, &horizontal })
    {
        l->setFont (gssui::uiFont (gssui::type::least));
        l->setColour (juce::Label::textColourId, gssui::colours::dim);
        addAndMakeVisible (*l);
    }
    vertical.setJustificationType (juce::Justification::centredLeft);
    horizontal.setJustificationType (juce::Justification::centredRight);
    position.attach (*this, state, "position", "Position", accent, 14, "Where in the sample the playheads start (moved while playing: from there)");
    speed.attach (*this, state, "speed", "Speed", accent, 14, "How fast the playheads move through the sample");
    spray.attach (*this, state, "spray", "Spray", accent, 14, "How far around the playhead each grain reads, at random");
    protect.attach (*this, state, "transientProtect", "Protect", accent, 14, "Protect attacks: they keep their place in time (no spray)");
    playheadMode.attach (*this, state, "playheadMode",
                         "Retrigger: each note starts at Position. Global sync: notes join a running timeline. Hold: the playheads stay where "
                         "the note starts");
    runFree.attach (*this, state, "runFree", "Free run", accent, "Global sync: the timeline keeps running between notes");
    loop.attach (*this, state, "loop", "Loop", accent, "A playhead that comes to the timeline's end starts again from its start (off: the note ends there)");
    snapChord.attach (*this, state, "snapToChord", "To chord", accent,
                      "Snap pulls the sample's partials to the notes of the chord sent to the chord input (HARMONY on MAIN: Chord in), not only to the key: "
                      "the sample plays the chord. No chord sent: the key's, as ever");
    onHits.attach (*this, state, "positionHits", "On hits", accent,
                   "Position picks a hit: the playheads start at the beginning of the hit at or before it (either track's), so every note, "
                   "and every jump on the beat, is a whole hit");
    randomOffset.attach (*this, state, "layerRandomOffset", "Offset", accent, 14, "Each note draws the layers' playheads apart by up to this");
    randomSpeed.attach (*this, state, "layerRandomSpeed", "Speed", accent, 14, "Each note draws the layers' speeds apart by up to this (octaves)");
    randomSpray.attach (*this, state, "layerRandomSpray", "Spray", accent, 14, "Each note draws the layers' sprays apart by up to this (octaves)");
    dice.setTooltip ("Set every layer's offset, speed and spray at random");
    dice.onClick = [this] { processor.randomizeLayers (static_cast<std::uint32_t> (juce::Random::getSystemRandom().nextInt())); };
    reset.setTooltip ("Every layer back on the main playhead");
    reset.onClick = [this] { processor.resetLayers(); };
    addAndMakeVisible (dice);
    addAndMakeVisible (reset);
    addAndMakeVisible (caption (randomCaption, "Each note apart", juce::Justification::centredLeft));
    randomCaption.setFont (gssui::uiFont (gssui::type::note, true));

    density.attach (*this, state, "density", "Density", accent, 14, "Grains at once");
    length.attach (*this, state, "grainLength", "Length", accent, 14, "Grain length, against the shape's own");
    snap.attach (*this, state, "snap", "Snap", accent, 14, "How far the pitches move onto the key's notes (follows while playing)");
    velocity.attach (*this, state, "velocityDepth", "Velocity", accent, 14,
                     "How much softer a softly played note is (0: every note as loud; 1: its level the velocity). "
                     "The filter's Velocity follows the keys by itself");
    attack.attach (*this, state, "attack", "Attack", accent);
    decay.attach (*this, state, "decay", "Decay", accent);
    sustain.attach (*this, state, "sustain", "Sustain", accent);
    release.attach (*this, state, "release", "Release", accent);
    gain.attach (*this, state, "outputGain", "Gain", accent);
    limiter.attach (*this, state, "limiter", "Limiter", accent);

    addAndMakeVisible (caption (envelopeCaption, "Envelope", juce::Justification::centred));
    grainEnvelope.attach (*this, state, "grainEnvelope", "Each grain's envelope");
    skew.attach (*this, state, "grainSkew", "Skew", accent, 14, "The envelope's peak earlier (-) or later (+)");
    skewRandom.attach (*this, state, "grainSkewRandom", "Skew rnd", accent, 14, "Each grain's skew at random, by up to this");
    lengthRandom.attach (*this, state, "lengthJitter", "Length rnd", accent, 14, "Each grain's length at random, by up to this");
    volumeRandom.attach (*this, state, "volumeRandom", "Volume rnd", accent, 14, "Each grain's volume at random, by up to this");
    panRandom.attach (*this, state, "panRandom", "Pan rnd", accent, 14, "Each grain's place left / right at random, by up to this");
    reverse.attach (*this, state, "reverseChance", "Reverse", accent, 14, "The chance a grain plays backwards");
    octave.attach (*this, state, "octaveChance", "Octave", accent, 14, "The chance a grain sounds an octave up or down");

    for (int k = 0; k < GssAudioProcessor::layerControls; ++k)
    {
        auto& c = columns[static_cast<std::size_t> (k)];
        const auto colour = gssui::colours::layer (k, layersShown);
        const juce::String id = "layer" + juce::String (k + 1);
        const juce::String layer = "Layer " + juce::String (k + 1);
        c.title.setText (juce::String (k + 1), juce::dontSendNotification);
        c.title.setFont (gssui::uiFont (gssui::type::name));
        c.title.setColour (juce::Label::textColourId, gssui::colours::text);
        c.title.setBorderSize (juce::BorderSize<int> (0));
        c.title.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (c.title);
        // (a cell has no name beside it and no unit: its tip says both)
        c.offset.attachCell (*this, state, id + "Offset", colour, layer + "'s offset, seconds: heard this much later (+) or earlier (-) than the main playhead");
        c.speed.attachCell (*this, state, id + "Speed", colour, layer + "'s speed, times the main playhead's");
        c.spray.attachCell (*this, state, id + "Spray", colour, layer + "'s spray, times the main spray");
        c.volume.attachCell (*this, state, id + "Volume", colour, layer + "'s volume, dB");
        c.mixB.attachCell (*this, state, id + "MixB", colour, layer + "'s A / B, %: added to the main mix (left more A, right more B)");
        c.freeze.attach (*this, state, id + "Freeze", {}, colour, layer + " frozen: its playhead stops where it starts");
        c.freeze.button.getProperties().set ("gssLamp", true);
        c.mute.attach (*this, state, id + "Mute", "M", colour, "Mute " + layer.toLowerCase());
        c.solo.attach (*this, state, id + "Solo", "S", colour, "Solo " + layer.toLowerCase());
    }
    // (every layer's mute and solo, the ones past the columns too: the views show who is silent)
    for (int k = 0; k < GssAudioProcessor::spaceLayers; ++k)
    {
        muteParams[static_cast<std::size_t> (k)] = state.getRawParameterValue ("layer" + juce::String (k + 1) + "Mute");
        soloParams[static_cast<std::size_t> (k)] = state.getRawParameterValue ("layer" + juce::String (k + 1) + "Solo");
    }
    // Everything below the sample view so far is the main page's (the layer columns and the
    // curves come and go with the mode: refresh()).
    std::vector<juce::Component*> managed;
    for (auto& c : columns)
        for (juce::Component* part : std::initializer_list<juce::Component*> { &c.title, &c.offset.slider, &c.speed.slider, &c.spray.slider, &c.volume.slider,
                                                                               &c.freeze.button, &c.mute.button, &c.solo.button, &c.mixB.slider })
            managed.push_back (part);
    {
        static const char* rowNames[] { "Offset", "Speed", "Spray", "Volume", "A / B", "Freeze" };
        for (std::size_t r = 0; r < layerRows.size(); ++r)
        {
            addAndMakeVisible (caption (layerRows[r], rowNames[r], juce::Justification::centredLeft));
            managed.push_back (&layerRows[r]);
        }
    }
    for (juce::Component* part : std::initializer_list<juce::Component*> { &curveView, &clearPoints, &curveHint, &curveTilt.slider,
                                                                           &curveTilt.label, &curveBend.slider, &curveBend.label })
        managed.push_back (part);
    for (auto& tab : curveTabs)
        managed.push_back (&tab);
    const std::vector<juce::Component*> topBar { &modeSimple, &modePro, &banner, &themeSwitch, &load, &relocate, &status, &targetCaption, &key.box, &mode.box, &tabs[0], &tabs[1],
                                                 &sampleCaption, &sampleKey.box, &sampleKeyB.box, &alignCaption, &align.box, &alignB.box,
                                                 &clearB, &layerMode.box, &layersCount, &splitAgain, &sample, &sampleB };
    for (auto* child : getChildren())
        if (std::find (topBar.begin(), topBar.end(), child) == topBar.end() && std::find (managed.begin(), managed.end(), child) == managed.end())
            mainParts.push_back (child);
    buildVoicePage (state);
    buildModPage (state);
    static const char* pageNames[] { "Main", "Space", "FX", "Voice", "Mod" };
    for (int i = 0; i < 5; ++i)
    {
        auto& tab = pageTabs[static_cast<std::size_t> (i)];
        tab.setButtonText (pageNames[i]);
        tab.getProperties().set ("gssCaps", true);  // (the pages' tabs: capitals)
        tab.setClickingTogglesState (true);
        tab.setRadioGroupId (3);
        tab.setColour (juce::TextButton::buttonOnColourId, accent.withAlpha (0.55f));
        tab.onClick = [this, i] {
            if (pageTabs[static_cast<std::size_t> (i)].getToggleState())
                showPage (pageOfTab[i]);
        };
        addAndMakeVisible (tab);
    }
    for (auto* stepper : { &layersCount, &speedBars, &jumpBeats, &pitchSteps })
    {
        stepper->setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        stepper->setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        stepper->setColour (juce::Slider::textBoxTextColourId, gssui::colours::text);
        stepper->setTextBoxStyle (juce::Slider::TextBoxLeft, false, 30, 20);
    }
    jumpBeats.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 66, 20);  // (2026-11-23: its steps' names, "1/16T", "16 beats")
    arrange();
    buildMacros();
    buildRoutes();
    buildPresets();
    buildMode();
    layoutBodies();
    layoutAll();
    showPage (0);
    refresh();
}

int GssAudioProcessorEditor::Content::textWidth (const juce::String& text)
{
    return juce::roundToInt (std::ceil (juce::GlyphArrangement::getStringWidth (gssui::uiFont (gssui::type::name), text)));
}

void GssAudioProcessorEditor::Content::toggleFold (int f)
{
    auto& fold = folds[static_cast<std::size_t> (f)];
    fold.open = ! fold.open;
    foldedByPick = {};  // (the user's own folding: nothing of a strip's click left to undo)
    openedOrder.erase (std::remove (openedOrder.begin(), openedOrder.end(), f), openedOrder.end());
    if (fold.open)
    {
        openedOrder.push_back (f);
        keepTracksRoom (f);
    }
    saveFolds();
}

std::vector<int> GssAudioProcessorEditor::Content::foldsOf (int pg)
{
    // (2026-11-26: MAIN's harmony on snap's old bit, 2, so a project's folds read as they were;
    // MOD's pitch bend's bit, 4, no longer used)
    // (2026-11-30: VOICE taken apart: its fold on MAIN on bit 4 (free since 2026-11-26); bit 3, tempo sync's, no longer used)
    return pg == 0 ? std::vector<int> { -1, 2, 4, 0, 1 } : pg == 2 ? std::vector<int> { -1, 5 } : std::vector<int> {};
}

void GssAudioProcessorEditor::Content::keepTracksRoom (int keep)
{
    if (isSpace (page))
        return;
    const auto mine = foldsOf (page);
    const auto fits = [this, &mine] (int without) {
        std::vector<float> open;
        for (const int f : mine)
            open.push_back (f < 0 || (f != without && folds[static_cast<std::size_t> (f)].open) ? 1.0f : 0.0f);
        const float stack = gsslayout::stackHeight (gsslayout::pageSections (page, routesShownCount()), open);
        return gsslayout::windowsHeight (stack) >= 2.0f * gsslayout::trackStrip + gsslayout::trackGap - 0.01f;
    };
    for (int guard = 0; guard < 8 && ! fits (-1); ++guard)
    {
        // (the others open on this page, the one opened longest ago first)
        std::vector<int> others;
        for (const int f : openedOrder)
            if (f != keep && std::find (mine.begin(), mine.end(), f) != mine.end() && folds[static_cast<std::size_t> (f)].open)
                others.push_back (f);
        for (const int f : mine)
            if (f >= 0 && f != keep && folds[static_cast<std::size_t> (f)].open && std::find (others.begin(), others.end(), f) == others.end())
                others.insert (others.begin(), f);
        if (others.empty())
            break;
        int pick = others.front();
        for (const int f : others)
            if (fits (f))
            {
                pick = f;  // (this one alone makes the room)
                break;
            }
        folds[static_cast<std::size_t> (pick)].open = false;
        openedOrder.erase (std::remove (openedOrder.begin(), openedOrder.end(), pick), openedOrder.end());
    }
}

bool GssAudioProcessorEditor::Content::spectrumWanted() const
{
    if (isSpace (page))
        return false;
    std::vector<float> open;
    for (const int f : foldsOf (page))
        open.push_back (f < 0 || folds[static_cast<std::size_t> (f)].open ? 1.0f : 0.0f);
    return gsslayout::spectrumFits (gsslayout::windowsHeight (gsslayout::stackHeight (gsslayout::pageSections (page, routesShownCount()), open)));
}

void GssAudioProcessorEditor::Content::pickTrack (int track)
{
    const int slot = track == 1 ? GssAudioProcessor::slotB : GssAudioProcessor::slotA;
    if (tracks().first[static_cast<std::size_t> (track == 1 ? 1 : 0)] < 0)
    {
        // An empty track: a sample into it (its file missing: found again).
        const auto s = processor.getStatus();
        if (slot == GssAudioProcessor::slotB ? s.busyB : s.busyA)
            return;
        showSlot (slot);
        choose (slot == GssAudioProcessor::slotA && s.text.contains ("the file is missing"));
        return;
    }
    if (isSpace (page) || simple)
        return;
    const auto mine = foldsOf (page);
    const bool shown = spectrumWanted();
    if (shown && view == slot)
    {
        // Again: what the click before folded opens again (if it folded anything).
        if (foldedByPick.page == page)
        {
            for (const int f : mine)
                if (f >= 0 && ((foldedByPick.bits >> f) & 1))
                    folds[static_cast<std::size_t> (f)].open = true;
            saveFolds();
        }
        foldedByPick = {};
        return;
    }
    showSlot (slot);
    if (! shown)
    {
        foldedByPick = { page, 0 };
        for (const int f : mine)
            if (f >= 0 && folds[static_cast<std::size_t> (f)].open)
            {
                foldedByPick.bits |= 1 << f;
                folds[static_cast<std::size_t> (f)].open = false;
            }
        saveFolds();
    }
}

void GssAudioProcessorEditor::Content::saveFolds()
{
    int bits = 0;
    for (std::size_t i = 0; i < folds.size(); ++i)
        bits |= folds[i].open ? 1 << i : 0;
    processor.setEditorFolds (bits);
}

bool GssAudioProcessorEditor::Content::changed (const Knob& k) const
{
    if (auto* parameter = processor.getState().getParameter (k.paramId))
        return std::abs (parameter->getValue() - parameter->getDefaultValue()) > 1.0e-4f;
    return false;
}

std::vector<int> GssAudioProcessorEditor::Content::usedRoutes() const
{
    std::vector<int> used;
    for (int k = 0; k < gssmod::numSlots; ++k)
        if (slotUi[static_cast<std::size_t> (k)].source.box.getSelectedItemIndex() > 0)
            used.push_back (k);
    return used;
}

void GssAudioProcessorEditor::Content::addRouteNow()
{
    for (int k = 0; k < gssmod::numSlots; ++k)
        if (slotUi[static_cast<std::size_t> (k)].source.box.getSelectedItemIndex() <= 0)
        {
            if (auto* source = processor.getState().getParameter ("mod" + juce::String (k + 1) + "Source"))
            {
                source->beginChangeGesture();
                source->setValueNotifyingHost (source->convertTo0to1 (1.0f));  // (LFO 1)
                source->endChangeGesture();
            }
            return;
        }
}

void GssAudioProcessorEditor::Content::removeRouteAt (int k)
{
    processor.removeRoute (k);  // (its slot free, and on, for the next)
}

void GssAudioProcessorEditor::Content::buildVoicePage (Apvts& state)
{
    const auto accent = gssui::colours::accent;
    const auto add = [this] (juce::Component& c) { voiceParts.push_back (&c); };
    filterType.attach (*this, state, "filterType", "The voice's filter");
    add (filterType.box);
    Knob* knobs[] { &filterCutoff, &filterResonance, &filterKeyTrack, &filterVelocity, &width, &balance, &randomAmount, &onsetRandom,
                    &snapSpeed, &noiseTune };
    filterCutoff.attach (*this, state, "filterCutoff", "Cutoff", accent, 14, "At middle C and full velocity");
    filterResonance.attach (*this, state, "filterResonance", "Resonance", accent);
    filterKeyTrack.attach (*this, state, "filterKeyTrack", "Key track", accent, 14, "100 %: the cutoff an octave higher an octave up");
    filterVelocity.attach (*this, state, "filterVelocity", "Velocity", accent, 14, "100 %: down four octaves at the softest");
    width.attach (*this, state, "width", "Width", accent, 14, "0 % mono, 200 % twice as wide");
    balance.attach (*this, state, "tonalBalance", "Tonal / noise", accent, 14, "Up: the pitched share alone; down: the noise alone");
    randomAmount.attach (*this, state, "randomAmount", "Total random", accent, 14, "Every random amount at once");
    onsetRandom.attach (*this, state, "onsetRandom", "Timing", accent, 14, "0 %: grains evenly spaced; 100 %: at random");
    snapSpeed.attach (*this, state, "snapSpeed", "Snap speed", accent, 14, "0: notes snap at once (vibrato flattened); slower lets vibrato through. Analyses again");
    // (2026-11-30: Noise snap within it, over its first quarter; Follow key gone)
    noiseTune.attach (*this, state, "noiseTune", "Tune noise", accent, 14,
                      "The noise and the attacks rung on notes: the chord's (To chord, with a chord sent), else the key's");
    for (Knob* k : knobs)
    {
        add (k->slider);
        add (k->label);
    }
    freezeOnRelease.attach (*this, state, "freezeOnRelease", "Freeze on release", accent, "The playheads stand still once the key is let go");
    lowLatency.attach (*this, state, "lowLatency", "Low latency", accent, "64 samples instead of 256 (the grains of a note may come in a little late)");
    fixedSeed.attach (*this, state, "fixedSeed", "Fixed seed", accent, "Every note with the same random draws");
    autoLevel.attach (*this, state, "loudnessAlign", "Auto level", accent,
                      "Each sample brought to about -18 dBFS when loaded, so a loud one does not run into the limiter (projects from before open with it off)");
    speedSync.attach (*this, state, "speedSync", "Speed sync", accent, "The whole sample in so many bars of the song's tempo");
    densitySync.attach (*this, state, "densitySync", "Density sync", accent, "A grain every note value (Timing loosens it)");
    beatJump.attach (*this, state, "beatJump", "Jump on the beat", accent,
                     "The playheads back to the start every note value or so many beats (with On hits: the hit struck again)");
    for (Toggle* tg : { &freezeOnRelease, &lowLatency, &fixedSeed, &autoLevel, &speedSync, &densitySync, &beatJump })
        add (tg->button);
    quality.attach (*this, state, "quality", "Eco: lighter (narrower crossfade, fewer tiles). High: smoother, more tiles");
    densityNote.attach (*this, state, "densityNote");
    add (quality.box);
    add (densityNote.box);
    for (auto* s : { &speedBars, &jumpBeats, &pitchSteps })
    {
        s->setSliderStyle (juce::Slider::IncDecButtons);
        s->setTextBoxStyle (juce::Slider::TextBoxLeft, false, 34, 24);
        addAndMakeVisible (*s);
        add (*s);
    }
    speedBarsAttachment = std::make_unique<Apvts::SliderAttachment> (state, "speedBars", speedBars);
    jumpBeatsAttachment = std::make_unique<Apvts::SliderAttachment> (state, "beatJumpEvery", jumpBeats);
    pitchStepsAttachment = std::make_unique<Apvts::SliderAttachment> (state, "pitchRandom", pitchSteps);
    pitchSteps.setTooltip ("Each grain this many scale steps up or down at most, at random (always in the key)");
    for (auto* l : { &caption (pitchCaption, "Pitch +- steps", juce::Justification::centredLeft),
                     &caption (qualityCaption, "Quality", juce::Justification::centredLeft), &caption (barsCaption, "bars", juce::Justification::centredLeft),
                     &caption (beatsCaption, "beats", juce::Justification::centredLeft) })
    {
        addAndMakeVisible (*l);
        add (*l);
    }
}

void GssAudioProcessorEditor::Content::buildModPage (Apvts& state)
{
    const auto accent = gssui::colours::accent;
    const auto add = [this] (juce::Component& c) { modParts.push_back (&c); };
    for (int k = 0; k < gssmod::numLfos; ++k)
    {
        auto& l = lfoUi[static_cast<std::size_t> (k)];
        const juce::String id = "lfo" + juce::String (k + 1);
        caption (l.title, "LFO " + juce::String (k + 1), juce::Justification::centredLeft);
        l.title.setFont (gssui::uiFont (12.0f, true));
        l.title.setColour (juce::Label::textColourId, gssui::colours::text);
        addAndMakeVisible (l.title);
        l.shape.attach (*this, state, id + "Shape");
        l.rate.attach (*this, state, id + "Rate", "Rate", accent);
        l.beat.attach (*this, state, id + "Beat", "Rate", accent, Knob::lineHeight, "A note value of the song's tempo, slowest to fastest");
        l.sync.attach (*this, state, id + "Sync", "Sync", accent, "To the song's tempo: Rate turns through note values");
        l.retrigger.attach (*this, state, id + "Retrigger", "Retrigger", accent, "Starts again with every note (else runs free)");
        // (2026-11-28, docs/art/mod_drunk_polarity.html)
        l.drunk.attach (*this, state, id + "Drunk", "Drunk", accent,
                        "Each step near the one before, turned back at the ends (a random shape's: Random each, each route on its own way)");
        for (juce::Component* c : std::initializer_list<juce::Component*> { &l.title, &l.shape.box, &l.rate.slider, &l.rate.label, &l.beat.slider,
                                                                             &l.beat.label, &l.sync.button, &l.retrigger.button, &l.drunk.button })
            add (*c);
    }
    for (int k = 0; k < gssmod::numEnvelopes; ++k)
    {
        auto& e = envUi[static_cast<std::size_t> (k)];
        const juce::String id = "env" + juce::String (k + 1);
        caption (e.title, "Env " + juce::String (k + 1), juce::Justification::centredLeft);
        e.title.setFont (gssui::uiFont (12.0f, true));
        e.title.setColour (juce::Label::textColourId, gssui::colours::text);
        addAndMakeVisible (e.title);
        add (e.title);
        const char* names[] { "Attack", "Decay", "Sustain", "Release" };
        for (int i = 0; i < 4; ++i)
        {
            auto& knob = e.knobs[static_cast<std::size_t> (i)];
            knob.attach (*this, state, id + names[i], names[i], accent);
            add (knob.slider);
            add (knob.label);
        }
    }
    for (int k = 0; k < gssmod::numMacros; ++k)
    {
        auto& knob = macros[static_cast<std::size_t> (k)];
        knob.attach (*this, state, "macro" + juce::String (k + 1), "Macro " + juce::String (k + 1), accent);
        add (knob.slider);
        add (knob.label);
    }
    bendRange.attach (*this, state, "bendRange", "Bend range", accent, 14, "How far pitch bend goes");
    bendSteps.attach (*this, state, "bendSteps", "In scale steps", accent, "Pitch bend in whole steps of the key (else continuous)");
    for (juce::Component* c : std::initializer_list<juce::Component*> { &bendRange.slider, &bendRange.label, &bendSteps.button })
        add (*c);
    chordInput.attach (*this, state, "chordChannel",
                       "The MIDI channel whose notes are the chord (a chord track sent here on it): they sound no note; "
                       "the prism's Chord, the strings' and glass's chord, and crush, zip, excite and fog in chord follow them");
    caption (chordInputCaption, "Chord in", juce::Justification::centredRight);
    add (chordInputCaption);
    add (chordInput.box);
    for (int k = 0; k < gssmod::numSlots; ++k)
    {
        auto& s = slotUi[static_cast<std::size_t> (k)];
        const juce::String id = "mod" + juce::String (k + 1);
        caption (s.number, juce::String (k + 1), juce::Justification::centredRight);
        addAndMakeVisible (s.number);
        s.source.attach (*this, state, id + "Source", "What moves the target");
        s.target.attach (*this, state, id + "Target", "The control it moves");
        s.depth.attach (*this, state, id + "Depth", accent, 64, "How far (- the other way)");
        s.range.setComponentID (id + "Range");
        s.range.onChange = [this, k] (float offset, float depth) { processor.setRouteRange (k, offset, depth); };
        for (juce::Component* c : std::initializer_list<juce::Component*> { &s.number, &s.source.box, &s.target.box, &s.depth.slider, &s.range })
            add (*c);
    }
}

void GssAudioProcessorEditor::Content::showPage (int p)
{
    // At once (2026-11-14, the user's): no crossfade from the page before. (MAIN to SPACE changes the
    // whole window: two pictures over each other for 400 ms told nothing.)
    page = std::clamp (p, 0, 4);
    if (page == 1)
        page = 0;  // (2026-11-30: VOICE taken apart: its parts are MAIN's)
    hideTray();  // (what was asked of a control of the page before)
    if (! simple)
        macroBar.clearHover();  // (2026-11-25: what a macro holds, lit, is the page's)
    anchorTick = 0;  // (what the moved controls wear: this page's at once, not the one before's a moment longer)
    if (presetsOpen())
        showPresets (-1);  // (the page's place its own again)
    pageFrom = page;
    pageT = 1.0f;
    spectrumT = spectrumWanted() ? 1.0f : 0.0f;  // (the spectrum's window, as this page has it: at once too)
    for (int t = 0; t < 5; ++t)
        if (pageOfTab[t] == page)
            pageTabs[static_cast<std::size_t> (t)].setToggleState (true, juce::dontSendNotification);
    spaceView.setFxPage (page == 4);
    layoutAll();
    refresh();
    repaint();
}

gssui::SpaceControls* GssAudioProcessorEditor::Content::controlsShown() const noexcept
{
    return page == 4 ? fxControls.get() : page == 3 ? spaceControls.get() : nullptr;
}

void GssAudioProcessorEditor::Content::showCurve (int i)
{
    curveShown = std::clamp (i, 0, gss::PlayheadCurves::count - 1);
    curveTabs[static_cast<std::size_t> (curveShown)].setToggleState (true, juce::dontSendNotification);
    static const char* names[] { "Offset", "Speed", "Freeze", "Spray", "Volume", "AB" };
    const juce::String id = juce::String ("curve") + names[curveShown];
    auto& state = processor.getState();
    juce::Component& parent = layersSec != nullptr ? static_cast<juce::Component&> (layersSec->body) : *this;  // (stage 4: they live in the layers' section)
    curveTilt.attach (parent, state, id + "Tilt", "Tilt", gssui::colours::accent, 14, "The curve's slope: up to the right (+) or down (-)");
    curveBend.attach (parent, state, id + "Bend", "Bend", gssui::colours::accent, 14, "Where along it the slope bends");
    curveTilt.slider.setVisible (curvesShown);
    curveTilt.label.setVisible (curvesShown);
    curveBend.slider.setVisible (curvesShown);
    curveBend.label.setVisible (curvesShown);
    resized();
    refresh();
}

void GssAudioProcessorEditor::Content::choose (bool relocating)
{
    const int slot = view;
    auto start = processor.getSampleFile (slot);
    while (start != juce::File() && ! start.isDirectory() && start.getParentDirectory() != start)
        start = start.getParentDirectory();  // the nearest folder that is still there (relocating)
    chooser = std::make_unique<juce::FileChooser> (relocating ? "Where is " + processor.getSampleFile (slot).getFileName() + "?"
                                                              : juce::String (slot == GssAudioProcessor::slotB ? "Load sample B" : "Load a sample"),
                                                   start, "*.wav;*.aif;*.aiff;*.flac;*.mp3");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, slot] (const juce::FileChooser& fc) {
                              const auto file = fc.getResult();
                              if (file.existsAsFile())
                                  processor.loadSample (file, slot);
                          });
}

GssAudioProcessorEditor::Content::~Content()
{
    removeMouseListener (&closer);
    releaseWindow();  // (no audition left sounding, no gesture left open)
    gestureDropped();  // (nor a link let go for a turning)
    spaceView.cancelDrag();  // (nor the room's)
    for (auto& bs : beadSlots)
        if (bs.cancel != nullptr)
            bs.cancel->store (true);  // (the futures' destructors wait for their workers: they stop at once)
    setLookAndFeel (nullptr);
}

void GssAudioProcessorEditor::Content::showSlot (int s)
{
    view = std::clamp (s, 0, GssAudioProcessor::numSlots - 1);
    const bool showB = view == GssAudioProcessor::slotB;
    tabs[static_cast<std::size_t> (view)].setToggleState (true, juce::dontSendNotification);
    juce::ignoreUnused (showB);  // (stage 4: each window's title row has its own key and align; layoutAll shows them)
    refresh();
    layoutAll();  // (the spectrum under the strips: this track's now)
}
