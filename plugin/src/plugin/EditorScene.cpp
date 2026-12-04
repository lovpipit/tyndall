// GssAudioProcessorEditor::Content: the content's GPU scene (windows, lamps, controls' light, tracks) and the windows' mouse (split from PluginEditor.cpp, 2026-11-09).

#include "plugin/EditorContent.h"

void GssAudioProcessorEditor::Content::setGpu (bool on)
{
    if (on == gpu)
        return;
    gpu = on;
    lookAndFeel.setGpuControls (on);
    sample.setGpu (on);
    sampleB.setGpu (on);
    stripA.setGpu (on);  // (2026-11-21: their wells, waveforms and what sounds on them are the renderer's)
    stripB.setGpu (on);
    repaint();
}

void GssAudioProcessorEditor::Content::fillScene (gssvis::Scene& scene, double now)
{
    scene = {};
    scene.windows = 2;
    scene.time = now;
    scene.live = true;
    scene.background = gssui::colours::background;
    scene.ink = gssui::theme().isLight;
    scene.glint = mainShown;  // (2026-11-09: off MAIN no glint band)
    const auto mouse = getMouseXYRelative().toFloat();
    scene.mouse = mouse;
    scene.mouseIn = getLocalBounds().toFloat().contains (mouse);
    const bool both = shownOverview[1] != nullptr;
    const float mixB = processor.getState().getRawParameterValue ("mixB")->load() / 100.0f;
    const float snapAmount = processor.getShownSnap();  // (with its modulation)
    for (int slot = 0; slot < 2; ++slot)
    {
        auto& w = scene.window[static_cast<std::size_t> (slot)];
        fillWindow (w, slot, both, mixB);
        w.look.saturation *= 0.15f + 0.85f * std::clamp (snapAmount, 0.0f, 1.0f);
        // (2026-11-13: only the chosen track's spectrum is drawn, and only where it has room; the
        // light of one not drawn is still worked out: the lamps and the rails live on it)
        w.hidden = ! spectrumOn || slot != view;
    }
    if (spaceShown)
    {
        // (A's window: its light for the room's clouds, not drawn; B's place: the room's slab)
        scene.window[0].hidden = true;
        auto& room = scene.window[1];
        room = {};
        room.slab = spaceView.getBounds().toFloat();
        room.plot = room.slab.reduced (12.0f);
        room.look = gssvis::windowLight (0, false, 1.0f);
        room.dim = 0.1f;
        room.bare = spaceView.isBare();
        // (2026-11-10) The room drawn by the GPU as the windows are, when its look is chosen:
        // its light and motes (scene.room), its floor's beads as the slab's piece.
        spaceView.exportRoom (scene.room, spaceView.getPosition().toFloat());
        if (scene.room.look > 0)
        {
            room.plot = room.slab;
            room.dim = 0.0f;
            if (scene.room.floor != roomFloorFrom)
            {
                roomFloorFrom = scene.room.floor;
                auto beads = std::make_shared<std::vector<gssvis::Bead>>();
                if (roomFloorFrom != nullptr)
                {
                    beads->reserve (roomFloorFrom->size());
                    for (const auto& b : *roomFloorFrom)
                    {
                        gssvis::Bead bead;
                        bead.x = b.x;
                        bead.y = 1.0f - b.y;  // (the renderer's beads: y up)
                        bead.keyLine = b.ambient;
                        bead.factor = b.factor;
                        bead.phase = b.phase;
                        bead.light = 0.5f;
                        beads->push_back (bead);
                    }
                }
                roomFloor = beads;
            }
            room.pieces[0].beads = roomFloor;
            room.numPieces = 1;
        }
    }
    // The tracks' strips (2026-11-21): each one's well, waveforms and what sounds on it.
    stripA.exportLight (scene.strips[0]);
    stripB.exportLight (scene.strips[1]);
    scene.controls.reserve (400);
    collectControls (scene.controls, *this, 1.0f, {});
    addLamps (scene.controls, now);
}

