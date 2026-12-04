// GssAudioProcessorEditor::Content: the content following the processor every frame (animation, controls, room parameters) (split from PluginEditor.cpp, 2026-11-09).

#include "plugin/EditorContent.h"

void GssAudioProcessorEditor::Content::animate()
{
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    // (not on the screen: at once, nothing to see moving)
    const auto dt = ! isShowing() ? 10.0f : static_cast<float> (lastAnimate > 0.0 ? std::clamp (now - lastAnimate, 0.0, 0.1) : 0.0);
    lastAnimate = now;
    bool moving = false;
    const auto toward = [&] (float& t, bool on) {
        const float next = std::clamp (t + (on ? 1.0f : -1.0f) * dt / gsslayout::animationSeconds, 0.0f, 1.0f);
        moving = moving || next != t;
        t = next;
    };
    for (auto& f : folds)
        toward (f.t, f.open);
    toward (spectrumT, spectrumWanted());
    toward (pageT, true);
    if (pageT >= 1.0f)
        pageFrom = page;
    if (moving)
        layoutAll();
    animateLayers (now, dt);
}

void GssAudioProcessorEditor::Content::animateLayers (double now, float dt)
{
    const bool atOnce = ! isShowing();
    const auto fade = [&] (float& alpha, bool on, int k, double since) {
        if (on && ! atOnce && now - since < 0.06 * k)
            return;  // (its turn not yet)
        alpha = std::clamp (alpha + (on ? 1.0f : -1.0f) * dt / gsslayout::animationSeconds, 0.0f, 1.0f);
    };
    for (std::size_t s = 0; s < 2; ++s)
    {
        const auto& o = shownOverview[s];
        const int n = o != nullptr ? std::clamp (o->layers, 0, gssvis::Scene::maxRails) : 0;
        if (n != railCount[s])
        {
            railCount[s] = n;
            railsSince[s] = now;
        }
        const bool ranged = o != nullptr && o->layerLowNote.size() >= static_cast<std::size_t> (n) && o->layerHighNote.size() == o->layerLowNote.size();
        for (int k = 0; k < gssvis::Scene::maxRails; ++k)
        {
            auto& r = railsShown[s][static_cast<std::size_t> (k)];
            const bool on = k < n;
            if (on)
            {
                r.low = ranged ? o->layerLowNote[static_cast<std::size_t> (k)] : gssvis::noteBottom;
                r.high = ranged ? o->layerHighNote[static_cast<std::size_t> (k)] : gssvis::noteTop;
                r.light = gssvis::layerLight (k, n);
                const float x = gsslayout::railX (k, n);
                r.x = r.alpha <= 0.0f || atOnce ? x : r.x + (x - r.x) * std::min (1.0f, dt / 0.12f);
            }
            fade (r.alpha, on, k, railsSince[s]);
        }
    }
    const int lamps = sampleLayers();
    if (lamps != lampCount)
    {
        lampCount = lamps;
        lampsSince = now;
    }
    for (int k = 0; k < GssAudioProcessor::layerControls; ++k)
        fade (lampAlpha[static_cast<std::size_t> (k)], k < lamps, k, lampsSince);
    // Classic's rungs fading in (or out back to Modern's rails).
    rungsAlpha = atOnce ? (classicShown ? 1.0f : 0.0f)
                        : std::clamp (rungsAlpha + (classicShown ? 1.0f : -1.0f) * dt / gsslayout::animationSeconds, 0.0f, 1.0f);
}

