#pragma once
// The editor's content (every page, its layout, refresh and the GPU scene). Declared here; defined in
// EditorContent.cpp (building the pages, presets), EditorLayout.cpp (layout, painting), EditorRefresh.cpp
// (following the processor every frame) and EditorScene.cpp (the GPU scene, the windows). Private to the editor.

#include "plugin/PluginEditor.h"
#include "plugin/Layout.h"
#include "core/engine/SpaceScenes.h"
#include "core/engine/TimeBands.h"
#include "plugin/SpaceControls.h"
#include "plugin/SpaceView.h"
#include <array>
#include <future>
#include <map>
#include <vector>
#include "plugin/EditorWidgets.h"
#include "plugin/RouteWidgets.h"
#include "plugin/PresetWidgets.h"
#include "plugin/TrackStrip.h"
#include "plugin/GrainGlimpse.h"

using namespace gsseditor;

// Everything at the base size (the editor scales it).
class GssAudioProcessorEditor::Content final : public juce::Component, public ControlAsked, private juce::Slider::Listener
{
public:
    Content (GssAudioProcessor& p, gssui::LookAndFeel& look, bool simpleMode = false);
    // The simple mode (EditorSimple.cpp): the same content laid out as eight knobs and the presets.
    const bool simple;
    std::function<void (bool simple)> onModeSwitch;
    juce::TextButton modeSimple { "Simple" }, modePro { "Pro" };
    void stepPicker (int which, int direction);   // (0 SPACE, 1 FX, 2 the macros)
    void stepPreset (int direction);
    juce::String pickedName (int which) const { return pickers[static_cast<std::size_t> (std::clamp (which, 0, 2))].name.getText(); }

    // Stage 4 (the approved mockup): the controls into the pages' sections (they fold), the
    // segmented choices for the playhead mode, the layer mode and the quality, Follow beside
    // Shape, the output in the top bar, the folds as the project last had them.
    void arrange();

    // (2026-11-30: HARMONY folded too, with VOICE on MAIN: the spectrum's room as a new project opens)
    static constexpr int defaultFolds = (1 << 5) | (1 << 6);  // harmony (snap's bit until 2026-11-26), the routes, MAIN's macros (bit 6, 2026-11-14) open
    // A page's sections' folds (-1: one that does not fold), top to bottom.
    static std::vector<int> foldsOf (int pg);
    // The tracks keep their two strips: with section `keep` just opened, what else must fold on its
    // page folds (as few as it takes, the one opened longest ago first).
    void keepTracksRoom (int keep);
    std::vector<int> openedOrder { 6, 1, 0 };  // (the folds opened, oldest first: at the start MAIN's macros, each grain, the layers)
    void toggleFold (int f);
    void saveFolds();
    bool changed (const Knob& k) const;
    // The routes in use (a source chosen), in order.
    std::vector<int> usedRoutes() const;
    void addRouteNow();
    void removeRouteAt (int k);

    // Folded layers: each of the sample's layers' lamp and number by its M / S (2026-11-07,
    // docs/art/layer_states.html: no empty places past its layers). GPU mode: the lamps are the
    // GL's (addLamps), lit as their grains light the window; here only the numbers.
    void paintFoldedLayers (juce::Graphics& g, float a);

    // A layer's lamp in the software view: its light; silent, an unlit ring; soloed, a tungsten
    // ring round it (as the GL's).
    void paintLamp (juce::Graphics& g, float x, float y, int k, bool silent, bool soloed, float a) const;

    // A's layers as its sample has them (none without one, or while its first analysis runs).
    int sampleLayers() const;

    // Which of `layers` layers are silent (muted, or another of them soloed; past the controls'
    // eight: while one is soloed) and which are soloed, as the controls say.
    void layerStates (int layers, std::array<bool, gssvis::Scene::maxRails>& silent, std::array<bool, gssvis::Scene::maxRails>& soloed) const;

    // The Voice page (S3-6): the filter; width, balance, freeze, quality, latency; the randoms;
    // snap speed and what follows the key; tempo sync.
    void buildVoicePage (Apvts& state);

    // The Mod page (S3-7): 4 LFOs, 2 envelopes, 8 macros and pitch bend, the matrix's 16 slots.
    void buildModPage (Apvts& state);