auto GssAudioProcessorEditor::Content::tracks() -> Tracks
{
    Tracks t;
    for (int s = 0; s < GssAudioProcessor::numSlots; ++s)
    {
        const auto i = static_cast<std::size_t> (s);
        t.overview[i] = processor.getOverview (s);
        t.has[i] = t.overview[i] != nullptr && t.overview[i]->seconds > 0.0;
        if (t.has[i] && t.first[static_cast<std::size_t> (GssAudioProcessor::trackOf (s))] < 0)
            t.first[static_cast<std::size_t> (GssAudioProcessor::trackOf (s))] = s;
    }
    const double secondsA = t.has[0] ? t.overview[0]->seconds : 0.0, secondsB = t.has[1] ? t.overview[1]->seconds : 0.0;
    for (int s = 0; s < GssAudioProcessor::numSlots; ++s)
    {
        const auto i = static_cast<std::size_t> (s);
        if (! t.has[i])
            continue;
        if (s == GssAudioProcessor::slotB)
            t.place[i] = gss::placeClip (processor.getClip (s), secondsB, t.has[0] ? &t.place[0] : nullptr, secondsA,
                                         secondsA > 0.0 ? secondsB / secondsA : 1.0);
        else
            t.place[i] = gss::placeClip (processor.getClip (s), t.overview[i]->seconds);
        t.timeline = std::max (t.timeline, t.place[i].end);
    }
    const bool dragging = sample.draggingClip() || sampleB.draggingClip();
    if (dragging)
        t.timeline = std::max (t.timeline, heldTimeline);
    heldTimeline = t.timeline;
    return t;
}

void GssAudioProcessorEditor::Content::addLamps (std::vector<gssvis::ControlLight>& out, double now)
{
    if (layersSec == nullptr || curvesShown || ! layersSec->isShowing())
        return;
    float alpha = 1.0f;
    for (juce::Component* c = layersSec.get(); c != nullptr && c != this; c = c->getParentComponent())
        alpha *= c->getAlpha();
    if (alpha <= 0.002f)
        return;
    std::array<bool, gssvis::Scene::maxRails> silent {}, soloed {};
    layerStates (layersShown, silent, soloed);
    const auto clip = getLocalArea (layersSec.get(), layersSec->getLocalBounds().toFloat());
    const float open = layersSec->getOpenness();
    for (int k = 0; k < GssAudioProcessor::layerControls; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        const float a = lampAlpha[i];
        if (a <= 0.002f)
            continue;
        const auto colour = gssui::colours::layer (k, layersShown);
        gssvis::ControlLight c;
        c.kind = gssvis::ControlLight::Kind::lamp;
        c.colour = { colour.getFloatRed(), colour.getFloatGreen(), colour.getFloatBlue() };
        c.value = silent[i] ? 1.0f : soloed[i] ? 2.0f : 0.0f;
        const float level = lampLight != nullptr ? std::max (lampLight->layerLight (0, k), lampLight->layerLight (1, k)) : 0.6f;  // (A's grains or B's)
        c.extra = busyShown[0] ? 0.2f + 0.35f * gssvis::breathing (now + 0.2 * k) : 0.45f + 0.55f * level;
        c.size = 9.0f;
        c.clip = clip;
        if (open < 0.999f)
        {
            auto f = c;
            const auto at = getLocalPoint (layersSec.get(), juce::Point<float> (foldedLampsX + static_cast<float> (k) * foldedLampsStep + 4.0f, 10.0f));
            f.x = at.x;
            f.y = at.y;
            f.alpha = alpha * a * (1.0f - open);
            out.push_back (f);
        }
        if (open > 0.001f)
        {
            const auto t = columns[i].title.getBounds().toFloat();
            const auto at = getLocalPoint (&layersSec->body, juce::Point<float> (t.getX() - 8.0f, t.getCentreY()));
            auto o = c;
            o.x = at.x;
            o.y = at.y;
            o.alpha = alpha * a * open;
            out.push_back (o);
        }
    }
}

