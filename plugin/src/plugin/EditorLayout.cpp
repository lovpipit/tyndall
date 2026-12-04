// GssAudioProcessorEditor::Content: the content's layout and painting (split from PluginEditor.cpp, 2026-11-09).

#include "plugin/EditorContent.h"
#include "core/engine/NoiseTune.h"

namespace
{
// The wordmark (the name in spaced capitals) and the version after it, quiet.
constexpr float wordmarkX = 36.0f;
juce::Font wordmarkFont() { return gssui::uiFont (14.0f, true).withExtraKerningFactor (0.34f); }
juce::Font versionFont() { return gssui::uiFont (gssui::type::least); }
juce::String versionText() { return juce::String ("v") + JucePlugin_VersionString; }
float versionX() { return wordmarkX + juce::GlyphArrangement::getStringWidth (wordmarkFont(), "TYNDALL") + 4.0f; }
float versionEnd() { return versionX() + juce::GlyphArrangement::getStringWidth (versionFont(), versionText()); }
} // namespace

void GssAudioProcessorEditor::Content::arrange()
{
    auto& state = processor.getState();
    const auto accent = gssui::colours::accent;
    using H = Section::Heading;
    coreSec = std::make_unique<Section> (std::vector<H> { { "PLAYHEAD", 24.0f, 392.0f }, { "SHAPE", 404.0f, 508.0f }, { "TUNE NOISE", 520.0f, 624.0f },
                                                         { "GRAINS", 636.0f, 834.0f }, { "ENVELOPE", 846.0f, 1176.0f } },
                                         false);
    harmonySec = std::make_unique<Section> (std::vector<H> { { "HARMONY" } }, true);  // (2026-11-26, docs/art/harmony_main.html)
    layersSec = std::make_unique<Section> (std::vector<H> { { "LAYERS" } }, true);
    grainSec = std::make_unique<Section> (std::vector<H> { { "EACH GRAIN" } }, true);
    // (2026-11-30: the VOICE page taken apart, the user's: "就按照目前改动的方向做吧". Its filter,
    // tonal / noise and width: MAIN's fold TONE (vcoreSec); its tempo sync: a fold of MAIN's; its
    // randoms: EACH GRAIN; freeze on release: the playhead; low latency, quality, auto level: the
    // settings (the gear))
    // (one fold, VOICE, for both, so that the layers still open with the tracks' strips left room)
    vcoreSec = std::make_unique<Section> (std::vector<H> { { "VOICE" } }, true);
    tempoSec = std::make_unique<Section> (std::vector<H> { { "TEMPO SYNC" } }, true);
    mcoreSec = std::make_unique<Section> (std::vector<H> { { "LFOS", 24.0f, 744.0f }, { "MOD ENVELOPES", 784.0f, 1176.0f } }, false);
    matrixSec = std::make_unique<Section> (std::vector<H> { { "MODULATION" } }, true);
    const std::vector<Section*> byPage[3] { { coreSec.get(), harmonySec.get(), vcoreSec.get(), layersSec.get(), grainSec.get() },
                                            {},
                                            { mcoreSec.get(), matrixSec.get() } };
    for (int i = 0; i < 3; ++i)
    {
        auto& pg = pages[static_cast<std::size_t> (i)];
        pg.setInterceptsMouseClicks (false, true);
        addChildComponent (pg);
        for (auto* sec : byPage[i])
            pg.addAndMakeVisible (*sec);
    }
    // SPACE and FX (2026-11-09, docs/art/space_ui.html): the room over the windows' place, the
    // controls under it (SpaceControls), one selection for both pages.
    spaceControls = std::make_unique<gssui::SpaceControls> (processor, spaceView, spaceSelection, false);
    fxControls = std::make_unique<gssui::SpaceControls> (processor, spaceView, spaceSelection, true);
    for (int i = 3; i < 5; ++i)
    {
        pages[static_cast<std::size_t> (i)].setInterceptsMouseClicks (false, true);
        addChildComponent (pages[static_cast<std::size_t> (i)]);
    }
    pages[3].addAndMakeVisible (*spaceControls);
    pages[4].addAndMakeVisible (*fxControls);
    // MAIN's macros (2026-11-14) no longer shown there (2026-11-25): the bar under every page.
    mainMacroSec = std::make_unique<Section> (std::vector<H> { { "MACROS" } }, true);
    if (! simple)
    {
        addAndMakeVisible (macroBar);
        macroBar.setComponentID ("macroBar");
        macroBar.onHover = [this] (int k) { hoverMacro (k); };
    }
    for (int k = 0; k < gssmod::numMacros; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        auto& knob = mainMacros[i];
        knob.attach (mainMacroSec->body, state, "macro" + juce::String (k + 1), processor.macroName (k), accent, 0, "A macro: it moves whatever it holds (named and linked on MOD)");
        knob.slider.setComponentID ("mainMacro" + juce::String (k + 1));
        knob.slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        knob.label.setComponentID ("mainMacroName" + juce::String (k + 1));
        knob.label.setJustificationType (juce::Justification::centredLeft);
        caption (mainMacroValue[i], {}, juce::Justification::centredLeft);
        mainMacroValue[i].setFont (gssui::uiFont (gssui::type::value));
        mainMacroValue[i].setColour (juce::Label::textColourId, gssui::colours::value);
        mainMacroValue[i].setComponentID ("macroValue" + juce::String (k + 1));
        if (! simple)
            macroBar.addAndMakeVisible (mainMacroValue[i]);  // (the bar's value under each name)
    }
    mainMacroSec->summary = [this] {
        juce::StringArray parts;
        for (int k = 0; k < gssmod::numMacros; ++k)
            parts.add (processor.macroName (k) + " " + mainMacros[static_cast<std::size_t> (k)].slider.getTextFromValue (mainMacros[static_cast<std::size_t> (k)].slider.getValue()));
        return parts.joinIntoString ("   ");
    };
    for (int pg = 0; pg < 3; ++pg)
    {
        const auto fs = foldsOf (pg);
        const auto& secs = byPage[static_cast<std::size_t> (pg)];
        for (std::size_t i = 0; i < fs.size() && i < secs.size(); ++i)
            if (const int f = fs[i]; f >= 0)
                secs[i]->onToggle = [this, f] { toggleFold (f); };
    }
    const auto into = [] (juce::Component& to, std::initializer_list<juce::Component*> parts) {
        for (auto* c : parts)
            to.addAndMakeVisible (*c);
    };
    const auto knobInto = [] (juce::Component& to, std::initializer_list<Knob*> knobs) {
        for (auto* k : knobs)
        {
            to.addAndMakeVisible (k->slider);
            to.addAndMakeVisible (k->label);
        }
    };

    // The SPACE and FX pages' room: its clouds moved by hand (SPACE; a layer's place under ALL
    // LAYERS' master: what is dragged is what is heard, its own place set from it), its
    // objects (FX); a light clicked selects its layer, Alt-clicked solos it.
    addChildComponent (spaceView);
    spaceView.onBegin = [this] (int which) {
        for (auto* p : roomParams (which))
            p->beginChangeGesture();
    };
    spaceView.onEnd = [this] (int which) {
        for (auto* p : roomParams (which))
            p->endChangeGesture();
    };
    spaceView.onObject = [this] (int which, float x, float z, float size) {
        const auto ps = roomParams (which);
        if (ps.size() == 1)
            setIfChanged (ps[0], z * 100.0f);  // (the strings: their depth)
        else if (ps.size() == 3)
        {
            setIfChanged (ps[0], x * 100.0f);
            setIfChanged (ps[1], z * 100.0f);
            setIfChanged (ps[2], size * 100.0f);
        }
    };
    spaceView.onPlace = [this] (int which, const gss::GrainPlace& g) {
        const auto ps = roomParams (which);
        gss::GrainPlace own = g;
        std::array<bool, 3> write { true, true, true };
        if (which >= 0 && which < gssui::SpaceView::maxLayers && ! classicShown)
        {
            // (a layer under the master: only what the drag moved, from what is shown; a
            // master near 0 (that place not shown) leaves it alone)
            auto& st = processor.getState();
            const float w = processor.valueHeard ("spaceWidth"), d = processor.valueHeard ("spaceDepth"), sp = processor.valueHeard ("spaceSpread");
            const juce::String id = "layer" + juce::String (which + 1);
            const gss::GrainPlace mine { st.getRawParameterValue (id + "Pan")->load() / 100.0f, st.getRawParameterValue (id + "Distance")->load() / 100.0f,
                                         st.getRawParameterValue (id + "Spread")->load() / 100.0f };
            const auto shown = GssAudioProcessor::underMaster (mine, w, d, sp);
            own = GssAudioProcessor::ownUnderMaster (g, w, d, sp);
            write = { std::abs (g.x - shown.x) > 1.0e-5f && w >= 5.0f, std::abs (g.z - shown.z) > 1.0e-5f, std::abs (g.spread - shown.spread) > 1.0e-5f && sp >= 5.0f };
        }
        const float values[3] { own.x * 100.0f, own.z * 100.0f, own.spread * 100.0f };
        for (std::size_t i = 0; i < ps.size() && i < 3; ++i)
            if (write[i] && processor.macroHolding (ps[i]->getParameterID()) < 0)  // (what a macro holds is not moved by hand)
                setIfChanged (ps[i], values[i]);
    };
    spaceView.onSelect = [this] (int which) {
        if (auto* c = controlsShown())
            c->selectFromRoom (which);
    };
    spaceView.onSolo = [this] (int layer) {
        if (auto* solo = processor.getState().getParameter ("layer" + juce::String (layer + 1) + "Solo"))
            gssui::setOnce (*solo, solo->getValue() > 0.5f ? 0.0f : 1.0f);
    };

    // The main row: the playhead, Shape and Tune noise (Follow's place until 2026-11-30), the grains, the envelope.
    playheadSeg = std::make_unique<gssui::Segmented> (*state.getParameter ("playheadMode"), juce::StringArray { "Retrigger", "Global sync", "Hold" },
                                                      true, 21);
    playheadSeg->setTooltip (playheadMode.box.getTooltip());
    playheadMode.box.setVisible (false);
    noiseTune.slider.getProperties().set ("gssKind", "tune");
    knobInto (coreSec->body, { &position, &speed, &spray, &protect, &shape, &noiseTune, &density, &length, &snap, &velocity, &attack, &decay, &sustain, &release });
    into (coreSec->body, { playheadSeg.get(), &runFree.button, &loop.button, &onHits.button, &chordTag, &vertical, &horizontal, &stayLabel, &moveLabel,
                           &envelopeLine });
    chordTag.setTooltip ("To chord is on: Snap pulls to the chord sent (lit while one comes in). Click: HARMONY");
    chordTag.onClick = [this] {
        if (! folds[2].open)
            toggleFold (2);
    };

    // HARMONY (2026-11-26, docs/art/harmony_main.html): where the chord comes from and what it is now;
    // snap to it and what else rings on it; pitch bend.
    knobInto (harmonySec->body, { &snapSpeed, &bendRange });
    into (harmonySec->body, { &chordInput.box, &chordUsing, &chordDots, &snapChord.button, &bendSteps.button });
    {
        // (as the layers' "Each note apart": a group's name, written as names are; capitals only for sections)
        static const char* const caps[] { "Chord in", "Snap", "Pitch bend" };
        for (std::size_t i = 0; i < harmonyCaps.size(); ++i)
        {
            auto& l = harmonyCaps[i];
            l.setText (caps[i], juce::dontSendNotification);
            l.setFont (gssui::uiFont (gssui::type::note, true));
            l.setColour (juce::Label::textColourId, gssui::colours::ash);
            l.setBorderSize (juce::BorderSize<int> (0));
            l.setInterceptsMouseClicks (false, false);
            harmonySec->body.addAndMakeVisible (l);
        }
    }
    chordUsing.setFont (gssui::uiFont (gssui::type::note));
    chordUsing.setColour (juce::Label::textColourId, gssui::colours::hint);
    chordUsing.setBorderSize (juce::BorderSize<int> (0));
    chordUsing.setInterceptsMouseClicks (false, false);
    chordDots.setInterceptsMouseClicks (false, false);
    harmonySec->summary = [this] { return harmonySaid(); };
    harmonySec->paintOpen = [this] (juce::Graphics& g, float a) {
        // (between its three groups, a groove)
        for (const float x : { 470.0f, 890.0f })
        {
            g.setColour (gssui::colours::rule.withMultipliedAlpha (a));
            g.fillRect (x, 34.0f, 1.0f, 74.0f);
            g.setColour (gssui::colours::panelEdge.withMultipliedAlpha (0.5f * a));
            g.fillRect (x + 1.0f, 34.0f, 1.0f, 74.0f);
        }
    };
    // (a hero knob's two ends, under it: as written, the left one from its left, the right one to its right)
    for (auto* l : { &vertical, &horizontal, &stayLabel, &moveLabel })
    {
        l->setText (l->getText().substring (0, 1).toUpperCase() + l->getText().substring (1), juce::dontSendNotification);
        l->setFont (gssui::uiFont (gssui::type::least));
        l->setColour (juce::Label::textColourId, gssui::colours::faint);
        l->setBorderSize (juce::BorderSize<int> (0));
        l->setJustificationType (l == &vertical || l == &stayLabel ? juce::Justification::centredLeft : juce::Justification::centredRight);
        l->setInterceptsMouseClicks (false, false);
    }
    // The top bar: the key, the output.
    targetCaption.setText ("Key", juce::dontSendNotification);
    caption (outCaption, "Out");
    addAndMakeVisible (outCaption);
    outGain.attach (*this, state, "outputGain", accent, 64, "The output's level");
    limiter.button.setTooltip ("The output limited (no overs)");
    addAndMakeVisible (limiter.button);
    gain.slider.setVisible (false);
    gain.label.setVisible (false);
    status.setVisible (false);
    for (auto& tab : tabs)
        tab.setVisible (false);  // (A over B: a window is in focus when pressed)
    // The windows' title rows: each its sample's key and how it aligns; B's clear and load.
    caption (sampleCaptionB, "Sample key");
    caption (alignCaptionB, "Align");
    addChildComponent (sampleCaptionB);
    addChildComponent (alignCaptionB);
    sampleCaption.setText ("Sample key", juce::dontSendNotification);
    loadB.setTooltip ("Load a second sample into B");
    loadB.onClick = [this] {
        showSlot (GssAudioProcessor::slotB);
        choose();
    };
    addChildComponent (loadB);
    clearB.setButtonText ("Clear");
    sample.setTitleInset (420);
    sampleB.setTitleInset (470);

    // Layers: Modern / Classic, how many, split again in the header; the randoms, the columns
    // (or the curves) in the body; folded, each layer's lamp and its M / S.
    layerModeSeg = std::make_unique<gssui::Segmented> (*state.getParameter ("layerMode"), juce::StringArray { "Modern", "Classic" }, false);
    layerModeSeg->setTooltip (layerMode.box.getTooltip());
    layerMode.box.setVisible (false);
    caption (layersCaption, "Layers");
    caption (bandsCaption, {}, juce::Justification::centredLeft);
    bandsCaption.setColour (juce::Label::textColourId, gssui::colours::accent);
    bandsCaption.setVisible (false);
    layersLowOff.attach (*this, state, "layersLowOff", accent, 0, "The layers off from the darkest up: each goes as its share is passed (Modern)");
    layersHighOff.attach (*this, state, "layersHighOff", accent, 0, "The layers off from the brightest down: each goes as its share is passed (Modern)");
    caption (layersLowCaption, "Low off");
    caption (layersHighCaption, "High off");
    into (*layersSec, { layerModeSeg.get(), &layersCaption, &layersCount, &splitAgain, &bandsCaption, &layersLowCaption, &layersLowOff.slider,
                        &layersHighCaption, &layersHighOff.slider });
    knobInto (layersSec->body, { &randomOffset, &randomSpeed, &randomSpray, &curveTilt, &curveBend });
    into (layersSec->body, { &randomCaption, &dice, &reset, &curveView, &clearPoints, &curveHint });
    for (auto& row : layerRows)
        layersSec->body.addAndMakeVisible (row);
    for (auto& tab : curveTabs)
        layersSec->body.addChildComponent (tab);
    for (std::size_t k = 0; k < columns.size(); ++k)
    {
        auto& c = columns[k];
        into (layersSec->body, { &c.title, &c.offset.slider, &c.speed.slider, &c.spray.slider, &c.volume.slider, &c.mixB.slider, &c.freeze.button,
                                 &c.mute.button, &c.solo.button });
        const juce::String id = "layer" + juce::String (static_cast<int> (k) + 1);
        foldedMute[k].attach (*layersSec, state, id + "Mute", "M", c.mute.button.findColour (juce::ToggleButton::tickColourId), "Mute");
        foldedSolo[k].attach (*layersSec, state, id + "Solo", "S", c.solo.button.findColour (juce::ToggleButton::tickColourId), "Solo");
        foldedMute[k].button.setComponentID (id + "MuteFolded");  // (the table's M and S have the parameters' ids)
        foldedSolo[k].button.setComponentID (id + "SoloFolded");
    }
    layersSec->paintFolded = [this] (juce::Graphics& g, float a) { paintFoldedLayers (g, a); };
    layersSec->summary = [this] {
        if (! curvesShown)
            return juce::String();  // (the lamps and M / S say it)
        juce::StringArray names;
        for (int i = 0; i < gss::PlayheadCurves::count; ++i)
            names.add (GssAudioProcessor::curveNames()[i].toLowerCase());
        return (classicShown ? "Classic: " : "") + juce::String ("the curves (") + names.joinIntoString (", ") + "), " + names[curveShown]
               + " shown";
    };
    layersSec->paintOpen = [this] (juce::Graphics& g, float a) {
        if (curvesShown || gpu)
            return;  // (GPU: the GL draws them, addLamps)
        std::array<bool, gssvis::Scene::maxRails> silent {}, soloed {};
        layerStates (layersShown, silent, soloed);
        for (int k = 0; k < sampleLayers(); ++k)
        {
            const auto t = columns[static_cast<std::size_t> (k)].title.getBounds().toFloat();
            paintLamp (g, t.getX() - 8.0f, t.getCentreY(), k, silent[static_cast<std::size_t> (k)], soloed[static_cast<std::size_t> (k)],
                       a * lampAlpha[static_cast<std::size_t> (k)]);
        }
    };
    // Each grain.
    const auto* envelopes = dynamic_cast<juce::AudioParameterChoice*> (state.getParameter ("grainEnvelope"));
    grainSeg = std::make_unique<gssui::Segmented> (*state.getParameter ("grainEnvelope"), envelopes != nullptr ? envelopes->choices : juce::StringArray(), false);
    grainSeg->setTooltip (grainEnvelope.box.getTooltip());
    grainEnvelope.box.setVisible (false);
    envelopeCaption.setVisible (false);
    into (*grainSec, { grainSeg.get() });
    knobInto (grainSec->body, { &randomAmount, &onsetRandom, &skew, &skewRandom, &lengthRandom, &volumeRandom, &panRandom, &reverse, &octave });
    into (*grainSec, { &pitchCaption, &pitchSteps, &fixedSeed.button });  // (2026-11-30: from VOICE, in its header at the right)
    grainSec->summary = [this] {
        juce::StringArray parts;  // (the envelope: its choice is in the header)
        for (Knob* k : { &randomAmount, &onsetRandom, &skew, &skewRandom, &lengthRandom, &volumeRandom, &panRandom, &reverse, &octave })
            if (changed (*k))
                parts.add (k->name + " " + k->slider.getTextFromValue (k->slider.getValue()));
        return parts.joinIntoString ("   ");
    };
    // (2026-11-30) its window at the left of the knobs; folded, the same grains on the header after the summary
    into (grainSec->body, { &grainGlimpse });
    grainSec->paintFolded = [this] (juce::Graphics& g, float alpha) {
        const auto said = grainSec->summary ? grainSec->summary() : juce::String();
        const float from = grainSec->heads.front().hairFrom > 0.0f ? grainSec->heads.front().hairFrom : 300.0f;
        const float x = from + (said.isEmpty() ? 0.0f : juce::GlyphArrangement::getStringWidth (gssui::uiFont (gssui::type::note), said) + 18.0f);
        grainGlimpse.paintLine (g, { x, 0.0f, 1176.0f - x, 20.0f }, alpha);
    };

    // Voice: the filter (its type in the header), the voice, the randoms; snap; tempo sync.
    qualitySeg = std::make_unique<gssui::Segmented> (*state.getParameter ("quality"), juce::StringArray { "Eco", "Standard", "High" }, false);
    qualitySeg->setTooltip (quality.box.getTooltip());
    quality.box.setVisible (false);
    qualityCaption.setVisible (false);
    into (*vcoreSec, { &filterType.box });
    knobInto (vcoreSec->body, { &balance, &filterCutoff, &filterResonance, &filterKeyTrack, &filterVelocity, &width });
    vcoreSec->summary = [this] {
        juce::StringArray parts;
        if (filterType.box.getSelectedItemIndex() > 0)
            parts.add (filterType.box.getText());
        for (Knob* k : { &balance, &filterCutoff, &filterResonance, &filterKeyTrack, &filterVelocity, &width })
            if (changed (*k))
                parts.add (k->name + " " + k->slider.getTextFromValue (k->slider.getValue()));
        if (tempoSummary)
            if (const auto tempo = tempoSummary(); tempo.isNotEmpty())
                parts.add (tempo);
        return parts.joinIntoString ("   ");
    };
    // (the playhead's: freeze on release, under Free run; low latency, quality, auto level: the gear's)
    freezeOnRelease.button.setButtonText ("Freeze");
    into (coreSec->body, { &freezeOnRelease.button });
    for (juce::Component* c : std::initializer_list<juce::Component*> { &lowLatency.button, qualitySeg.get(), &autoLevel.button })
        c->setVisible (false);
    pitchCaption.setText (juce::String (juce::CharPointer_UTF8 ("Pitch \xc2\xb1")), juce::dontSendNotification);
    caption (sampleEqCaption, "Sample =", juce::Justification::centredLeft);
    caption (grainEveryCaption, "Grain every", juce::Justification::centredLeft);
    caption (everyCaption, "Every", juce::Justification::centredLeft);
    into (vcoreSec->body, { &speedSync.button, &sampleEqCaption, &speedBars, &barsCaption, &densitySync.button, &grainEveryCaption, &densityNote.box,
                            &beatJump.button, &everyCaption, &jumpBeats, &beatsCaption });  // (2026-11-30: VOICE's second row)
    tempoSummary = [this] {
        juce::StringArray on;
        if (speedSync.button.getToggleState())
            on.add ("the sample in " + juce::String (juce::roundToInt (speedBars.getValue())) + " bars");
        if (densitySync.button.getToggleState())
            on.add ("a grain every " + densityNote.box.getText());
        if (beatJump.button.getToggleState())
            on.add ("back to the start every " + jumpBeats.getTextFromValue (jumpBeats.getValue()));
        return on.joinIntoString ("   ");
    };

    // Mod: the LFOs, the envelopes; the macros and pitch bend; the routes in use.
    for (auto& l : lfoUi)
    {
        knobInto (mcoreSec->body, { &l.rate, &l.beat });
        into (mcoreSec->body, { &l.title, &l.shape.box, &l.sync.button, &l.retrigger.button, &l.drunk.button });
    }
    for (auto& e : envUi)
    {
        into (mcoreSec->body, { &e.title });
        for (auto& k : e.knobs)
        {
            k.valueHeight = 0;
            knobInto (mcoreSec->body, { &k });
        }
    }
    for (auto& k : macros)
        knobInto (macroBar, { &k });  // (2026-11-25: the bar under every page)
    for (int k = 0; k < gssmod::numSlots; ++k)
    {
        auto& s = slotUi[static_cast<std::size_t> (k)];
        auto& arrow = routeArrow[static_cast<std::size_t> (k)];
        arrow.setText (juce::String (juce::CharPointer_UTF8 ("\xe2\x86\x92")), juce::dontSendNotification);
        arrow.setColour (juce::Label::textColourId, gssui::colours::ash);
        arrow.setJustificationType (juce::Justification::centred);
        arrow.setBorderSize (juce::BorderSize<int> (0));
        arrow.setFont (gssui::uiFont (gssui::type::name));
        auto& x = removeRoute[static_cast<std::size_t> (k)];
        x.setButtonText (juce::String (juce::CharPointer_UTF8 ("\xc3\x97")));
        x.setComponentID ("routeRemove" + juce::String (k + 1));
        x.setTooltip ("This route out");
        x.onClick = [this, k] { removeRouteAt (k); };
        x.setClickingTogglesState (false);
        x.getProperties().set ("gssText", true);
        into (matrixSec->body, { &s.number, &s.source.box, &arrow, &s.target.box, &s.depth.slider, &s.range, &x });
    }
    addRoute.setTooltip ("Another route: a source moving a target");
    addRoute.onClick = [this] { addRouteNow(); };
    addRoute.getProperties().set ("gssText", true);
    into (matrixSec->body, { &addRoute });
    matrixSec->summary = [this] {
        juce::StringArray parts;
        for (int k : usedRoutes())
            parts.add (slotUi[static_cast<std::size_t> (k)].source.box.getText() + " " + juce::String (juce::CharPointer_UTF8 ("\xe2\x86\x92")) + " "
                       + slotUi[static_cast<std::size_t> (k)].target.box.getText());
        return parts.isEmpty() ? juce::String ("no routes") : parts.joinIntoString ("   ");
    };

    // The folds as last time (else: the layers, each grain and tempo sync folded).
    const int saved = processor.getEditorFolds();
    const int bits = saved >= 0 ? saved : defaultFolds;
    for (std::size_t f = 0; f < folds.size(); ++f)
    {
        folds[f].open = (bits >> f) & 1;
        folds[f].t = folds[f].open ? 1.0f : 0.0f;
    }
    keepTracksRoom (-1);  // (a project whose folds, as they were saved, leave the tracks no room now: the oldest fold)
    for (auto& f : folds)
        f.t = f.open ? 1.0f : 0.0f;
    bLoaded = processor.hasSample (GssAudioProcessor::slotB);
    spectrumT = spectrumWanted() ? 1.0f : 0.0f;
    // The windows' title rows and the A/B strip over the windows (added before them).
    for (juce::Component* c : std::initializer_list<juce::Component*> { &sampleCaption, &sampleKey.box, &alignCaption, &align.box, &relocate,
                                                                        &sampleCaptionB, &sampleKeyB.box, &alignCaptionB, &alignB.box, &clearB, &loadB,
                                                                        &match.button, &gainACaption, &gainA.slider, &gainBCaption, &gainB.slider })
        c->toFront (false);
    layoutBodies();
    layoutAll();
}