void GssAudioProcessorEditor::Content::refresh()
{
    if (coreSec == nullptr)
        return;  // (still being made: arrange() refreshes once it is)
    const auto s = processor.getStatus();
    bLoaded = processor.hasSample (GssAudioProcessor::slotB);
    animate();
    {
        const auto used = usedRoutes();
        if (static_cast<int> (used.size()) != routesShown || used != lastRoutes)
        {
            routesShown = static_cast<int> (used.size());
            lastRoutes = used;
            layoutBodies();
            layoutAll();
        }
    }
    refreshHarmony();  // (2026-11-26: the chord coming in, what it is used as)
    for (auto& e : envUi)
        for (auto& k : e.knobs)
            k.showValueWhileHot();
    // An LFO's Rate: in Hz, or with Sync its note value (the same place, one at a time). (2026-11-28:
    // Drunk only on a random shape, dimmed on the others.)
    for (auto& l : lfoUi)
        if (const int random = gssmod::randomShape (static_cast<gssmod::LfoShape> (l.shape.box.getSelectedItemIndex())) ? 1 : 0; random != l.randomShown)
        {
            l.randomShown = random;
            l.drunk.button.setEnabled (random == 1);
            l.drunk.button.setAlpha (random == 1 ? 1.0f : 0.4f);
        }
    for (auto& l : lfoUi)
        if (const int synced = l.sync.button.getToggleState() ? 1 : 0; synced != l.syncShown)
        {
            l.syncShown = synced;
            l.rate.slider.setVisible (synced == 0);
            l.beat.slider.setVisible (synced == 1);
            l.rate.label.setVisible (synced == 0);
            l.beat.label.setVisible (synced == 1);
        }
    const bool showB = view == GssAudioProcessor::slotB;
    const bool busy = showB ? s.busyB : s.busyA;
    const juce::String text = showB ? (s.textB.isNotEmpty() ? s.textB : juce::String ("No sample B")) : s.text;
    status.setText (text, juce::dontSendNotification);
    load.setEnabled (! busy);
    relocate.setVisible (! spaceShown && spectrumOn && ! showB && ! busy && text.contains ("the file is missing"));
    juce::ignoreUnused (showB);
    // (Relocate sits in A's title row, left of its key: the title and the problem stop before it)
    sample.setTitleInset (relocate.isVisible() ? 456 : 420);
    sample.setStatus (s.text, s.busyA, s.problem);
    sampleB.setStatus (s.textB, s.busyB, s.problemB);
    // (an empty track's strip says what is wrong with it: a file that is missing too)
    stripA.setStatus (s.text, s.busyA, s.problem.isNotEmpty() ? s.problem : s.text.contains ("the file is missing") ? s.text : juce::String());
    stripB.setStatus (s.textB, s.busyB, s.problemB);
    stripA.setChosen (spectrumOn && view == GssAudioProcessor::slotA);
    stripB.setChosen (spectrumOn && view == GssAudioProcessor::slotB);
    busyShown = { s.busyA, s.busyB };
    // The tracks: each window its track's samples' clips on the shared timeline (the timeline
    // only grows while a clip is dragged, so it does not slide away under the mouse); each
    // window's own overview its track's first sample's.
    const auto t = tracks();
    const std::array<std::shared_ptr<const GssAudioProcessor::Overview>, 2> overviews { t.first[0] >= 0 ? t.overview[static_cast<std::size_t> (t.first[0])] : nullptr,
                                                                                       t.first[1] >= 0 ? t.overview[static_cast<std::size_t> (t.first[1])] : nullptr };
    sample.setOverview (overviews[0]);
    sampleB.setOverview (overviews[1]);
    {
        shownOverview = overviews;
        for (int track = 0; track < 2; ++track)
        {
            gssui::SampleView::Track view;
            if (t.first[static_cast<std::size_t> (track)] >= 0)
            {
                view.timeline = t.timeline;
                for (int s = track; s < GssAudioProcessor::numSlots; s += 2)
                {
                    const auto i = static_cast<std::size_t> (s);
                    if (! t.has[i])
                        continue;
                    auto& p = view.pieces[static_cast<std::size_t> (GssAudioProcessor::pieceOf (s))];
                    p.has = true;
                    p.place = t.place[i];
                    p.seconds = t.overview[i]->seconds;
                    p.name = t.overview[i]->name;
                    p.overview = t.overview[i];
                }
                // (every other clip's ends, either track: where a dragged clip snaps)
                for (int s = 0; s < GssAudioProcessor::numSlots && view.numEdges + 2 <= static_cast<int> (view.edges.size()); ++s)
                    if (t.has[static_cast<std::size_t> (s)])
                    {
                        view.edges[static_cast<std::size_t> (view.numEdges++)] = t.place[static_cast<std::size_t> (s)].start;
                        view.edges[static_cast<std::size_t> (view.numEdges++)] = t.place[static_cast<std::size_t> (s)].end;
                    }
            }
            (track == 0 ? sample : sampleB).setTrack (view);
            (track == 0 ? stripA : stripB).setTrack (view);
        }
    }
    const bool withB = overviews[1] != nullptr || s.busyB;
    if (withB != bShown)
    {
        bShown = withB;
        layoutAll();
        repaint();
    }
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const float position = processor.valueHeard ("position") / 100.0f;  // (as heard: a macro may hold it)
    shownOverview = overviews;  // (every tick: the first GPU scene has them too)
    // The playheads: the software view's. GPU mode: the GL thread's, at each frame (LiveLight;
    // the snapshot has one reader at a time).
    if (! gpu)
    {
        const auto shown = gssvis::shownPlayheads (processor.getPlayheads(), overviews[0].get(), overviews[1].get(), now);
        for (int slot = 0; slot < 2; ++slot)
        {
            const auto& o = overviews[static_cast<std::size_t> (slot)];
            (slot == 0 ? sample : sampleB).setPlayheads (shown[static_cast<std::size_t> (slot)], position * (o != nullptr ? o->seconds : 0.0));
        }
    }
    // The tracks' strips (2026-11-21, docs/art/strip_grains.html): the main playhead's line, each
    // layer's tick and what sounds, from the strips' own copy of the playheads and of the particles
    // (this thread's on both views: the windows' is the GL thread's while it draws them). No note
    // once the host has stopped calling the audio (as the windows').
    {
        auto heads = processor.getStripPlayheads();
        if (heads.stamp > 0.0 && now - heads.stamp > 0.3)
            heads.layers = heads.bands = 0;
        const double stripPlayhead = heads.layers > 0 ? heads.main : -1.0;
        refreshGlimpses (heads, now);  // (2026-11-30: ENVELOPE's line, EACH GRAIN's window)
        for (int i = 0; i < 4; ++i)  // (at most four bufferfuls a tick)
        {
            const int n = processor.takeStripParticles (particles.data(), static_cast<int> (particles.size()));
            stripA.addGrains (particles.data(), n, now);
            stripB.addGrains (particles.data(), n, now);
            if (n < static_cast<int> (particles.size()))
                break;
        }
        // (2026-11-23) where Position on hits starts each track: Position as heard, on the timeline
        const bool onHits = processor.getState().getRawParameterValue ("positionHits")->load() > 0.5f;
        for (auto* strip : { &stripA, &stripB })
        {
            strip->setHits (onHits, position * strip->track().timeline);
            strip->setPlayhead (stripPlayhead);
            strip->setSounding (heads);
            strip->advance (now);
        }
    }
    static const char* names[12] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const juce::String note = juce::String (names[(auditionNote() % 12 + 12) % 12]) + juce::String (auditionNote() / 12 - 1);
    const juce::String shownNote = auditioning && pressedNote >= 0
                                       ? juce::String (names[pressedNote % 12]) + juce::String (pressedNote / 12 - 1)
                                       : note;  // (the note sounding, if the key changed while pressed)
    sample.setAudition (shownNote, position);
    sampleB.setAudition (shownNote, position);
    // A press whose release never came (another component took the mouse, a dialog opened):
    // released now, so no note keeps sounding and no gesture stays open.
    if (auditioning && (sample.pressed() || sampleB.pressed()) && ! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
    {
        sample.cancelPress();
        sampleB.cancelPress();
        releaseWindow();
    }
    for (int i = 0; i < 4 && ! gpu; ++i)  // (at most four bufferfuls a tick; GPU: the GL thread takes them)
    {
        const int n = processor.takeParticles (particles.data(), static_cast<int> (particles.size()));
        sample.addParticles (particles.data(), n, now);
        sampleB.addParticles (particles.data(), n, now);
        if (n < static_cast<int> (particles.size()))
            break;
    }
    const auto layered = processor.getOverview (GssAudioProcessor::slotA);  // (the columns are A's layers)
    const int layers = layered != nullptr && layered->layers > 0 ? layered->layers : 6;
    if (layers != layersShown)
    {
        layersShown = layers;
        for (int k = 0; k < GssAudioProcessor::layerControls; ++k)
        {
            auto& c = columns[static_cast<std::size_t> (k)];
            const auto colour = gssui::colours::layer (k, layers);
            for (Bar* cell : { &c.offset, &c.speed, &c.spray, &c.volume, &c.mixB })
            {
                cell->slider.setColour (juce::Slider::trackColourId, colour.withAlpha (0.8f));
                cell->slider.setColour (juce::Slider::thumbColourId, colour);
            }
            for (Toggle* t : { &c.freeze, &c.mute, &c.solo })
                t->button.setColour (juce::ToggleButton::tickColourId, colour);
        }
        repaint();
    }
    for (int k = 0; k < GssAudioProcessor::layerControls; ++k)
    {
        auto& c = columns[static_cast<std::size_t> (k)];
        const bool active = k < layers;
        for (Bar* cell : { &c.offset, &c.speed, &c.spray, &c.volume, &c.mixB })
            cell->slider.setEnabled (active);
        for (Toggle* t : { &c.freeze, &c.mute, &c.solo })
            t->button.setEnabled (active);
        c.title.setAlpha (active ? 1.0f : 0.35f);
    }
    // The layers' header (its numbers, the software view's lamps) as the mute / solo state is.
    {
        std::array<bool, gssvis::Scene::maxRails> silent {}, soloed {};
        layerStates (layersShown, silent, soloed);
        std::uint32_t state = static_cast<std::uint32_t> (sampleLayers()) | (gpu ? 0x80000000u : 0u);
        for (int k = 0; k < GssAudioProcessor::layerControls; ++k)
            state |= (silent[static_cast<std::size_t> (k)] ? 1u << (8 + k) : 0u) | (soloed[static_cast<std::size_t> (k)] ? 1u << (16 + k) : 0u);
        if (state != layerStatePainted && layersSec != nullptr)
        {
            layerStatePainted = state;
            layersSec->repaint();
        }
    }
    // Classic, or more layers than have controls: the curves instead of the columns.
    const bool classic = processor.getState().getRawParameterValue ("layerMode")->load() > 0.5f;
    const bool curves = classic || layers > GssAudioProcessor::layerControls;
    if (curves != curvesShown || classic != classicShown)
    {
        curvesShown = curves;
        classicShown = classic;
        randomCaption.setVisible (! curves);
        for (juce::Component* c : std::initializer_list<juce::Component*> { &randomOffset.slider, &randomOffset.label, &randomSpeed.slider, &randomSpeed.label,
                                                                            &randomSpray.slider, &randomSpray.label, &dice, &reset })
            c->setVisible (! curves);
        // (Classic: the layers' count and a new split change nothing heard)
        layersCaption.setAlpha (classic ? 0.4f : 1.0f);
        layersCount.setEnabled (! classic);
        splitAgain.setEnabled (! classic);
        bandsCaption.setVisible (classic);
        for (juce::Component* c : std::initializer_list<juce::Component*> { &layersLowCaption, &layersLowOff.slider, &layersHighCaption, &layersHighOff.slider })
            c->setVisible (! classic);  // (2026-11-25: the layers' window, Modern's)
        layoutAll();
        placeBandsCaption();
        layersSec->repaint();
    }
    // Classic's bands as Shape sets them: the windows' titles and strips, the curves' axis,
    // the header's words.
    {
        const auto bandsA = bandsOf (overviews[0].get());
        sample.setBands (bandsA);
        sampleB.setBands (bandsOf (overviews[1].get()));
        curveView.setBands (classic ? bandsA.count : 0, bandsA.semitones);
        if (classic)
        {
            const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
            const juce::String said = (bandsA.count <= 1 ? juce::String ("Bands by frequency") + dot + "1, the whole sound"
                                                         : juce::String ("Bands by frequency") + dot + juce::String (bandsA.count) + juce::String (juce::CharPointer_UTF8 (" \xc3\x97 ")) + gssui::semitonesText (bandsA.semitones) + " st")
                                      + dot + "Shape sets it";
            if (said != bandsCaption.getText())
            {
                bandsCaption.setText (said, juce::dontSendNotification);
                placeBandsCaption();
            }
        }
    }
    const bool onMain = true;  // (stage 4: the page's container shows or hides it all)
    {
        // (every time: controls attached after a refresh show themselves again)
        for (int k = 0; k < GssAudioProcessor::layerControls; ++k)
        {
            auto& c = columns[static_cast<std::size_t> (k)];
            for (juce::Component* part : std::initializer_list<juce::Component*> { &c.title, &c.offset.slider, &c.speed.slider, &c.spray.slider, &c.volume.slider,
                                                                                   &c.freeze.button, &c.mute.button, &c.solo.button, &c.mixB.slider })
                part->setVisible (onMain && ! curves);
        }
        for (auto& row : layerRows)
            row.setVisible (onMain && ! curves);
        for (auto& tab : curveTabs)
            tab.setVisible (onMain && curves);
        for (juce::Component* part : std::initializer_list<juce::Component*> { &curveView, &clearPoints, &curveHint, &curveTilt.slider,
                                                                               &curveTilt.label, &curveBend.slider, &curveBend.label })
            part->setVisible (onMain && curves);
    }
    if (curves)
    {
        static const char* meanings[] { "Offset: up heard later, down earlier (up to 2 s)", "Speed: up faster, down slower (x4 .. x1/4)",
                                        "Freeze: where it is above the middle, the playhead stands still",
                                        "Spray: up wider, down narrower (x4 .. x1/4)", "Volume: up to +12 dB, down to -12 dB",
                                        "A/B: up more of B, down more of A" };
        gss::Curve shown;
        const auto points = processor.getCurvePoints (curveShown);
        shown.numPoints = static_cast<int> (std::min<std::size_t> (points.size(), gss::Curve::maxPoints));
        for (int i = 0; i < shown.numPoints; ++i)
        {
            shown.x[static_cast<std::size_t> (i)] = points[static_cast<std::size_t> (i)].x;
            shown.y[static_cast<std::size_t> (i)] = points[static_cast<std::size_t> (i)].y;
        }
        shown.tilt = static_cast<float> (curveTilt.slider.getValue() / 100.0);
        shown.bend = static_cast<float> (curveBend.slider.getValue() / 100.0);
        curveView.setCurve (shown, classic, layers, meanings[curveShown]);
        curveTilt.setActive (shown.numPoints == 0);
        curveBend.setActive (shown.numPoints == 0);
        clearPoints.setEnabled (shown.numPoints > 0);
    }
    // (a drag in the room whose release never came: its gesture ended)
    if (spaceView.isDragging() && ! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
        spaceView.cancelDrag();
    // The SPACE page: the room as the controls place the clouds, its light as they sound.
    if (spaceView.isVisible())
    {
        auto& st = processor.getState();
        const auto raw = [this, &st] (const juce::String& id) {
            juce::ignoreUnused (st);
            return processor.valueHeard (id);  // (as heard: a macro may hold it)
        };
        gssui::SpaceView::Model m;
        const auto& o = shownOverview[0];
        m.layers = o != nullptr ? std::min (o->layers, gssui::SpaceView::maxLayers) : 0;
        m.classic = classicShown;
        std::array<bool, gssvis::Scene::maxRails> silentNow {}, soloedNow {};
        layerStates (m.layers, silentNow, soloedNow);
        for (int k = 0; k < gssui::SpaceView::maxLayers; ++k)
        {
            const juce::String id = "layer" + juce::String (k + 1);
            // (what is heard: under ALL LAYERS' master, 2026-11-09)
            m.layer[static_cast<std::size_t> (k)] = GssAudioProcessor::underMaster ({ raw (id + "Pan") / 100.0f, raw (id + "Distance") / 100.0f, raw (id + "Spread") / 100.0f },
                                                                                   raw ("spaceWidth"), raw ("spaceDepth"), raw ("spaceSpread"));
            m.silent[static_cast<std::size_t> (k)] = silentNow[static_cast<std::size_t> (k)];
            m.solo[static_cast<std::size_t> (k)] = soloedNow[static_cast<std::size_t> (k)];
        }
        m.attack = { raw ("attackPan") / 100.0f, raw ("attackDistance") / 100.0f, raw ("attackSpread") / 100.0f };
        m.all = { raw ("wholePan") / 100.0f, raw ("wholeDistance") / 100.0f, raw ("wholeSpread") / 100.0f };
        m.attackOwn = raw ("attackOwnPlace") > 0.5f;
        // (how they move: their paths, whatever the tempo (a breath's path is the same at any
        // bar: a tempo ramp would lay the room's backdrop again every frame); the sounding
        // notes' own clocks and bars come with the notes)
        const auto pathOf = [this] (int layer) {
            auto shownMotion = processor.getShownMotion (layer).used();
            shownMotion.barSec = gss::GrainMotion {}.barSec;
            return shownMotion;
        };
        for (int k = 0; k < gssui::SpaceView::maxLayers; ++k)
            m.motion[static_cast<std::size_t> (k)] = pathOf (k);
        m.wholeMotion = pathOf (-1);
        // (stage 5e) the room's objects as the controls set them, the key the strings are tuned to
        // (each only while switched on, 2026-11-09)
        const auto on = [&raw] (const char* id) { return raw (id) > 0.5f; };
        m.well = { on ("wellOn") ? raw ("wellAmount") / 100.0f : 0.0f, raw ("wellX") / 100.0f, raw ("wellDistance") / 100.0f, raw ("wellSize") / 100.0f };
        m.room.fog = { on ("fogOn") ? raw ("fogAmount") / 100.0f : 0.0f, raw ("fogTail") / 100.0f, raw ("fogInKey") / 100.0f, juce::roundToInt (raw ("fogTuning")) == 1 };
        m.room.strings = { on ("stringsOn") ? raw ("stringsAmount") / 100.0f : 0.0f, raw ("stringsDistance") / 100.0f,
                           juce::roundToInt (raw ("stringsTuning")) == 1 ? gss::StringTuning::chord : gss::StringTuning::key, raw ("stringsDecay") / 100.0f };
        for (int i = 0; i < gss::Room::maxPanes; ++i)
        {
            const juce::String id = "glass" + juce::String (i + 1);
            m.room.panes[static_cast<std::size_t> (i)] = { raw (id + "On") > 0.5f ? raw (id + "Amount") / 100.0f : 0.0f, raw (id + "X") / 100.0f,
                                                           raw (id + "Distance") / 100.0f,
                                                           raw (id + "Size") / 100.0f,
                                                           static_cast<gss::GlassColour> (std::clamp (juce::roundToInt (raw (id + "Colour")), 0, 5)) };
        }
        {
            const gss::Key key = processor.targetKey();
            std::uint16_t pcs = 0;
            for (int pc = 0; pc < 12; ++pc)
                if (key.contains (pc))
                    pcs = static_cast<std::uint16_t> (pcs | (1u << pc));
            m.keyPcs = pcs;
        }
        spaceView.setModel (m);
        spaceView.setGpu (gpu);
        std::array<float, gssui::SpaceView::maxLayers> lights {};
        float wholeLight = 0.0f, flash = 0.0f;
        if (gpu && lampLight != nullptr)
        {
            // (B's grains light the room too, 2026-11-14: the mix all on B left it dark)
            const float soundDb = 20.0f * std::log10 (std::max (processor.getSoundLevel(), 1.0e-6f));
            const float sounding = std::clamp ((soundDb + 66.0f) / 18.0f, 0.0f, 1.0f);
            const bool withB = shownOverview[1] != nullptr;
            const float mixB = withB ? std::clamp (processor.valueHeard ("mixB") / 100.0f, 0.0f, 1.0f) : 0.0f;
            float mostB = mixB;
            for (int k = 0; k < gssui::SpaceView::maxLayers; ++k)
            {
                // (a layer's own A/B on top of the mix: the first eight have one)
                const float own = withB && k < GssAudioProcessor::layerControls ? processor.valueHeard ("layer" + juce::String (k + 1) + "MixB") / 100.0f : 0.0f;
                const float share = withB ? std::clamp (mixB + own, 0.0f, 1.0f) : 0.0f;
                mostB = std::max (mostB, share);
                lights[static_cast<std::size_t> (k)] = GssAudioProcessorEditor::roomLightOf (lampLight->layerLight (0, k), share, sounding);
            }
            wholeLight = GssAudioProcessorEditor::roomLightOf (lampLight->light (0), mostB, sounding);
            flash = lampLight->attackFlash();
        }
        else
        {
            // (the software view: as loud as it sounds, every layer alike)
            const float db = 20.0f * std::log10 (std::max (processor.getSoundLevel(), 1.0e-6f));
            wholeLight = std::clamp ((db + 66.0f) / 18.0f, 0.0f, 1.0f);
            lights.fill (wholeLight);
        }
        spaceView.setLight (lights, wholeLight, flash);
        // The sounding notes' clouds as the engines move them (the lights follow them).
        const auto moving = processor.getNoteMotions();
        spaceView.setNotes (moving.note.data(), moving.count, moving.stamp);
        // The controls under it (2026-11-09): SPACE's or FX's, whichever shows; the room's
        // object they are on brighter.
        const int bandsNow = bandsOf (shownOverview[0].get()).count;
        if (pages[3].isVisible())
            spaceControls->update (m.layers, m.classic, bandsNow);
        if (pages[4].isVisible())
            fxControls->update (m.layers, m.classic, bandsNow);
        spaceView.setFxPage (page == 4);
        if (auto* c = controlsShown())
        {
            spaceView.setHotObject (c->hotObject());
            spaceView.setSelected (c->roomThing());
        }
    }
    // The gains are for levels set by hand: with matching off.
    const bool byHand = processor.getState().getRawParameterValue ("matchLevels")->load() < 0.5f;
    for (auto* bar : { &gainA, &gainB })
        bar->slider.setEnabled (byHand);
    gainACaption.setAlpha (byHand ? 1.0f : 0.35f);
    gainBCaption.setAlpha (byHand ? 1.0f : 0.35f);
    // Run between notes means something in global sync only.
    runFree.button.setEnabled (processor.getState().getRawParameterValue ("playheadMode")->load() > 0.5f
                               && processor.getState().getRawParameterValue ("playheadMode")->load() < 1.5f);
    // (in Hold the playheads stand: nothing comes to the end)
    loop.button.setEnabled (processor.getState().getRawParameterValue ("playheadMode")->load() < 1.5f);
    refreshMacros();
    refreshRoutes();
    refreshPresets();
    if (simple)
        refreshSimple();
}

void GssAudioProcessorEditor::Content::setIfChanged (juce::RangedAudioParameter* p, float value)
{
    if (p == nullptr)
        return;
    const float to = p->convertTo0to1 (value);
    if (std::abs (p->getValue() - to) > 5.0e-4f)
        p->setValueNotifyingHost (to);
}

std::vector<juce::RangedAudioParameter*> GssAudioProcessorEditor::Content::roomParams (int which) const
{
    auto& state = processor.getState();
    std::vector<juce::RangedAudioParameter*> ps;
    if (which == gssui::SpaceView::wellObject)
        ps = { state.getParameter ("wellX"), state.getParameter ("wellDistance"), state.getParameter ("wellSize") };
    else if (which == gssui::SpaceView::stringsObject)
        ps = { state.getParameter ("stringsDistance") };
    else if (which >= gssui::SpaceView::paneObject && which < gssui::SpaceView::paneObject + gss::Room::maxPanes)
    {
        const juce::String id = "glass" + juce::String (which - gssui::SpaceView::paneObject + 1);
        ps = { state.getParameter (id + "X"), state.getParameter (id + "Distance"), state.getParameter (id + "Size") };
    }
    else if (which >= 0 && which < gssui::SpaceView::clouds)
    {
        const juce::String id = which == gssui::SpaceView::whole ? juce::String ("whole")
                              : which == gssui::SpaceView::attacks ? juce::String ("attack") : "layer" + juce::String (which + 1);
        ps = { state.getParameter (id + "Pan"), state.getParameter (id + "Distance"), state.getParameter (id + "Spread") };
    }
    ps.erase (std::remove (ps.begin(), ps.end(), nullptr), ps.end());
    return ps;
}

// (2026-11-30, docs/art/envelope_grain_views.html) ENVELOPE's line and EACH GRAIN's window: the
// knobs as heard (Total random in, as the engine scales them), the latest note from the strips'
// copy of the playheads.
void GssAudioProcessorEditor::Content::refreshGlimpses (const GssAudioProcessor::Playheads& heads, double now)
{
    const auto heard = [this] (const char* id) { return processor.valueHeard (id); };
    const bool sounding = heads.layers > 0;
    gssui::EnvelopeLine::Shape shape;
    shape.attack = heard ("attack");
    shape.decay = heard ("decay");
    shape.sustain = static_cast<float> (heard ("sustain")) / 100.0f;
    shape.release = heard ("release");
    shape.velocity = static_cast<float> (heard ("velocityDepth"));
    envelopeLine.set (shape, { sounding, heads.envelopeSec, heads.released, heads.level });

    const float r = std::max (0.0f, static_cast<float> (heard ("randomAmount")) / 100.0f);
    gssui::GrainGlimpse::Look look;
    const int envelopes = static_cast<int> (gss::GrainEnvelope::reversed);
    look.shape = static_cast<gss::GrainEnvelope> (std::clamp (juce::roundToInt (processor.getState().getRawParameterValue ("grainEnvelope")->load()), 0, envelopes));
    look.skew = std::clamp (static_cast<float> (heard ("grainSkew")) / 100.0f, -1.0f, 1.0f);
    look.skewRandom = std::min (2.0f, static_cast<float> (heard ("grainSkewRandom")) / 100.0f * r);
    look.lengthJitter = std::min (0.9f, static_cast<float> (heard ("lengthJitter")) / 100.0f * r);
    look.volumeDb = static_cast<float> (heard ("volumeRandom")) * r;
    look.pan = std::min (1.0f, static_cast<float> (heard ("panRandom")) / 100.0f * r);
    look.reverse = std::min (1.0f, static_cast<float> (heard ("reverseChance")) / 100.0f * r);
    look.octave = std::min (1.0f, static_cast<float> (heard ("octaveChance")) / 100.0f * r);
    grainGlimpse.set (look, sounding, now);
    // (folded: its grains on the header, repainted while they live and once after)
    if (grainSec != nullptr && grainSec->getOpenness() < 0.999f && (grainGlimpse.moving() || grainHeaderMoving))
        grainSec->repaint (0, 0, 1200, 24);
    grainHeaderMoving = grainGlimpse.moving();
}