    // Main, Voice, Mod, Space or Fx: shown at once (2026-11-14; stage 4 crossfaded them over 400 ms).
    void showPage (int p);
    static constexpr bool isSpace (int p) noexcept { return p == 3 || p == 4; }
    int pageShown() const noexcept { return page; }
    bool pageSettled() const noexcept { return pageT >= 1.0f && pageFrom == page && spectrumT == (spectrumWanted() ? 1.0f : 0.0f); }
    bool foldSettled (int f) const noexcept { return folds[static_cast<std::size_t> (f)].t == (folds[static_cast<std::size_t> (f)].open ? 1.0f : 0.0f); }
    bool objectsShown() const noexcept { return pages[4].isVisible() && pages[4].getAlpha() > 0.5f; }
    // SPACE's or FX's (tests).
    gssui::SpaceControls& controlsOf (bool fx) noexcept { return fx ? *fxControls : *spaceControls; }
    // SPACE's or FX's controls, whichever page shows (null: neither).
    gssui::SpaceControls* controlsShown() const noexcept;
    // (the pages' tabs: MAIN, SPACE, FX, VOICE, MOD)
    static constexpr int pageOfTab[5] { 0, 3, 4, 1, 2 };
    static constexpr int voiceTab = 3;  // (2026-11-30: hidden, its page's parts on MAIN)

    void paint (juce::Graphics& g) override;

    void resized() override;

    // Stage 4's layout (the approved mockup, Layout.h): the top bar; the windows taking the height
    // the sections leave (A over B, the A/B strip between); the pages' sections stacked up from
    // the bottom, folded ones a header line; while a fold, a page or B moves, in between (eased).
    void layoutAll();

    // Classic (2026-11-07, docs/art/classic_bands.html): after the layers' header controls (dimmed:
    // Classic does not split by layer), what it splits into and that Shape sets it; the header's
    // hairline after it.
    void placeBandsCaption();
    // What Classic splits A's sound into now (Shape's knob; the analysis's rate), and each view's.
    gssui::SampleView::Bands bandsOf (const GssAudioProcessor::Overview* o) const;

    std::vector<Section*> sectionsOf (int pg) const;
    std::vector<float> opennessOf (int pg) const;
    // (the routes' section's rows: the routes in use; or, showing a macro's links, its links)
    int routesShownCount() const noexcept { return linksView ? linksShown : routesShown; }
    gssui::SpaceView& room() noexcept { return spaceView; }
    juce::String layersHeaderSaid() const;

    // The sections' bodies (design px within each section; the mockup's numbers): laid once, and
    // again when the routes in use change.
    void layoutBodies();

    // The curve the editor and its knobs are about.
    void showCurve (int i);

    // From the timer: the status, the sample (once per analysis), the playheads, the particles;
    // the layer columns this sample has.
    // The folds and B moving (400 ms, eased): laid out again while any does.
    void animate();

    // The layers' rails (each window's) and lamps (A's) fading in, left to right in turn, and
    // out as the layers' count changes; the rails sliding to their new places.
    void animateLayers (double now, float dt);

    void refresh();

    void choose (bool relocating = false);

    // The presets (EditorPresets.cpp; 2026-11-18, docs/art/presets_ui.html): the top bar's slot; the
    // panel in the page's place (a tab: PresetPanel::Tab; -1: closed); this sound kept under a name;
    // what happened or went wrong, said in the panel (closed: in the slot, for a few seconds).
    void showPresets (int tab);
    bool presetsOpen() const noexcept;
    int presetsTab() const noexcept { return presetsOpen() ? presetTab : -1; }
    PresetPanel* presetsPanel() noexcept { return presetPanel.get(); }
    PresetSlot& presetsSlot() noexcept { return presetSlot; }
    juce::Button& libraryKeyForTests() noexcept { return libraryKey; }
    PresetDrop* presetDropForTests() noexcept { return presetDrop.get(); }
    void savePresetAs (const juce::String& name, bool withSamples);
    void say (const juce::String& text, bool bad);
    void report (const juce::String& error) { say (error, true); }
    // (a preset's file from anywhere: the one dialog of the system's left)
    void openPreset();

    ~Content() override;

    // GPU mode (S3-8): the sample window drawn by the renderer (ResinRenderer): this paints round
    // it, the view only its text; the playheads and particles go to the scene.
    void setGpu (bool on);
    bool gpuMode() const noexcept { return gpu; }

    // The renderer's next frame, its part that keeps from tick to tick: both windows (A over B; B
    // a strip without a sample), each its sample's share (brighter and in colour, or dimmer and
    // greyer; A warmer, B cooler; the colour as strong as the snap: unsnapped pitches, little
    // colour, towards one white light), its slab, where the spectrum lies, its beads, the
    // position cursor; the controls; the mouse. What moves (the playheads' beams, the particles'
    // footprints, the attacks' flashes, the windows' light as their grains light them, the glint
    // band following the mouse) the GL thread works out at each frame's own time (LiveLight).
    void fillScene (gssvis::Scene& scene, double now);

    // The GL thread's light for the lamps (the owner's LiveLight).
    void setLampLight (const LiveLight* light) noexcept { lampLight = light; }