void GssAudioProcessorEditor::Content::paintFoldedLayers (juce::Graphics& g, float a)
{
    if (curvesShown)
        return;
    std::array<bool, gssvis::Scene::maxRails> silent {}, soloed {};
    layerStates (layersShown, silent, soloed);
    for (int k = 0; k < sampleLayers(); ++k)
    {
        const float cx = foldedLampsX + static_cast<float> (k) * foldedLampsStep;
        const bool off = silent[static_cast<std::size_t> (k)];
        if (! gpu)
            paintLamp (g, cx + 4.0f, 10.0f, k, off, soloed[static_cast<std::size_t> (k)], a * lampAlpha[static_cast<std::size_t> (k)]);
        g.setColour ((off ? gssui::colours::ash : gssui::colours::value).withMultipliedAlpha (a));
        g.setFont (gssui::uiFont (gssui::type::note));
        g.drawText (juce::String (k + 1), juce::Rectangle<float> (cx + 12.0f, 0.0f, 12.0f, 20.0f), juce::Justification::centredLeft);
    }
}

void GssAudioProcessorEditor::Content::paintLamp (juce::Graphics& g, float x, float y, int k, bool silent, bool soloed, float a) const
{
    if (silent)
    {
        g.setColour (gssui::colours::ash.withMultipliedAlpha (a));
        g.drawEllipse (x - 3.2f, y - 3.2f, 6.4f, 6.4f, 1.0f);
        return;
    }
    const auto light = gssui::colours::layer (k, layersShown).withMultipliedAlpha (a);
    g.setGradientFill (juce::ColourGradient (light.withMultipliedAlpha (0.9f), x, y, light.withAlpha (0.0f), x + 7.0f, y, true));
    g.fillEllipse (x - 7.0f, y - 7.0f, 14.0f, 14.0f);
    if (soloed)
    {
        g.setColour (gssui::colours::accent.withMultipliedAlpha (0.85f * a));
        g.drawEllipse (x - 7.4f, y - 7.4f, 14.8f, 14.8f, 0.8f);
    }
}

