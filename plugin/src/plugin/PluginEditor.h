#pragma once

#include "plugin/SpaceControls.h"
#include "plugin/SpaceView.h"

#include "plugin/LiveLight.h"
#include "plugin/PluginProcessor.h"
#include "plugin/ResinRenderer.h"
#include "plugin/Ui.h"
#include "plugin/TrackStrip.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

namespace gsseditor
{
class PresetPanel;
class PresetDrop;
class RangeGrip;
}

// The editor (stage 3: a simple one, before stage 4's): the keys (the target, the sample's own
// and how it is aligned; A's or B's as shown), the sample view (A or B) (drop an audio file anywhere on the editor to load
// it; its layers' spectra, the playheads and the grains as they sound), the main controls under
// it with the grain shape large in the middle (the playhead panel also draws the layers apart
// at random), each grain's randoms, one column per layer (its A/B, its playhead's offset, speed,
// spray and volume, freeze, mute, solo); over the playhead row the A/B mix, matching and gains. Laid out at baseWidth x baseHeight and scaled as a whole
// (60 .. 200 %). The view follows the processor 50 times a second.
class GssAudioProcessorEditor final : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    // (2026-11-25, docs/art/macro_bar.html: the pages 680 high as before, the macros' bar under them)
    static constexpr int baseWidth = 1200, baseHeight = 740;
    // The simple mode (2026-11-14, docs/art/simple_dome.html): a smaller window. An editor opens in
    // the mode its project last had; a new one, in the mode last used anywhere (the settings that
    // belong to no project); the very first, simple (tests: firstModeSimple false).
    static constexpr int simpleWidth = 900, simpleHeight = 520;
    static bool firstModeSimple;
    // The window's size when it opens or changes mode: the scale asked for, but no wider than 95 % of
    // the screen and no higher than 90 % of it (the bounds a window may use), and between 0.6 and 2.
    // Tests switch the screen's part off (fitsToScreen false): what they measure is the design, on
    // whatever screen the machine has (the macOS machine's is small: the window opened at 81 %).
    static float scaleThatFits (float wanted, int width, int height, float screenWidth, float screenHeight) noexcept
    {
        const float fits = std::min (screenWidth * 0.95f / static_cast<float> (width), screenHeight * 0.9f / static_cast<float> (height));
        return std::clamp (std::min (wanted, fits), 0.6f, 2.0f);
    }
    static bool fitsToScreen;
    bool simpleMode() const noexcept { return simple; }
    void setMode (bool simpleNow);
    int designWidth() const noexcept { return simple ? simpleWidth : baseWidth; }
    int designHeight() const noexcept { return simple ? simpleHeight : baseHeight; }
    // Tests: a picker of the simple mode stepped (0 SPACE, 1 FX, 2 the macros); what it says.
    juce::String stepPickerForTests (int which, int direction);

    explicit GssAudioProcessorEditor (GssAudioProcessor&);
    ~GssAudioProcessorEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;

    // Audio files dragged from the desktop or a host's browser.
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray& files, int x, int y) override;
    void fileDragMove (const juce::StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;
    static bool isAudioFile (const juce::String& path);

    // Tests: the view (A's, or a slot's), and one refresh now (instead of waiting for the timer,
    // shown or not); a press on a window at x (0..1 across its plot) and its release.
    gssui::SampleView& sampleView() noexcept;
    gssui::SampleView& sampleViewOf (int slot) noexcept;
    // Tests: the SPACE page's room (2026-11-07), and whether the windows show (else the room).
    gssui::SpaceView& spaceView() noexcept;
    bool windowsShown() const noexcept;  // (the tracks at the top: not the room)
    // The tracks at the top (2026-11-13): a track's strip (0 A, 1 B), and whose spectrum is drawn
    // under them (its slot; -1: none, no room for it).
    gssui::TrackStrip& trackStrip (int track) noexcept;
    int spectrumShown() const noexcept;
    void pressWindow (int slot, float x);
    // Tests: how much light a window sheds now (0..1, as its grains light it) and the share of it they cover.
    float windowLight (int slot) const noexcept;
    float windowCoverage (int slot) const noexcept;
    void releaseWindow();
    void refreshNow();
    // The other look (dark or light, 2026-11-14): for every editor open in this process, and written
    // to the settings that belong to no project (the next editor anywhere opens in it).
    void switchTheme();
    int pageShownForTests() const noexcept;
    // Tests: the page asked for is the one shown, whole (nothing of the page before left fading, the
    // spectrum's window as this page has it);
    // a fold is where it is going (not on its way).
    bool pageSettledForTests() const noexcept;
    bool foldSettledForTests (int fold) const noexcept;
    // A layer's light in the room (2026-11-14): as its grains light A's window; or, as far as the mix
    // is on B (whose window the room stands in: its grains' light is not worked out), as the sound is.
    static float roomLightOf (float fromA, float shareOfB, float sounding) noexcept { return std::max (fromA, shareOfB * sounding); }
    void toggleFoldForTests (int fold);
    // The macros' links (2026-11-14): the macro being linked (-1: none); tests: a control turned
    // through these places (0..1 of its range) as by hand, what the band says, the links listed.
    int linkingMacro() const noexcept;
    void setLinkingForTests (int macro);
    void hoverMacroForTests (int macro);  // (2026-11-25: as the mouse over its cell in the bar)
    void beginLinkGestureForTests (const juce::String& id);  // (pressed and not yet let go)
    void linkGesture (const juce::String& id, const std::vector<float>& places);
    juce::String linkBannerSaid() const;
    // The routes (2026-11-18, EditorRoutes.cpp): the source being routed (gssmod::Source; 0: none);
    // tests: a source taken up, the targets shown now, the small knob by one of them turned as by
    // hand (and let go), what a moved control wears (from, to, now), the small knobs by a source,
    // a control asked what moves it and the tray that answers.
    int armedSource() const noexcept;
    void armForTests (int source);
    std::vector<int> routeAnchorTargets();
    std::vector<std::pair<int, int>> routeAnchorKindsForTests();  // (target, how it shows it: 0 a ring, 1 a line, 2 a fader, 3 a mark only)
    juce::Point<float> routeMarkForTests (int target) const;      // (where its bright mark is drawn, the content's px; none: -1, -1)
    juce::Rectangle<int> mixFaderBoundsForTests() const;
    void showCurveForTests (int curve);
    void turnRouteKnobForTests (int source, int target, float depth, bool letGo);
    std::array<float, 3> routeShownForTests (int target) const;
    int routeKnobsByForTests (int source) const;
    void askControlForTests (const juce::String& id);
    int routeTrayRowsForTests() const;
    juce::String routeTraySaidForTests() const;
    void pressRouteTrayForTests (int row, bool cross);
    // (2026-11-28) A moved control's range handles: how many show, the one on a route's control, and
    // none at all (a test that reads the marks' own pixels).
    int rangeGripsShownForTests() const;
    gsseditor::RangeGrip* rangeGripForTests (int slot);
    void showRangeGripsForTests (bool shown);
    // The presets (2026-11-18, EditorPresets.cpp): the panel's tab (-1: closed); tests: the panel
    // shown at a tab or closed, the panel itself, what the slot says, one of its four parts pressed.
    int presetsTabShown() const noexcept;
    void showPresetsForTests (int tab);
    gsseditor::PresetPanel* presetPanelForTests() noexcept;
    juce::String presetSlotSaid() const;
    void pressPresetSlotForTests (int zone);
    // (2026-11-30) the library's key pressed; the top bar's list (shown or not)
    void pressPresetLibraryForTests();
    gsseditor::PresetDrop* presetDropForTests() noexcept;
    int linksListed() const noexcept;
    // Tests: what the layers' header says after its controls (Classic: what it splits into; empty
    // in Modern), "dimmed" added while the layers' count and Split again are off.
    juce::String layersHeaderForTests() const;
    // Tests: a scene chosen in the SPACE page's menu (as a click there); what the menu says then.
    juce::String chooseSceneForTests (int index);
    // Tests: an OBJECTS column's head clicked (0 the well, 1 the fog, 2 the strings, 3.. the
    // panes); whether SPACE's objects' section shows (its view chosen).
    void toggleObjectForTests (int column);
    bool objectsSectionShown() const noexcept;
    // Tests (2026-11-09): SPACE's or FX's controls under the room.
    gssui::SpaceControls& spaceControlsForTests (bool fx) noexcept;
    // Sample A or B in the view (as its tab does).
    void showSlot (int slot);
    // Main, Voice or Mod below it (as the page tabs do).
    void showPage (int page);
    // The GPU view (S3-8) drawing the sample window (false: the software view); tests: its
    // frames, why it failed, a frame's pixels (asked for, then taken once drawn).
    bool gpuViewActive() const noexcept;
    int gpuFrames() const noexcept { return resin.framesDrawn(); }
    juce::String gpuFailure() const { return resin.failureReason(); }
    void requestGpuSnapshot() noexcept { resin.requestSnapshot(); }
    bool takeGpuSnapshot (juce::Image& out) { return resin.takeSnapshot (out); }

private:
    class Content;
    void timerCallback() override;
    int dropSlot (int x, int y) const;
    void updateGpu();
    void stopGpu();
    // The content made (again: the theme changed; what it was built with is in the old colours).
    void makeContent();

    GssAudioProcessor& processor;
    bool simple = false;
    void sizeForMode (float scale);
    gssui::LookAndFeel lookAndFeel;
    std::unique_ptr<Content> content;
    juce::TooltipWindow tooltips { this, 700 };
    // The GPU view: the context attached to the editor (it has no transform; the content's goes
    // to the renderer), on once it draws, off after a failure; its moving part drawn at each
    // frame's own time (LiveLight).
    gssvis::ResinRenderer resin;
    LiveLight live { processor };
    const bool logFrames = gssvis::FrameLog::get().enabled();  // (GSS_FRAME_LOG: each tick timed)
    gssvis::FrameSeries timerTicks { "timer" }, sceneTicks { "scene" };
    juce::OpenGLContext glContext;
    bool glAttached = false, gpuActive = false;
    double shownSince = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GssAudioProcessorEditor)
};