    // The tracks (2026-11-07): each sample's clip as placed (B over A by percentage when it
    // follows it), the timeline's length; while a clip is dragged the timeline only grows.
    // (step 2: every sample of both tracks, by clip slot; each track's first)
    struct Tracks
    {
        double timeline = 0.0;
        std::array<gss::ClipPlace, GssAudioProcessor::numSlots> place {};
        std::array<bool, GssAudioProcessor::numSlots> has {};
        std::array<std::shared_ptr<const GssAudioProcessor::Overview>, GssAudioProcessor::numSlots> overview;
        std::array<int, 2> first { -1, -1 };
    };
    Tracks tracks();

    // GPU mode: the layers' lamps (folded: on the header line; open: by each column's title), as
    // the rails: lit as much as their grains light the window, an unlit ring when silent, a
    // tungsten ring when soloed, breathing while the layers are split again; only the sample's
    // layers, fading in and out with their count.
    void addLamps (std::vector<gssvis::ControlLight>& out, double now);

    // Every control shown (stage 4): what the GL draws of it (its body, its beads; the glint over
    // them), from where the component is and what it says. Knobs from their rotary area (as the
    // look's), lines from their track, pills from their bounds; the layers' lamps by their titles.
    // (clip: where the parent shows its children, content px; empty: anywhere)
    void collectControls (std::vector<gssvis::ControlLight>& out, juce::Component& parent, float alpha, juce::Rectangle<float> clip);

    void fillWindow (gssvis::Scene::Window& w, int slot, bool both, float mixB);

    // Classic's bands as rungs in the rails' strip (2026-11-07): those whose centres lie in the
    // plot and the nearest past each edge (their glow reaches in), lowest first.
    void fillRungs (gssvis::Scene::Window& w, const GssAudioProcessor::Overview& o, float ph) const;

    // A press on a window (stage 4): Position there (the user's change: one gesture until the
    // release), the key's tonic (octave 4) sounding until the release; that window's sample in
    // focus (Load, a drop, its key).
    void pressWindow (int slot, float x);
    void dragWindow (float x);
    void releaseWindow();
    int auditionNote() const { return 60 + juce::roundToInt (processor.getState().getRawParameterValue ("keyRoot")->load()); }

    // The window under a point (content px), or -1.
    int windowAt (juce::Point<int> p) const;
    // Where a file dropped at p goes (2026-11-07, the tracks' step 2): over a clip, that sample
    // (replaced, its clip where it was at the new one's length); elsewhere on a window, another
    // sample on its track from where it was dropped (its first, from the start, if it has none;
    // a full track: its last one replaced there); off the windows, the sample in focus.
    struct Drop
    {
        int slot = GssAudioProcessor::slotA;
        double start = 0.0;
    };
    Drop dropAt (juce::Point<int> p);

    // A sample's beads: laid once (on a worker), for the largest plot a window can have, in
    // random order, so a smaller plot shows the first of them (its area's share: the same density
    // at any size, nothing laid again while a window grows or shrinks). The previous ones (or
    // none) until they are.
    static constexpr float beadWidth = 1092.0f, beadHeight = 600.0f;
    std::shared_ptr<const std::vector<gssvis::Bead>> beadsFor (int slot, const std::shared_ptr<const GssAudioProcessor::Overview>& o);

    // Sample A or B in the view; Load, a dropped file and the sample key settings are its.
    void showSlot (int s);
    int slotShown() const noexcept { return view; }
    // What is chosen on SPACE and FX (kept when the content is made again for another look).
    const gssui::SpaceSelection& chosenInSpace() const noexcept { return spaceSelection; }
    void chooseInSpace (const gssui::SpaceSelection& chosen)
    {
        const int version = spaceSelection.version;
        spaceSelection = chosen;
        spaceSelection.version = std::max (version, chosen.version) + 1;  // (its views built again)
    }