int GssAudioProcessorEditor::Content::sampleLayers() const
{
    return shownOverview[0] != nullptr ? std::clamp (shownOverview[0]->layers, 0, GssAudioProcessor::layerControls) : 0;
}

void GssAudioProcessorEditor::Content::layerStates (int layers, std::array<bool, gssvis::Scene::maxRails>& silent, std::array<bool, gssvis::Scene::maxRails>& soloed) const
{
    const int n = std::clamp (layers, 0, GssAudioProcessor::spaceLayers);
    bool anySolo = false;
    for (int k = 0; k < n; ++k)
    {
        const auto* p = soloParams[static_cast<std::size_t> (k)];
        soloed[static_cast<std::size_t> (k)] = p != nullptr && p->load() > 0.5f;
        anySolo = anySolo || soloed[static_cast<std::size_t> (k)];
    }
    for (int k = 0; k < gssvis::Scene::maxRails; ++k)
    {
        const auto* m = k < n ? muteParams[static_cast<std::size_t> (k)] : nullptr;
        const bool muted = m != nullptr && m->load() > 0.5f;
        silent[static_cast<std::size_t> (k)] = muted || (anySolo && ! soloed[static_cast<std::size_t> (k)]);
        if (silent[static_cast<std::size_t> (k)])
            soloed[static_cast<std::size_t> (k)] = false;
    }
}