void GssAudioProcessorEditor::Content::collectControls (std::vector<gssvis::ControlLight>& out, juce::Component& parent, float alpha, juce::Rectangle<float> clip)
{
    using K = gssvis::ControlLight::Kind;
    const auto rgb = [] (juce::Colour c) { return gssvis::Rgb { c.getFloatRed(), c.getFloatGreen(), c.getFloatBlue() }; };
    for (auto* child : parent.getChildren())
    {
        if (! child->isVisible() || dynamic_cast<gssui::SpaceControls*> (child) != nullptr || static_cast<bool> (child->getProperties()["gssSoftware"]))
            continue;  // (SPACE's and FX's controls: drawn in software, no glint off MAIN; 2026-11-30: what lies over the page, the library and the list, its keys too)
        const float a = alpha * child->getAlpha();
        if (auto* s = dynamic_cast<juce::Slider*> (child))
        {
            if (static_cast<int> (s->getProperties()["gssMacro"]) > 0)
                continue;  // (a macro holds it: drawn held by the software)
            const auto layout = s->getLookAndFeel().getSliderLayout (*s);
            const auto area = getLocalArea (s, layout.sliderBounds.toFloat());
            const bool bipolar = gssui::bipolar (*s);
            gssvis::ControlLight c;
            c.value = static_cast<float> (s->valueToProportionOfLength (s->getValue()));
            c.from = bipolar ? static_cast<float> (s->valueToProportionOfLength (0.0)) : 0.0f;
            c.hot = s->isMouseOverOrDragging() ? 1.0f : 0.0f;
            c.dim = s->isEnabled() ? 0.0f : 1.0f;
            c.alpha = a;
            c.clip = clip;
            if (s->isRotary())
            {
                const auto ring = gssui::knobRing (area);
                const auto kind = s->getProperties()["gssKind"].toString();
                c.kind = kind == "hero" ? K::hero : kind == "tune" ? K::tune : K::knob;
                c.x = ring.centre.x;
                c.y = ring.centre.y;
                c.size = ring.radius;
                c.colour = rgb (s->findColour (juce::Slider::rotarySliderFillColourId));
                out.push_back (c);
            }
            else if (s->getSliderStyle() == juce::Slider::LinearHorizontal)
            {
                const auto track = layout.sliderBounds.toFloat();
                const float pos = static_cast<float> (s->getPositionOfValue (s->getValue()));
                c.kind = K::line;
                const auto left = getLocalPoint (s, juce::Point<float> (track.getX(), track.getCentreY()));
                c.x = left.x;
                c.y = left.y;
                c.size = area.getWidth();
                c.value = (pos - track.getX()) / std::max (1.0f, track.getWidth());
                c.colour = rgb (s->findColour (juce::Slider::thumbColourId));
                out.push_back (c);
            }
            continue;  // (its text box, its buttons: the component's own)
        }
        if (auto* b = dynamic_cast<juce::TextButton*> (child);
            b != nullptr && ! b->getClickingTogglesState() && ! static_cast<bool> (b->getProperties()["gssText"]))
        {
            const auto r = getLocalArea (b, b->getLocalBounds().toFloat().reduced (1.0f, 2.0f));
            gssvis::ControlLight c;
            c.kind = K::pill;
            c.x = r.getX();
            c.y = r.getY();
            c.size = r.getWidth();
            c.height = r.getHeight();
            c.hot = b->isOver() || b->isDown() ? 1.0f : 0.0f;
            c.dim = b->isEnabled() ? 0.0f : 1.0f;
            c.alpha = a;
            c.clip = clip;
            c.value = static_cast<bool> (b->getProperties()["gssLit"]) ? 1.0f : 0.0f;  // (2026-11-30: the light inside it)
            c.colour = rgb (gssui::colours::accent);
            out.push_back (c);
            continue;
        }
        // A container: its children show only within it.
        const auto within = getLocalArea (child, child->getLocalBounds().toFloat());
        collectControls (out, *child, a, clip.isEmpty() ? within : clip.getIntersection (within));
    }
}