    gssui::LookAndFeel& lookAndFeel;
    // The macros' links (EditorMacros.cpp).
    gssui::MacroLinking linking;
    void setLinking (int macro);  // (-1: done)
    void linkGesture (const juce::String& id, const std::vector<float>& places);  // (a control turned through these places)
    juce::String bannerSaid() const { return banner.said + " " + banner.count + " " + banner.hint; }
    int linksListed() const noexcept { return linksView ? linksShown : 0; }
    void paintOverChildren (juce::Graphics& g) override;
    // The routes (EditorRoutes.cpp; 2026-11-18, docs/art/mod_assign.html): the source being routed
    // (gssmod::Source; 0: none); a route's small knob turned, let go, double-clicked; a control
    // asked what moves it.
    void setArming (int source);
    int armedSource() const noexcept { return arming; }
    void routeTurned (int source, int target, float depth);
    void routeReleased (int source, int target);
    void routeRemoved (int source, int target);
    void controlAsked (juce::Slider&) override;
    void askControl (const juce::String& id);
    std::vector<int> routeAnchorTargets();             // (the targets shown now: a small knob can stand by each)
    std::vector<std::pair<int, int>> routeAnchorKinds();  // (tests: each with how it shows where it is taken: Anchor::Kind)
    juce::Point<float> routeMark (int target) const;      // (tests: where the bright mark of the one shown for that target is drawn; none: -1, -1)
    std::array<float, 3> routeShown (int target) const;  // (what a moved control wears: from, to, now; -1: nothing)
    // (2026-11-28, tests) the range handles shown, the one on a route's control, none at all
    int rangeGripsShown() const
    {
        int shown = 0;
        for (const auto& g : grips)
            shown += g->isVisible() && g->slot >= 0 ? 1 : 0;
        return shown;
    }
    RangeGrip* rangeGripFor (int slot)
    {
        for (auto& g : grips)
            if (g->isVisible() && g->slot == slot)
                return g.get();
        return nullptr;
    }
    void showRangeGrips (bool shown) { gripsShown = shown; }
    int routeKnobsBy (int source) const;               // (the small knobs shown by a source)
    int trayRows() const noexcept { return tray.isVisible() ? tray.rowsShown() : -1; }
    juce::String traySaid() const { return tray.isVisible() ? tray.titleShown() + " | " + tray.footShown() : juce::String(); }
    void pressTray (juce::Point<int> at) { tray.press (at); }
    juce::Rectangle<int> trayLamp (int row) const { return tray.lampOf (row); }
    juce::Rectangle<int> trayCross (int row) const { return tray.crossOf (row); }
    // The top bar's switch between the dark and the light look (the editor's: it changes every editor).
    ThemeSwitch themeSwitch;
    std::function<void()> onThemeSwitch;
    // Stage 4's layout: the pages, their sections (they fold), the segmented choices, what moved.
    std::array<juce::Component, 5> pages;  // MAIN, VOICE, MOD, SPACE, FX (2026-11-09)
    std::unique_ptr<Section> coreSec, harmonySec, layersSec, grainSec, vcoreSec, tempoSec, mcoreSec, matrixSec, mainMacroSec;
    std::function<juce::String()> tempoSummary;  // (2026-11-30: what tempo sync does, in VOICE's folded line)
    // (2026-11-26, docs/art/harmony_main.html) HARMONY: the chord as it comes in, what it is used as;
    // under Snap, where it pulls to. Its summary and the dots follow the processor (refreshHarmony).
    ChordDots chordDots;
    ChordTag chordTag;
    juce::Label chordUsing;
    std::array<juce::Label, 3> harmonyCaps;  // CHORD IN, SNAP, PITCH BEND
    void refreshHarmony();
    juce::String harmonyShown;
    juce::String harmonySaid() const;  // (what the folded header says, and the line beside the channel)
    // MAIN's macros (2026-11-14, the user's: the macros at MAIN's foot): the eight in a row, each its
    // knob, its name and its value beside it (named and linked on MOD).
    std::array<Knob, gssmod::numMacros> mainMacros;  // (2026-11-25: no longer shown; their values the bar's)
    MacroBar macroBar;
    int hoveredMacro = -1;  // (its controls lit on the page: the bar's cell under the mouse)
    void hoverMacro (int macro);
    void layoutMacroBar();
    void paintHeldBy (juce::Graphics& g);
    void showMacroLinks (int macro);           // (its count pressed: what it holds, each to let go)
    bool offerLetGo (const juce::MouseEvent& e);  // (a held control's right button: let it go)
    std::array<juce::Label, gssmod::numMacros> mainMacroValue;
    std::unique_ptr<gssui::Segmented> playheadSeg, layerModeSeg, qualitySeg, grainSeg;
    Bar outGain;
    juce::Label outCaption, stayLabel { {}, "raw" }, moveLabel { {}, "tuned" }, sampleCaptionB, alignCaptionB, layersCaption, sampleEqCaption,
        grainEveryCaption, everyCaption;
    juce::TextButton loadB { "Load B" }, addRoute { "+ Add route" };
    std::array<juce::TextButton, gssmod::numSlots> removeRoute;
    std::array<juce::Label, gssmod::numSlots> routeArrow;
    std::array<Toggle, GssAudioProcessor::layerControls> foldedMute, foldedSolo;
    struct Fold
    {
        bool open = true;
        float t = 1.0f;  // 0 folded .. 1 open (linear; eased when laid out)
    };
    std::array<Fold, 9> folds;  // the layers, each grain, harmony (snap's until 2026-11-26), tempo sync, (MOD's pitch bend until 2026-11-26), the routes; B open; SPACE's motion, processing
    bool bLoaded = false;
    float pageT = 1.0f;
    int pageFrom = 0, routesShown = 0;
    std::vector<int> lastRoutes;
    double lastAnimate = 0.0;
    // The tracks at the top (2026-11-13, docs/art/main_compact.html): A's and B's strips, the
    // mix left of them; under them, where there is room, the spectrum of the track chosen
    // (`view`): its window drawn, the other's not (its light still worked out).
    gssui::TrackStrip stripA { 0 }, stripB { 1 };
    std::unique_ptr<gssui::MixFader> mixFader;
    gssui::SampleView sample, sampleB;
    float spectrumT = 0.0f;   // the spectrum coming in under the strips, 0..1 (linear; eased when laid out)
    bool spectrumOn = false;  // drawn now
    // Whether the page's sections, where they are going, leave the spectrum its room.
    bool spectrumWanted() const;
    // A click on a track's strip. An empty track: a sample loaded into it. The spectrum not
    // shown: that track's, the page's open sections folded to make its room (remembered). That
    // track's spectrum shown already: the sections that click folded open again. The other
    // track's shown: this one's instead.
    void pickTrack (int track);
    struct FoldedByPick
    {
        int page = -1, bits = 0;
    } foldedByPick;
    bool bShown = false, auditioning = false;
    // (2026-11-25) What a press on the spectrum turns: Position, or the macro holding it (and its link).
    juce::RangedAudioParameter* pressTarget = nullptr;
    int pressMacro = -1;
    gss::MacroLinks::Link pressLink;
    void movePositionTo (float x);
    int pressedNote = -1;

private:
    // The layers' table (2026-11-14, docs/art/main_compact.html): a column a layer. At its head its
    // lamp, its number (title), M and S; under it a cell a row (a small fader, its value); at its
    // foot Freeze's lamp. The rows' names once, at the left.
    struct LayerColumn
    {
        juce::Label title;
        Bar offset, speed, spray, volume, mixB;
        Toggle freeze, mute, solo;
    };
    static constexpr int layerTableX = 100, layerColumnStep = 108, layerHeadY = 30, layerRowY = 56, layerRowStep = 25;
    std::array<juce::Label, 6> layerRows;
    // A name's width at the type's size for names (what a button or a caption needs).
    static int textWidth (const juce::String& text);