void GssAudioProcessorEditor::Content::paint (juce::Graphics& g)
{
    if (! gpu)
        g.fillAll (gssui::colours::background);  // (GPU: the GL's, under everything)
    // The wordmark: a thin upright light, the name in spaced capitals.
    g.setGradientFill (juce::ColourGradient (gssui::colours::accent.withAlpha (static_cast<juce::uint8> (0x00)), 25.0f, 17.0f, gssui::colours::accent.withAlpha (static_cast<juce::uint8> (0x00)), 25.0f, 39.0f, false));
    {
        juce::ColourGradient beam (gssui::colours::accent.withAlpha (static_cast<juce::uint8> (0x00)), 25.0f, 17.0f, gssui::colours::accent.withAlpha (static_cast<juce::uint8> (0x00)), 25.0f, 39.0f, false);
        beam.addColour (0.5, gssui::colours::accent.withAlpha (static_cast<juce::uint8> (0xf2)));
        g.setGradientFill (beam);
        g.fillRect (25.0f, 17.0f, 1.2f, 22.0f);
    }
    g.setColour (gssui::colours::text.withAlpha (0.92f));
    g.setFont (wordmarkFont());
    g.drawText ("TYNDALL", juce::Rectangle<float> (wordmarkX, 14.0f, 250.0f, 28.0f), juce::Justification::centredLeft);
    // The version beside it, quiet (the testers' reports name it).
    g.setColour (gssui::colours::faint);
    g.setFont (versionFont());
    g.drawText (versionText(), juce::Rectangle<float> (versionX(), 15.0f, versionEnd() - versionX() + 2.0f, 28.0f), juce::Justification::centredLeft, false);
}