void GssAudioProcessorEditor::Content::fillWindow (gssvis::Scene::Window& w, int slot, bool both, float mixB)
{
    const auto s = static_cast<std::size_t> (slot);
    const auto& view = slot == 0 ? sample : sampleB;
    const auto viewBounds = view.getBounds().toFloat();
    w.slab = viewBounds;
    w.plot = view.gpuPlot() + viewBounds.getPosition();
    w.overview = shownOverview[s];
    w.thin = view.thin();
    w.look = gssvis::windowLight (slot, both, slot == 0 ? 1.0f - mixB : mixB);
    if (w.thin || shownOverview[s] == nullptr || ! (shownOverview[s]->seconds > 0.0))
    {
        w.dim = 0.35f;
        w.numPieces = 0;
        if (shownOverview[s] == nullptr)
            for (int sl = slot; sl < GssAudioProcessor::numSlots; sl += 2)
                beadsFor (sl, nullptr);  // (lets the old samples' beads go)
        return;
    }
    const float pw = w.plot.getWidth(), ph = w.plot.getHeight();
    w.numPieces = 0;
    // The tracks: the plot is the timeline; each of the track's samples in its clip (its beads
    // as dense as the whole sample at this scale would have them).
    const auto t = tracks();
    w.timeline = t.timeline > 0.0 ? t.timeline : 0.0;
    for (int sl = slot; sl < GssAudioProcessor::numSlots; sl += 2)
    {
        const auto i = static_cast<std::size_t> (sl);
        if (! t.has[i] || w.numPieces >= gssvis::Scene::maxPieces)
        {
            if (! t.has[i])
                beadsFor (sl, nullptr);  // (lets a sample gone take its beads)
            continue;
        }
        auto& piece = w.pieces[static_cast<std::size_t> (w.numPieces++)];
        piece = {};
        piece.slot = sl;
        piece.overview = t.overview[i];
        piece.beads = beadsFor (sl, t.overview[i]);
        piece.beadsShown = std::clamp (pw * ph / (beadWidth * beadHeight), 0.0f, 1.0f);
        if (! (t.timeline > 0.0))
            continue;
        const auto& place = t.place[i];
        const double seconds = t.overview[i]->seconds;
        piece.origin = place.origin;
        piece.rate = place.rate;
        const float x0 = w.plot.getX() + static_cast<float> (place.start / t.timeline) * pw;
        const float x1 = w.plot.getX() + static_cast<float> (place.end / t.timeline) * pw;
        piece.clip = { x0, w.plot.getY(), std::max (1.0f, x1 - x0), ph };
        piece.clipFrom = static_cast<float> (std::clamp ((place.origin + place.rate * place.start) / seconds, 0.0, 1.0));
        piece.clipTo = static_cast<float> (std::clamp ((place.origin + place.rate * place.end) / seconds, static_cast<double> (piece.clipFrom), 1.0));
        const float whole = piece.clip.getWidth() / std::max (1.0e-3f, piece.clipTo - piece.clipFrom);
        piece.beadsShown = std::clamp (whole * ph / (beadWidth * beadHeight), 0.0f, 1.0f);
    }
    const float position = processor.valueHeard ("position") / 100.0f;
    if (view.pressed())
    {
        w.cursorX = position * pw;
        w.cursorActive = true;
    }
    else if (view.hoverX() >= 0.0f)
        w.cursorX = view.hoverX() * pw;
    // The layers' rails (their light is the GL thread's: LiveLight); none in Classic (its
    // playheads are the bands', not the layers').
    std::array<bool, gssvis::Scene::maxRails> silent {}, soloed {};
    layerStates (shownOverview[s]->layers, silent, soloed);
    w.numRails = 0;
    w.numRungs = 0;
    w.rungsAlpha = rungsAlpha;
    if (rungsAlpha > 0.0f)
        fillRungs (w, *shownOverview[s], ph);
    if (classicShown)
        return;
    for (int k = 0; k < gssvis::Scene::maxRails; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        const auto& r = railsShown[s][i];
        if (r.alpha <= 0.0f)
            continue;
        auto& rail = w.rails[i];
        rail.x = r.x;
        rail.top = ph * (1.0f - gssvis::noteToY (r.high));
        rail.bottom = ph * (1.0f - gssvis::noteToY (r.low));
        rail.light = r.light;
        rail.alpha = r.alpha;
        rail.silent = silent[i];
        rail.solo = soloed[i];
        w.numRails = k + 1;
    }
    w.highlight = view.hoveredLayer();
    w.breathing = busyShown[s];
}