    GssAudioProcessor& processor;
    // The macros' links: every slider a macro can hold; each macro's Link key and count; the band;
    // the routes' section's two views and the chosen macro's links' rows; the control being turned.
    struct Linkable
    {
        juce::Slider* slider = nullptr;
        juce::String id, ownTip;
        juce::RangedAudioParameter* parameter = nullptr;
        std::function<juce::String (double)> ownText;
        int held = -1;
        float shownAt = -1.0f;
    };
    std::vector<Linkable> linkables;
    std::array<juce::TextButton, gssmod::numMacros> macroLink, macroCount;
    LinkBanner banner;
    juce::String bannerNote;
    juce::TextButton showRoutes { "Routes" }, showLinks { "Links of" };
    juce::ComboBox linksMacro;  // (2026-11-30) whose links: any macro, without linking it
    struct LinkRow
    {
        juce::String id;
        juce::Label where, from, to;
        RangeBar bar;
        juce::TextButton swap, remove;
    };
    std::array<LinkRow, gss::MacroLinks::maxPerMacro> linkRows;
    juce::Label linksHint;
    int macroChosen = 0, linksSeen = -1, linkingSeen = -2, linksShown = 0;
    int homesSeen = -1;  // (the macros' homes as their knobs have them: PluginProcessor.h, macroHome)
    // The routes: each source's plus key and its routes' small knobs; the list's rows; the layer over
    // everything (what a moved control wears, the small knobs while a source is routed, the tray).
    struct SourceUi
    {
        int source = 0, count = 0, shown = 0;
        PlusKey plus;
        juce::Label name, more;
        std::array<RouteKnob, 5> knobs;
    };
    std::array<SourceUi, 11> sourceUi;
    std::array<juce::ToggleButton, gssmod::numSlots> routeOnKey;
    std::array<juce::Label, gssmod::numSlots> routeSource, routeTarget;
    juce::Label routesHint, routesCount;
    RouteOverlay overlay;
    RouteTray tray;
    juce::String trayId;
    juce::Rectangle<int> trayBy;
    std::vector<std::unique_ptr<RouteKnob>> armKnobs;
    std::vector<std::unique_ptr<RangeGrip>> grips;  // (2026-11-28) a moved control's range, its ends dragged
    bool gripsShown = true;                          // (tests: none)
    struct TurnFrom
    {
        int source = -1, target = -1;
        float offset = 0.0f, depth = 0.0f;
    } turnFrom;  // (a small knob being turned: its route as the turn began)
    void placeGrips (const std::vector<GssAudioProcessor::Route>& now);
    struct Anchor
    {
        enum class Kind { knob, line, fader, other };  // (fader, 2026-11-21: the A / B mix, down its travel)
        juce::Component* control = nullptr;
        juce::String id;
        int target = -1;
        Kind kind = Kind::other;
        juce::Rectangle<int> box;
        juce::Point<float> centre;  // (a knob's; a line's left end; a fader's travel's top)
        float radius = 0.0f;        // (a knob's ring's; a line's length; a fader's travel's)
        bool moved = false;
        float low = 0.0f, high = 0.0f, now = 0.0f;
        float base = 0.0f;  // (where the control itself is, 0..1)
    };
    std::vector<Anchor> anchors;
    // Where a moved control's bright mark is drawn (content px): where the routes have it now.
    static juce::Point<float> routeMarkAt (const Anchor& a, float place);
    std::vector<GssAudioProcessor::Route> routesSeen;
    std::array<bool, gssmod::numMacros> macroMoved {};
    std::array<int, gssmod::numMacros> macroNowShown {};
    int arming = 0, anchorTick = 0, routeNamesSeen = -1, hoverTarget = -1;
    // (2026-11-30, the user: a moved knob's mark came a moment after the knob as HARMONY opened)
    // Set by every layout: the controls looked for again at the next tick, not up to six later.
    bool anchorsStale = false;
    bool playedShown = false;
    double hoverSince = 0.0, hoverLeft = 0.0;
    struct Closer final : public juce::MouseListener
    {
        Content* owner = nullptr;
        void mouseDown (const juce::MouseEvent&) override;
    } closer;
    void buildRoutes();
    void layoutRoutes();
    void refreshRoutes();
    void scanAnchors();
    void paintRoutes (juce::Graphics&);
    void showBand();
    void showTray (int target, const juce::String& id, juce::Rectangle<int> by, bool pin);
    void hideTray();
    juce::String targetSaid (int target) const;
    static juce::Point<int> smallKnobPlace (const Anchor&);
    // (a route's row in the list: everything of slot k that stands in it)
    std::vector<juce::Component*> routeRowParts (int k);
    bool linksView = false;
    struct Gesture
    {
        juce::String id;
        float low = 2.0f, high = -1.0f, oldFrom = 0.0f, oldTo = 1.0f;
        bool wasMine = false;
    } gesture;
    void buildMacros();
    void layoutMacros();
    void refreshMacros();
    void buildMode();
    void layoutSimple();
    void refreshSimple();
    juce::StringArray pickerList (int which) const;
    struct Picker
    {
        juce::Label caption, name;
        juce::TextButton prev, next;
        int at = -1;
    };
    std::array<Picker, 3> pickers;
    juce::TextButton presetPrev, presetNext;
    juce::Label presetName;
    int presetAt = -1;
    juce::Label simpleHint;  // (shown while no macro holds anything)
    juce::TextButton macroPresets { "Presets" };  // (MOD's macros: the panel's Macros tab)
    PresetSlot presetSlot;
    std::unique_ptr<PresetPanel> presetPanel;
    int presetTab = 0;
    // (2026-11-30, docs/art/presets_v2.html) Beside the slot: New sound, the library; at the right
    // the settings (a gear). The slot's name: the list under it (PresetDrop), from Factory,
    // Artists (all of theirs) or Yours.
    gsseditor::IconKey newKey { gsseditor::IconKey::Icon::plus }, libraryKey { gsseditor::IconKey::Icon::library }, gearKey { gsseditor::IconKey::Icon::gear };
    std::unique_ptr<PresetDrop> presetDrop;
    int dropSource = 0;  // (0 Factory, 1 Artists, 2 Yours)
    bool dropOpen() const noexcept { return presetDrop != nullptr && presetDrop->isVisible(); }
    void showDrop (bool open);
    void fillDrop();
    std::vector<PresetGroup> dropGroups (int source) const;
    std::array<juce::Array<juce::File>, 3> dropFiles() const;
    void newSound();
    void showSettings();
    juce::String presetNote, presetsSeen;
    bool presetNoteBad = false;
    double presetNoteUntil = 0.0;
    void buildPresets();
    void layoutPresets();
    void refreshPresets();
    void fillPresets();
    std::vector<PresetGroup> presetGroups (int tab) const;
    static juce::File presetFile (int tab, const juce::String& legal);  // (where a preset of that name is kept)
    bool carriesSamples (const juce::File& file) const;
    mutable std::map<juce::String, std::pair<juce::String, bool>> samplesKnown;  // (a whole preset's file: as it was when asked, and whether it carries its samples)
    void loadPresetEntry (const PresetEntry& entry, bool andClose);
    // (2026-11-23) The whole presets by where they come from ("factory", "artist:<name>", "yours",
    // "old"; none chosen yet: the factory's if there are any, else the user's), and by kind and style.
    juce::String presetSource;
    juce::String presetSourceNow() const;
    std::vector<PresetSource> presetSources() const;
    juce::File presetSourceFolder (const juce::String& key) const;
    juce::Array<juce::File> presetsListed() const;  // (the source's, the panel's filters on them)
    GssAudioProcessor::PresetInfo infoOf (const juce::File& file) const;
    mutable std::map<juce::String, std::pair<juce::String, GssAudioProcessor::PresetInfo>> infoKnown;  // (as samplesKnown)
    // A gesture given up (another begun, the linking done, the content going): its link, let go for
    // the turning, held again as it was.
    void gestureDropped();
    void gestureBegan (const juce::String& id);
    void gestureMoved (const juce::String& id, float place);
    void gestureEnded (const juce::String& id);
    void sliderValueChanged (juce::Slider*) override;
    void sliderDragStarted (juce::Slider*) override;
    void sliderDragEnded (juce::Slider*) override;
    juce::TextButton load { "Load sample..." }, relocate { "Relocate..." };
    juce::TextButton dice { "Randomize" }, reset { "Reset" };
    std::array<juce::TextButton, GssAudioProcessor::numSlots> tabs { juce::TextButton { "A" }, juce::TextButton { "B" } };
    juce::TextButton clearB { "Clear B" };
    juce::Label status, targetCaption, sampleCaption, alignCaption, randomCaption, envelopeCaption;
    juce::Label gainACaption, gainBCaption;
    Bar gainA, gainB;
    Toggle match;
    int view = GssAudioProcessor::slotA;
    Choice layerMode;
    juce::Slider layersCount;
    std::unique_ptr<Apvts::SliderAttachment> layersAttachment;
    juce::TextButton splitAgain { "Split again" }, clearPoints { "Clear points" };
    std::array<juce::TextButton, gss::PlayheadCurves::count> curveTabs;
    gssui::CurveView curveView;
    Knob curveTilt, curveBend;
    juce::Label curveHint;
    int curveShown = 0;
    bool curvesShown = false, classicShown = false;
    juce::Label bandsCaption;  // Classic: what it splits into (the layers' header)
    int layersHeaderEnd = 0;
    float rungsAlpha = 0.0f;   // Classic's rungs in the windows' strips (fading)
    // Pages.
    std::array<juce::TextButton, 5> pageTabs;
    // The SPACE page (2026-11-07, stage 5f).
    gssui::SpaceView spaceView;
    // SPACE and FX (2026-11-09): their controls, one selection for both.
    gssui::SpaceSelection spaceSelection;
    std::unique_ptr<gssui::SpaceControls> spaceControls, fxControls;
    float mainShown = 1.0f;  // MAIN's share of the page (the glint's)
    bool spaceShown = false;  // the room over the windows' place (the scene's room slab)
    // A parameter set from the room's mouse, only when it changes (a host recording automation
    // writes only the lanes that move).
    static void setIfChanged (juce::RangedAudioParameter* p, float value);
    // A cloud's three place parameters (which: a layer 0..7, SpaceView::attacks, ::whole); an
    // object's (the well's and a pane's x, distance, size; the strings' distance).
    std::vector<juce::RangedAudioParameter*> roomParams (int which) const;
    std::vector<juce::Component*> mainParts, voiceParts, modParts;
    int page = 0;
    // The Voice page.
    Choice filterType, quality, densityNote;
    Knob filterCutoff, filterResonance, filterKeyTrack, filterVelocity, width, balance, randomAmount, onsetRandom, snapSpeed, noiseTune;
    // (2026-11-30, docs/art/envelope_grain_views.html, B for both) ENVELOPE's line under its knobs;
    // EACH GRAIN's window at the left of its knobs (folded: its grains on the header); their ticks.
    gssui::EnvelopeLine envelopeLine;
    gssui::GrainGlimpse grainGlimpse;
    bool grainHeaderMoving = false;
    void refreshGlimpses (const GssAudioProcessor::Playheads& heads, double now);
    Toggle freezeOnRelease, lowLatency, fixedSeed, autoLevel, speedSync, densitySync, beatJump;
    juce::Slider speedBars, jumpBeats, pitchSteps;
    std::unique_ptr<Apvts::SliderAttachment> speedBarsAttachment, jumpBeatsAttachment, pitchStepsAttachment;
    juce::Label qualityCaption, barsCaption, beatsCaption, pitchCaption;
    // The Mod page.
    struct LfoUi
    {
        juce::Label title;
        Choice shape;
        // (2026-11-19) Rate in Hz, or with Sync its note value (lfoNBeat): one shown at a time, in
        // the same place, so that a macro links the one turned.
        Knob rate, beat;
        int syncShown = -1;
        Toggle sync, retrigger, drunk;  // (2026-11-28: drunk, on a random shape)
        int randomShown = -1;
    };
    struct EnvUi
    {
        juce::Label title;
        std::array<Knob, 4> knobs;
    };
    struct SlotUi
    {
        juce::Label number;
        Choice source, target;
        Bar depth;         // (its parameter; 2026-11-28: the row shows `range`, the two ends dragged)
        RouteRange range;
    };
    std::array<LfoUi, gssmod::numLfos> lfoUi;
    std::array<EnvUi, gssmod::numEnvelopes> envUi;
    std::array<Knob, gssmod::numMacros> macros;
    Knob bendRange;
    Toggle bendSteps;
    Choice chordInput;  // (2026-11-23) the chord input's channel
    Toggle snapChord;   // (2026-11-25) Snap to the chord input's notes
    Bar layersLowOff, layersHighOff;  // (2026-11-25) the layers off from the bottom, from the top
    juce::Label layersLowCaption, layersHighCaption;
    juce::Label chordInputCaption;
    std::array<SlotUi, gssmod::numSlots> slotUi;
    std::unique_ptr<juce::FileChooser> chooser;
    Choice key, mode, sampleKey, align, sampleKeyB, alignB, playheadMode, grainEnvelope;
    Knob shape, position, speed, spray, protect, density, length, snap, velocity, attack, decay, sustain, release, gain;
    Knob randomOffset, randomSpeed, randomSpray;
    Knob skew, skewRandom, lengthRandom, volumeRandom, panRandom, reverse, octave;
    juce::Label vertical { {}, "vertical" }, horizontal { {}, "horizontal" };
    Toggle runFree, loop, limiter, onHits;
    std::array<LayerColumn, GssAudioProcessor::layerControls> columns;
    std::array<gss::Particle, 2048> particles {};
    int layersShown = 6;
    // The layers' rails and lamps (2026-11-07, docs/art/layer_states.html): each window's rails as
    // shown (fading in turn as the layers' count changes, sliding to their places), the lamps'
    // fades (A's layers), the lamps' light (the GL thread's), whether each sample is being
    // analysed, the mute / solo state the header was painted with.
    struct RailShown
    {
        float x = 0.0f, low = 0.0f, high = 0.0f, light = 0.5f, alpha = 0.0f;
    };
    std::array<std::array<RailShown, gssvis::Scene::maxRails>, 2> railsShown {};
    std::array<int, 2> railCount {};
    std::array<double, 2> railsSince {};
    std::array<float, GssAudioProcessor::layerControls> lampAlpha {};
    int lampCount = 0;
    double lampsSince = 0.0;
    std::array<bool, 2> busyShown {};
    std::uint32_t layerStatePainted = 0xffffffffu;
    std::array<std::atomic<float>*, GssAudioProcessor::spaceLayers> muteParams {}, soloParams {};  // (every layer's, 2026-11-10)
    const LiveLight* lampLight = nullptr;
    double heldTimeline = 0.0;  // the timeline's length while a clip is dragged
    static constexpr float foldedLampsX = 560.0f, foldedLampsStep = (1176.0f - 560.0f) / 8.0f;
    // GPU mode's scene.
    bool gpu = false;
    std::array<std::shared_ptr<const GssAudioProcessor::Overview>, 2> shownOverview;
    struct BeadSlot
    {
        std::shared_ptr<const GssAudioProcessor::Overview> overview, pendingOverview;
        std::shared_ptr<const std::vector<gssvis::Bead>> beads;
        std::future<std::shared_ptr<const std::vector<gssvis::Bead>>> pending;
        std::shared_ptr<std::atomic<bool>> cancel;  // (set: the worker stops early, the editor closing)
    };
    std::array<BeadSlot, GssAudioProcessor::numSlots> beadSlots;
    // (2026-11-10) The GPU room's floor beads as the renderer's beads (made again when the room's change).
    std::shared_ptr<const std::vector<gssvis::RoomLight::FloorBead>> roomFloorFrom;
    std::shared_ptr<const std::vector<gssvis::Bead>> roomFloor;
};