void GssAudioProcessorEditor::Content::resized()
{
    if (coreSec == nullptr)
        return;  // (before arrange())
    layoutBodies();
    layoutAll();
    overlay.setBounds (getLocalBounds());
}

void GssAudioProcessorEditor::Content::layoutAll()
{
    if (coreSec == nullptr)
        return;
    anchorsStale = true;  // (the routes' marks follow the controls at the next tick)
    // The top bar (2026-11-14: each as wide as what it says at the type's sizes): after the name and
    // the version the sample and the presets, the key, the output; the pages' tabs at the right end.
    {
        int x = juce::roundToInt (std::ceil (versionEnd())) + 14;
        const auto next = [&x] (juce::Component& c, int w, int h, int gap) {
            c.setBounds (x, 28 - h / 2, w, h);
            x += w + gap;
        };
        // (2026-11-30: no Load sample key: a file dropped on the editor, an empty strip clicked. Its
        // place kept, nothing shown: where the band of the linking starts)
        load.setBounds (x, 15, 0, 26);
        load.setVisible (false);
        // (2026-11-18, docs/art/presets_ui.html: the preset's slot; 2026-11-30: New sound and the library beside it)
        next (presetSlot, 220, 28, 6);
        next (newKey, 26, 24, 4);
        next (libraryKey, 26, 24, 14);
        targetCaption.setVisible (false);
        next (key.box, 46, 20, 6);
        next (mode.box, 82, 20, 12);
        next (outCaption, textWidth (outCaption.getText()) + 2, 20, 4);
        next (outGain.slider, 116, 20, 8);
        next (limiter.button, textWidth (limiter.button.getButtonText()) + 8, 20, 0);
        // (MAIN, SPACE, FX, VOICE, MOD: 2026-11-09, the FX page)
        int right = 1176 + 5;
        for (int i = 5; --i >= 0;)
        {
            auto& tab = pageTabs[static_cast<std::size_t> (i)];
            if (i == voiceTab)
            {
                tab.setVisible (false);  // (2026-11-30: VOICE taken apart)
                continue;
            }
            const int w = juce::roundToInt (std::ceil (juce::GlyphArrangement::getStringWidth (gssui::LookAndFeel::capsFont (gssui::type::head), tab.getButtonText().toUpperCase()))) + 10;
            tab.setBounds (right - w, 14, w, 28);
            right -= w + 8;
        }
        themeSwitch.setBounds (right - 8 - 28, 14, 28, 28);  // (left of the tabs)
        gearKey.setBounds (themeSwitch.getX() - 2 - 28, 14, 28, 28);  // (2026-11-30: the settings)
        gearKey.setVisible (true);  // (after the simple mode, which hides it)
        modePro.setBounds (gearKey.getX() - 8 - (textWidth ("Pro") + 10), 14, textWidth ("Pro") + 10, 28);
        modeSimple.setBounds (modePro.getX() - 6 - (textWidth ("Simple") + 10), 14, textWidth ("Simple") + 10, 28);
    }
    // The pages' stacks: each section's openness (eased), the windows above them.
    const auto stackOf = [this] (int pg) {
        const auto sections = gsslayout::pageSections (pg, routesShownCount());
        return gsslayout::stackHeight (sections, opennessOf (pg));
    };
    const float e = gsslayout::ease (pageT);
    const float stack = stackOf (pageFrom) + (stackOf (page) - stackOf (pageFrom)) * e;
    mainShown = page == 0 ? (pageFrom == 0 ? 1.0f : e) : pageFrom == 0 ? 1.0f - e : 0.0f;  // (the glint's: MAIN only)
    // The tracks at the top (2026-11-13, docs/art/main_compact.html): the two strips, the mix left
    // of them, each one's gain right of it, the matching at the far right; under them the chosen
    // track's spectrum where there is room.
    const float area = gsslayout::windowsHeight (stack);
    const auto tr = gsslayout::tracks (gsslayout::windowsTop, area, spectrumT);
    stripA.setBounds (tr.a.toNearestInt());
    stripB.setBounds (tr.b.toNearestInt());
    layoutPresets();
    mixFader->setBounds (tr.mix.toNearestInt());
    const bool showB = view == GssAudioProcessor::slotB;
    auto& chosenView = showB ? sampleB : sample;
    auto& otherView = showB ? sample : sampleB;
    // (not shown: still laid where it would be, at a size it could have, for the GPU's light and
    // for what asks where its plot is)
    const auto nominal = gsslayout::tracks (gsslayout::windowsTop,
                                            std::max (area, 2.0f * gsslayout::trackStrip + 2.0f * gsslayout::trackGap + gsslayout::spectrumMin), 1.0f)
                             .spectrum;
    const bool roomFor = tr.spectrum.getHeight() >= 60.0f;
    chosenView.setBounds ((roomFor ? tr.spectrum : nominal).toNearestInt());
    otherView.setBounds (chosenView.getBounds());
    // The SPACE page: the room where the tracks are (they give way to it, crossfaded).
    const float spaceAmt = isSpace (page) ? (isSpace (pageFrom) ? 1.0f : e) : (isSpace (pageFrom) ? 1.0f - e : 0.0f);
    spaceView.setBounds (gsslayout::spaceSides().room.toNearestInt());  // (2026-11-14: on the left, its controls beside it)
    spaceView.setVisible (spaceAmt > 0.02f);
    spaceView.setAlpha (spaceAmt);
    spaceShown = spaceAmt > 0.5f;
    spectrumOn = roomFor && spaceAmt < 0.98f;
    chosenView.setVisible (spectrumOn);
    chosenView.setAlpha ((1.0f - spaceAmt) * gsslayout::ease (spectrumT));
    otherView.setVisible (false);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &stripA, &stripB, mixFader.get(), &match.button, &gainACaption, &gainA.slider,
                                                                        &gainBCaption, &gainB.slider })
    {
        c->setAlpha (1.0f - spaceAmt);
        c->setVisible (spaceAmt < 0.98f && ! spaceShown);
    }
    const auto ga = tr.gainA.toNearestInt(), gb = tr.gainB.toNearestInt();
    gainACaption.setBounds (ga.getX(), ga.getCentreY() - 10, 36, 20);
    gainA.slider.setBounds (ga.getX() + 38, ga.getCentreY() - 10, ga.getWidth() - 38, 20);
    gainBCaption.setBounds (gb.getX(), gb.getCentreY() - 10, 36, 20);
    gainB.slider.setBounds (gb.getX() + 38, gb.getCentreY() - 10, gb.getWidth() - 38, 20);
    match.button.setBounds (tr.match.toNearestInt().withSizeKeepingCentre (64, 20));
    // The spectrum's title row: its track's key, how it aligns, (A's file missing) relocate,
    // (B's) Clear. Only with the spectrum shown.
    const bool titleRow = spectrumOn && ! spaceShown;
    const int ty = chosenView.getY() + 5, right = chosenView.getRight();
    for (juce::Component* c : std::initializer_list<juce::Component*> { &sampleCaption, &sampleKey.box, &alignCaption, &align.box })
        c->setVisible (titleRow && ! showB);
    sampleCaption.setBounds (right - 342, ty, 76, 20);
    sampleKey.box.setBounds (right - 256, ty, 120, 20);
    alignCaption.setBounds (right - 134, ty, 44, 20);
    align.box.setBounds (right - 82, ty, 70, 20);
    relocate.setBounds (right - 446, ty - 2, 100, 24);
    if (! titleRow || showB)
        relocate.setVisible (false);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &sampleCaptionB, &sampleKeyB.box, &alignCaptionB, &alignB.box, &clearB })
        c->setVisible (titleRow && showB && bLoaded);
    sampleCaptionB.setBounds (right - 402, ty, 76, 20);
    sampleKeyB.box.setBounds (right - 316, ty, 120, 20);
    alignCaptionB.setBounds (right - 194, ty, 44, 20);
    alignB.box.setBounds (right - 142, ty, 70, 20);
    clearB.setBounds (right - 64, ty, 52, 20);
    loadB.setVisible (false);  // (an empty track's strip is clicked instead)
    // The pages: the shown one (and the one fading out), their sections stacked up from the bottom.
    for (int pg = 0; pg < 5; ++pg)
    {
        auto& container = pages[static_cast<std::size_t> (pg)];
        const float alpha = pg == page ? (pageFrom == page ? 1.0f : e) : pg == pageFrom ? 1.0f - e : 0.0f;
        container.setBounds (0, 0, juce::roundToInt (gsslayout::width), juce::roundToInt (gsslayout::height));  // (the bar's under them)
        container.setVisible (alpha > 0.002f);
        container.setAlpha (alpha);
        container.setInterceptsMouseClicks (false, pg == page);  // (the page fading out: not to be clicked through the new one)
        const auto sections = gsslayout::pageSections (pg, routesShownCount());
        const auto openness = opennessOf (pg);
        const auto tops = gsslayout::sectionTops (sections, openness);
        if (isSpace (pg))
        {
            // (SPACE's, FX's controls: beside the room, 2026-11-14)
            (pg == 3 ? spaceControls : fxControls)->setBounds (gsslayout::spaceSides().controls.toNearestInt());
            continue;
        }
        const auto list = sectionsOf (pg);
        for (std::size_t i = 0; i < list.size() && i < sections.size(); ++i)
        {
            list[i]->setBounds (0, juce::roundToInt (tops[i]), 1200, juce::roundToInt (sections[i].at (openness[i])));
            list[i]->setBodyHeight (juce::roundToInt (sections[i].open));
            list[i]->setOpenness (sections[i].folded > 0.0f ? gsslayout::ease (openness[i]) : 1.0f);
        }
    }
    if (simple)
        layoutSimple();  // (the simple mode: the same parts, laid out its own way; no page shown)
    // Folded layers: their M / S on the header line.
    const float folded = 1.0f - gsslayout::ease (folds[0].t);
    // (2026-11-25: the layers' window in their header while they are open; folded, their lamps are there)
    for (juce::Component* c : std::initializer_list<juce::Component*> { &layersLowCaption, &layersLowOff.slider, &layersHighCaption, &layersHighOff.slider })
    {
        c->setVisible (! classicShown && folded < 0.5f);
        c->setAlpha (1.0f - folded);
    }
    for (int k = 0; k < GssAudioProcessor::layerControls; ++k)
    {
        const int cx = juce::roundToInt (foldedLampsX + static_cast<float> (k) * foldedLampsStep);
        for (auto* tg : { &foldedMute[static_cast<std::size_t> (k)], &foldedSolo[static_cast<std::size_t> (k)] })
        {
            tg->button.setVisible (folded > 0.5f && ! curvesShown && k < sampleLayers());
            tg->button.setAlpha (folded);
        }
        foldedMute[static_cast<std::size_t> (k)].button.setBounds (cx + 26, 0, 16, 20);
        foldedSolo[static_cast<std::size_t> (k)].button.setBounds (cx + 46, 0, 16, 20);
    }
}