void GssAudioProcessorEditor::Content::fillRungs (gssvis::Scene::Window& w, const GssAudioProcessor::Overview& o, float ph) const
{
    const auto bands = gss::classicBands (processor.getState().getRawParameterValue ("shape")->load(), o.sampleRate);
    w.rungsWhole = bands.whole();
    if (bands.whole())
    {
        w.numRungs = 1;
        w.rungs[0] = {};
        return;
    }
    const float range = gssvis::noteTop - gssvis::noteBottom;
    w.rungGap = ph * bands.semitones / range;
    for (int i = 0; i < bands.count && w.numRungs < gssvis::Scene::maxRungs; ++i)
    {
        const auto note = static_cast<float> (69.0 + 12.0 * std::log2 (bands.centreHz (i) / 440.0));
        const float y = ph * (1.0f - gssvis::noteToY (note));
        if (y > ph + w.rungGap)
            continue;  // (below the plot, past the nearest)
        if (y < -w.rungGap)
            break;     // (above it)
        auto& rung = w.rungs[static_cast<std::size_t> (w.numRungs++)];
        rung.y = y;
        rung.light = std::clamp (gssvis::noteToY (note), 0.0f, 1.0f);
        rung.level = 0.0f;
        rung.band = i;
    }
}

void GssAudioProcessorEditor::Content::pressWindow (int slot, float x)
{
    if (slot != view)
        showSlot (slot);
    if (! auditioning)
    {
        // (2026-11-25: what this press turns, found once: Position, or the macro holding it, and
        // that link; its gesture ended on the same one, whatever the links do meanwhile)
        auto& state = processor.getState();
        pressMacro = processor.macroHolding ("position");
        pressTarget = state.getParameter ("position");
        if (pressMacro >= 0)
            for (const auto& link : processor.macroLinksOf (pressMacro))
                if (link.id == "position")
                    if (auto* macro = state.getParameter ("macro" + juce::String (pressMacro + 1)))
                    {
                        pressTarget = macro;
                        pressLink = link;
                    }
        if (pressTarget != state.getParameter ("macro" + juce::String (pressMacro + 1)))
            pressMacro = -1;
        pressTarget->beginChangeGesture();
        auditioning = true;
    }
    movePositionTo (x);
    pressedNote = auditionNote();
    processor.auditionStart (pressedNote);
}

void GssAudioProcessorEditor::Content::dragWindow (float x)
{
    if (! auditioning)
        return;
    movePositionTo (x);
}

// (2026-11-25, the user: with a macro on Position, a click on the spectrum played nothing new) A
// macro holding Position: the press turns that macro to where it puts Position there (as near as
// its range reaches; what the matrix adds to the macro taken off); else Position itself.
void GssAudioProcessorEditor::Content::movePositionTo (float x)
{
    if (pressTarget == nullptr)
        return;
    auto* position = processor.getState().getParameter ("position");
    const float wanted = position->convertTo0to1 (std::clamp (x, 0.0f, 1.0f) * 100.0f);
    if (pressMacro < 0)
    {
        pressTarget->setValueNotifyingHost (wanted);
        return;
    }
    const float span = pressLink.to - pressLink.from;
    const float added = processor.macroNow (pressMacro) - pressTarget->getValue();
    const float u = std::abs (span) > 1.0e-6f ? (wanted - pressLink.from) / span - added : 0.0f;
    pressTarget->setValueNotifyingHost (std::clamp (u, 0.0f, 1.0f));
}