void GssAudioProcessorEditor::Content::placeBandsCaption()
{
    if (layersSec == nullptr)
        return;
    const int textWidth = bandsCaption.isVisible()
                              ? juce::roundToInt (juce::GlyphArrangement::getStringWidth (bandsCaption.getFont(), bandsCaption.getText())) + 8
                              : 0;
    bandsCaption.setBounds (layersHeaderEnd, 0, std::max (1, textWidth), 20);
    layersSec->heads.front().hairFrom = static_cast<float> (layersHeaderEnd + (textWidth > 0 ? textWidth + 14 : 0));
    layersSec->repaint();
}

gssui::SampleView::Bands GssAudioProcessorEditor::Content::bandsOf (const GssAudioProcessor::Overview* o) const
{
    gssui::SampleView::Bands b;
    b.classic = classicShown;
    const auto c = gss::classicBands (processor.valueHeard ("shape"), o != nullptr ? o->sampleRate : 48000.0);
    b.semitones = c.semitones;
    b.count = c.count;
    return b;
}

std::vector<Section*> GssAudioProcessorEditor::Content::sectionsOf (int pg) const
{
    switch (pg)
    {
        case 0: return { coreSec.get(), harmonySec.get(), vcoreSec.get(), layersSec.get(), grainSec.get() };
        case 1: return {};  // (2026-11-30: VOICE taken apart)
        case 2: return { mcoreSec.get(), matrixSec.get() };
        default: return {};  // (SPACE, FX: their controls, not sections)
    }
}

std::vector<float> GssAudioProcessorEditor::Content::opennessOf (int pg) const
{
    if (isSpace (pg))
        return { 1.0f };
    std::vector<float> o;
    for (const int f : foldsOf (pg))
        o.push_back (f < 0 ? 1.0f : folds[static_cast<std::size_t> (f)].t);
    return o;
}

juce::String GssAudioProcessorEditor::Content::layersHeaderSaid() const
{
    juce::String said = bandsCaption.isVisible() ? bandsCaption.getText() : juce::String();
    if (! layersCount.isEnabled() && ! splitAgain.isEnabled())
        said += " dimmed";
    return said.trim();
}