void GssAudioProcessorEditor::Content::releaseWindow()
{
    if (! auditioning)
        return;
    auditioning = false;
    pressedNote = -1;
    processor.auditionStop();
    if (pressTarget != nullptr)
        pressTarget->endChangeGesture();
    pressTarget = nullptr;
}

int GssAudioProcessorEditor::Content::windowAt (juce::Point<int> p) const
{
    // (a track's strip, or the spectrum under them: its track's)
    if (stripA.isVisible() && stripA.getBounds().contains (p))
        return GssAudioProcessor::slotA;
    if (stripB.isVisible() && stripB.getBounds().contains (p))
        return GssAudioProcessor::slotB;
    const auto& spectrum = view == GssAudioProcessor::slotB ? sampleB : sample;
    return spectrumOn && spectrum.getBounds().contains (p) ? view : -1;
}

auto GssAudioProcessorEditor::Content::dropAt (juce::Point<int> p) -> Drop
{
    const int track = windowAt (p);
    if (track < 0)
        return { view, 0.0 };
    auto& strip = track == 0 ? stripA : stripB;
    auto& v = track == 0 ? sample : sampleB;
    const bool onStrip = strip.getBounds().contains (p);
    const auto local = onStrip ? strip.getLocalPoint (this, p).toFloat() : v.getLocalPoint (this, p).toFloat();
    const auto& tr = v.track();  // (the strip's too)
    if (const int piece = onStrip ? strip.clipAt (local) : v.clipAt (local); piece >= 0)
        return { track + 2 * piece, tr.pieces[static_cast<std::size_t> (piece)].place.start };
    if (tr.first() < 0 || ! (tr.timeline > 0.0))
        return { track, 0.0 };
    const auto area = v.gpu() ? v.gpuPlot() : v.plotArea().toFloat();
    const double at = onStrip ? strip.timeAt (local.x) : std::max (0.0, (local.x - area.getX()) / std::max (1.0f, area.getWidth()) * tr.timeline);
    const int free = processor.freeSlot (track);
    if (free >= 0)
        return { free, at };
    int last = track;
    for (int q = 0; q < gss::maxPieces; ++q)
        if (tr.pieces[static_cast<std::size_t> (q)].has)
            last = track + 2 * q;
    return { last, at };
}

std::shared_ptr<const std::vector<gssvis::Bead>> GssAudioProcessorEditor::Content::beadsFor (int slot, const std::shared_ptr<const GssAudioProcessor::Overview>& o)
{
    auto& bs = beadSlots[static_cast<std::size_t> (std::clamp (slot, 0, GssAudioProcessor::numSlots - 1))];
    if (bs.pending.valid() && bs.pending.wait_for (std::chrono::seconds (0)) == std::future_status::ready)
    {
        try
        {
            bs.beads = bs.pending.get();
            bs.overview = bs.pendingOverview;
        }
        catch (...)  // (out of memory laying them: none, tried again with the next sample)
        {
            bs.beads = nullptr;
            bs.overview = bs.pendingOverview;
        }
    }
    if (o == nullptr)
    {
        if (! bs.pending.valid())
            bs = {};  // (the sample gone: its beads too)
        return nullptr;
    }
    if (o != bs.overview && ! bs.pending.valid())
    {
        bs.pendingOverview = o;
        bs.cancel = std::make_shared<std::atomic<bool>> (false);
        bs.pending = std::async (std::launch::async, [o, cancel = bs.cancel] {
            return std::make_shared<const std::vector<gssvis::Bead>> (gssvis::layBeads (*o, beadWidth, beadHeight, 0.6f, 7, cancel.get()));
        });
    }
    return bs.beads;  // (the previous sample's while this one's are laid)
}