void GssAudioProcessorEditor::Content::layoutBodies()
{
    if (coreSec == nullptr)
        return;
    // The main row (2026-11-14, docs/art/main_compact.html: the knobs 66 px apart, a name's and a
    // value's line under each ring; rings at y 62, radius 17; Shape and Follow 28).
    const float ky = 62.0f;
    const int line = Knob::lineHeight;
    Knob* playhead[] { &position, &speed, &spray, &protect };
    for (int i = 0; i < 4; ++i)
        playhead[i]->placeRing (57.0f + 66.0f * static_cast<float> (i), ky, 17.0f, line, 66);
    playheadSeg->setBounds (300, 34, 92, 63);
    runFree.button.setBounds (300, 100, 92, 20);
    // (2026-11-26: On hits and Loop, switches, in a row under the playhead's knobs; the modes a column
    // of choices of their own)
    onHits.button.setBounds (28, 121, 92, 20);
    loop.button.setBounds (128, 121, 92, 20);
    chordTag.setBounds (770, 121, 64, 20);  // (2026-11-26: under Snap, where it pulls to while To chord is on)
    shape.placeRing (456.0f, 68.0f, 28.0f, 0, 104);
    noiseTune.placeRing (572.0f, 68.0f, 28.0f, 0, 104);
    // (each one's two ends under it, a little past its heading's ends)
    vertical.setBounds (399, 124, 54, 16);
    horizontal.setBounds (449, 124, 64, 16);
    stayLabel.setBounds (530, 124, 40, 16);
    moveLabel.setBounds (574, 124, 40, 16);
    // (Velocity with the envelope since 2026-11-07: it is the note's level, not the grains')
    Knob* grains[] { &density, &length, &snap };
    Knob* envelope[] { &attack, &decay, &sustain, &release, &velocity };
    for (int i = 0; i < 3; ++i)
        grains[i]->placeRing (669.0f + 66.0f * static_cast<float> (i), ky, 17.0f, line, i == 0 ? 74 : 66);
    for (int i = 0; i < 5; ++i)
        envelope[i]->placeRing (879.0f + 66.0f * static_cast<float> (i), ky, 17.0f, line, 66);
    envelopeLine.setBounds (850, 118, 322, 26);  // (2026-11-30: under the five, where the playhead has On hits and Loop)
    // Layers: the header's controls; the table (a row a thing, a column a layer), the three knobs
    // of what each note draws apart beside it; or the curves.
    layerModeSeg->setBounds (120, 0, layerModeSeg->preferredWidth(), 20);
    const int afterMode = 120 + layerModeSeg->preferredWidth() + 18;
    layersCaption.setBounds (afterMode, 0, textWidth ("Layers") + 2, 20);
    layersCount.setBounds (layersCaption.getRight() + 6, 0, 76, 20);
    splitAgain.setBounds (layersCount.getRight() + 10, 0, textWidth (splitAgain.getButtonText()) + 26, 20);
    layersHeaderEnd = splitAgain.getRight() + 12;
    // (the layers' window: Modern's; shown while the layers are open, layoutAll)
    if (! classicShown)
    {
        layersLowCaption.setBounds (splitAgain.getRight() + 16, 0, textWidth ("Low off") + 2, 20);
        layersLowOff.slider.setBounds (layersLowCaption.getRight() + 6, 0, 64, 20);
        layersHighCaption.setBounds (layersLowOff.slider.getRight() + 12, 0, textWidth ("High off") + 2, 20);
        layersHighOff.slider.setBounds (layersHighCaption.getRight() + 6, 0, 64, 20);
        layersHeaderEnd = layersHighOff.slider.getRight() + 12;
    }
    placeBandsCaption();
    for (int r = 0; r < static_cast<int> (layerRows.size()); ++r)
        layerRows[static_cast<std::size_t> (r)].setBounds (24, layerRowY + layerRowStep * r, layerTableX - 28, 20);
    for (int k = 0; k < GssAudioProcessor::layerControls; ++k)
    {
        auto& c = columns[static_cast<std::size_t> (k)];
        const int x = layerTableX + layerColumnStep * k;
        // (its head: the lamp left of its number, M and S; its foot: Freeze's lamp under the head's)
        c.title.setBounds (x + 18, layerHeadY, 16, 20);
        c.mute.button.setBounds (x + 40, layerHeadY, 16, 20);
        c.solo.button.setBounds (x + 60, layerHeadY, 16, 20);
        Bar* cells[] { &c.offset, &c.speed, &c.spray, &c.volume, &c.mixB };
        for (int r = 0; r < 5; ++r)
            cells[r]->slider.setBounds (x, layerRowY + layerRowStep * r, layerColumnStep - 4, 20);
        c.freeze.button.setBounds (x + 2, layerRowY + layerRowStep * 5, 24, 20);
    }
    randomCaption.setBounds (980, 32, 196, 16);
    Knob* randoms[] { &randomOffset, &randomSpeed, &randomSpray };
    for (int i = 0; i < 3; ++i)
        randoms[i]->placeRing (1013.0f + 66.0f * static_cast<float> (i), 80.0f, 14.0f, line, 66);
    dice.setBounds (980, 152, textWidth (dice.getButtonText()) + 26, 24);
    reset.setBounds (dice.getRight() + 8, 152, textWidth (reset.getButtonText()) + 26, 24);
    for (int i = 0; i < gss::PlayheadCurves::count; ++i)
        curveTabs[static_cast<std::size_t> (i)].setBounds (24, 30 + i * 26, 80, 24);
    curveView.setBounds (120, 30, 820, 168);
    curveTilt.placeRing (1002.0f, 72.0f, 17.0f, line, 72);
    curveBend.placeRing (1086.0f, 72.0f, 17.0f, line, 72);
    clearPoints.setBounds (966, 130, textWidth (clearPoints.getButtonText()) + 26, 24);
    curveHint.setBounds (966, 158, 210, 46);
    // Each grain: the envelope's choice in the header, its seven knobs across the body.
    grainSeg->setBounds (164, 0, grainSeg->preferredWidth(), 20);
    grainSec->heads.front().hairFrom = static_cast<float> (grainSeg->getRight() + 14);
    // (2026-11-30: the knobs closer, the grain's window at their left; Total random and Timing first, from VOICE)
    Knob* each[] { &randomAmount, &onsetRandom, &skew, &skewRandom, &lengthRandom, &volumeRandom, &panRandom, &reverse, &octave };
    for (int i = 0; i < 9; ++i)
        each[i]->placeRing (356.0f + 96.0f * static_cast<float> (i), 60.0f, 16.0f, line, 88);  // (the last's name ends by 1170)
    grainGlimpse.setBounds (24, 30, 276, 80);
    // MAIN's macros: eight cells across, each its knob, its name and its value beside it.
    for (int k = 0; k < gssmod::numMacros; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        const int x = 24 + 144 * k;
        mainMacros[i].slider.getProperties().set ("gssLabelGap", 0);
        mainMacros[i].slider.setBounds (x + 2, 27, 40, 38);
        mainMacros[i].label.setBounds (x + 48, 30, 92, 16);
        mainMacroValue[i].setBounds (x + 48, 46, 92, 16);
    }
    // Voice: the filter (its type in the header), the voice, the randoms.
    // TONE (2026-11-30): its filter's kind in the header; tonal / noise, the filter's four, the width.
    filterType.box.setBounds (110, 0, 112, 20);
    vcoreSec->heads.front().hairFrom = static_cast<float> (filterType.box.getRight() + 14);
    balance.placeRing (96.0f, 60.0f, 16.0f, line, 96);
    Knob* filter[] { &filterCutoff, &filterResonance, &filterKeyTrack, &filterVelocity };
    for (int i = 0; i < 4; ++i)
        filter[i]->placeRing (300.0f + 96.0f * static_cast<float> (i), 60.0f, 16.0f, line, 90);
    width.placeRing (760.0f, 60.0f, 16.0f, line, 90);
    freezeOnRelease.button.setBounds (300, 121, 92, 20);
    // (each grain's header, at its right: the pitch's random steps, the fixed seed)
    fixedSeed.button.setBounds (1176 - (textWidth (fixedSeed.button.getButtonText()) + 12), 0, textWidth (fixedSeed.button.getButtonText()) + 12, 20);
    pitchSteps.setBounds (fixedSeed.button.getX() - 24 - 84, 0, 84, 20);
    pitchCaption.setBounds (pitchSteps.getX() - 6 - (textWidth (pitchCaption.getText()) + 2), 0, textWidth (pitchCaption.getText()) + 2, 20);
    grainSec->heads.front().end = static_cast<float> (pitchCaption.getX() - 14);
    // HARMONY (2026-11-26, docs/art/harmony_main.html): the chord in | snap | pitch bend.
    harmonyCaps[0].setBounds (46, 30, 200, 16);
    chordInput.box.setBounds (46, 50, 86, 20);
    chordUsing.setBounds (144, 50, 316, 20);
    chordDots.setBounds (40, 78, 324, 30);
    harmonyCaps[1].setBounds (494, 30, 120, 16);
    snapChord.button.setBounds (494, 54, 100, 20);
    snapSpeed.placeRing (652.0f, 60.0f, 16.0f, line, 80);
    harmonyCaps[2].setBounds (914, 30, 160, 16);
    bendSteps.button.setBounds (914, 54, 150, 20);
    bendRange.placeRing (1114.0f, 60.0f, 16.0f, line, 80);
    // Tempo sync.
    const auto beside = [this] (juce::Button& toggle, int x, juce::Label& before, juce::Component& box, int boxWidth, juce::Label* after) {
        constexpr int y = 118;  // (2026-11-30: VOICE's second row, under its knobs)
        toggle.setBounds (x, y, textWidth (toggle.getButtonText()) + 8, 20);
        before.setBounds (toggle.getRight() + 10, y, textWidth (before.getText()) + 2, 20);
        box.setBounds (before.getRight() + 6, y, boxWidth, 20);
        if (after != nullptr)
            after->setBounds (box.getRight() + 4, y, textWidth (after->getText()) + 2, 20);
    };
    beside (speedSync.button, 24, sampleEqCaption, speedBars, 76, &barsCaption);
    beside (densitySync.button, 420, grainEveryCaption, densityNote.box, 70, nullptr);
    beside (beatJump.button, 800, everyCaption, jumpBeats, 108, nullptr);  // (2026-11-23: its steps named, "1/8", "4 beats")
    beatsCaption.setVisible (false);
    // Mod: the LFOs (a column each), the envelopes (a row each).
    for (int k = 0; k < gssmod::numLfos; ++k)
    {
        auto& l = lfoUi[static_cast<std::size_t> (k)];
        const int x = 24 + k * 182;
        l.title.setBounds (x, 32, 46, 20);
        l.shape.box.setBounds (x + 50, 32, 116, 20);
        l.rate.placeRing (static_cast<float> (x) + 30.0f, 90.0f, 17.0f, line, 60);
        l.beat.placeRing (static_cast<float> (x) + 30.0f, 90.0f, 17.0f, line, 60);
        // (which of the two shows, set here too: placeRing showed both labels)
        l.syncShown = l.sync.button.getToggleState() ? 1 : 0;
        l.rate.slider.setVisible (l.syncShown == 0);
        l.rate.label.setVisible (l.syncShown == 0);
        l.beat.slider.setVisible (l.syncShown == 1);
        l.beat.label.setVisible (l.syncShown == 1);
        // (2026-11-28: Drunk under Retrigger; the three a little closer)
        l.sync.button.setBounds (x + 70, 62, 40, 20);
        l.retrigger.button.setBounds (x + 70, 86, 90, 20);
        l.drunk.button.setBounds (x + 70, 110, 60, 20);
    }
    for (int k = 0; k < gssmod::numEnvelopes; ++k)
    {
        auto& e = envUi[static_cast<std::size_t> (k)];
        const float y = 58.0f + 62.0f * static_cast<float> (k);
        e.title.setBounds (784, juce::roundToInt (y) - 10, 50, 20);
        for (int i = 0; i < 4; ++i)
            e.knobs[static_cast<std::size_t> (i)].placeRing (872.0f + 76.0f * static_cast<float> (i), y, 13.0f, line, 72);
    }
    layoutMacroBar();
    // The routes in use, a row each (2026-11-18, docs/art/mod_assign.html: a list; they are made with a
    // source's plus key, EditorRoutes.cpp): its lamp, its source, an arrow, its target, how far, a cross.
    const auto used = usedRoutes();
    for (int k = 0; k < gssmod::numSlots; ++k)
        for (auto* c : routeRowParts (k))
            c->setVisible (false);
    addRoute.setVisible (false);
    // (2026-11-14: in columns of as many rows as leave the tracks their strips, Layout.h; a column's
    // parts share its width; the depth's value beside it while there are one or two columns)
    const auto grid = gsslayout::routesLayout (static_cast<int> (used.size()));
    constexpr int between = 24, lampW = 18, arrowW = 16, removeW = 20, space = 6;
    const int columnW = (1152 - (grid.columns - 1) * between) / grid.columns;
    const int rest = columnW - lampW - arrowW - removeW - 5 * space;
    const bool wide = grid.columns <= 2;
    const int sourceW = wide ? std::min (96, juce::roundToInt (static_cast<float> (rest) * 0.2f)) : 62;
    const int targetW = wide ? std::min (190, juce::roundToInt (static_cast<float> (rest) * 0.32f)) : std::max (40, rest - sourceW - 44);
    const int depthW = std::min (520, rest - sourceW - targetW);
    const auto cellAt = [&] (int i) { return juce::Point<int> (24 + (i / grid.rows) * (columnW + between), 36 + (i % grid.rows) * 28); };
    for (std::size_t i = 0; i < used.size(); ++i)
    {
        const int k = used[i];
        const auto slot = static_cast<std::size_t> (k);
        auto& s = slotUi[slot];
        const auto at = cellAt (static_cast<int> (i));
        int x = at.x;
        const auto next = [&] (juce::Component& c, int w) {
            c.setBounds (x, at.y, w, 20);
            c.setVisible (true);
            x += w + space;
        };
        next (routeOnKey[slot], lampW);
        next (routeSource[slot], sourceW);
        next (routeArrow[slot], arrowW);
        next (routeTarget[slot], targetW);
        // (2026-11-28: the two ends, dragged; their numbers beside them while there is room)
        s.range.withText = wide;
        next (s.range, depthW);
        s.range.repaint();
        removeRoute[slot].setBounds (at.x + columnW - removeW, at.y, removeW, 20);
        removeRoute[slot].setVisible (true);
    }
    routesHint.setBounds (24, 36, 1100, 20);
    routesHint.setVisible (used.empty());
    layoutMacros();
    layoutRoutes();
}

namespace
{
juce::String pcName (int pc)
{
    static const char* const names[] { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return pc >= 0 && pc < 12 ? juce::String (names[pc]) : juce::String();
}

juce::String pcsNames (std::uint16_t pcs)
{
    juce::StringArray n;
    for (int pc = 0; pc < 12; ++pc)
        if (((pcs >> pc) & 1u) != 0u)
            n.add (pcName (pc));
    return n.joinIntoString (" ");
}
} // namespace

juce::String GssAudioProcessorEditor::Content::harmonySaid() const
{
    // (folded, its header: where the chord comes from, what it is now, where Snap pulls, Tune noise)
    const bool channel = chordInput.box.getSelectedItemIndex() > 0;
    const auto chord = channel ? processor.chordShown() : static_cast<std::uint16_t> (0);
    juce::StringArray parts;
    parts.add (channel ? chordInput.box.getText() + "  " + (chord != 0 ? pcsNames (chord) : juce::String ("nothing sent")) : juce::String ("chord in off"));
    parts.add (snapChord.button.getToggleState() ? "to chord" : "to key");
    if (noiseTune.slider.getValue() > 0.05)
        parts.add ("tune noise " + juce::String (juce::roundToInt (noiseTune.slider.getValue())) + " %");
    return parts.joinIntoString (juce::String (juce::CharPointer_UTF8 ("  \xc2\xb7  ")));
}

void GssAudioProcessorEditor::Content::refreshHarmony()
{
    if (harmonySec == nullptr)
        return;
    const bool channel = chordInput.box.getSelectedItemIndex() > 0;
    const bool toChord = snapChord.button.getToggleState();
    const auto chord = channel ? processor.chordShown() : static_cast<std::uint16_t> (0);
    const int played = processor.noteShown();
    gss::Key k;
    k.rootPc = std::clamp (juce::roundToInt (processor.getState().getRawParameterValue ("keyRoot")->load()), 0, 11);
    k.mode = static_cast<gss::Mode> (std::clamp (juce::roundToInt (processor.getState().getRawParameterValue ("keyMode")->load()), 0, 5));
    chordDots.show (chord, played, gss::noisetune::scalePcs (k));
    // (beside the channel: what is used now)
    const juce::String keyName = key.box.getText() + " " + mode.box.getText().toLowerCase();
    juce::String said;
    if (! channel)
        said = "Off: the key's notes (" + keyName + ")";
    else if (! toChord)
        said = "To chord off: Snap pulls to the key (" + keyName + ")";
    else if (chord == 0)
        said = "Nothing on " + chordInput.box.getText() + " yet: the key (" + keyName + ")";
    else
        said = "Using " + pcsNames (chord) + (played >= 0 && ((chord >> played) & 1u) == 0u ? " + " + pcName (played) + " played" : juce::String());
    if (chordUsing.getText() != said)
        chordUsing.setText (said, juce::dontSendNotification);
    chordTag.setVisible (toChord);
    chordTag.setLit (chord != 0);
    if (const auto header = harmonySaid(); header != harmonyShown)
    {
        harmonyShown = header;
        harmonySec->repaint();
    }
}

std::vector<juce::Component*> GssAudioProcessorEditor::Content::routeRowParts (int k)
{
    const auto i = static_cast<std::size_t> (k);
    auto& s = slotUi[i];
    return { &routeOnKey[i], &routeSource[i], &routeArrow[i], &routeTarget[i], &s.depth.slider, &s.range, &removeRoute[i], &s.number, &s.source.box, &s.target.box };
}
