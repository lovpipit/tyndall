#include "plugin/PluginEditor.h"
#include "plugin/Layout.h"

#include "core/engine/SpaceScenes.h"
#include "core/engine/TimeBands.h"
#include "plugin/SpaceControls.h"
#include "plugin/SpaceView.h"

#include <array>
#include <future>
#include <vector>

#include "plugin/EditorContent.h"
#include "plugin/Settings.h"

// The content is in EditorContent.h (EditorContent.cpp, EditorLayout.cpp, EditorRefresh.cpp, EditorScene.cpp);
// its widgets in EditorWidgets.h.

namespace
{
// The editors open in this process (the message thread's): a change of look reaches them all.
juce::Array<GssAudioProcessorEditor*>& openEditors()
{
    static juce::Array<GssAudioProcessorEditor*> all;
    return all;
}
// The look chosen in this process when the settings' file could not be written (else null: the
// file says it): an editor opened later keeps it instead of falling back to the dark look.
const gssui::Theme*& unsavedLook()
{
    static const gssui::Theme* look = nullptr;
    return look;
}
} // namespace

bool GssAudioProcessorEditor::firstModeSimple = true;
bool GssAudioProcessorEditor::fitsToScreen = true;

void GssAudioProcessorEditor::makeContent()
{
    // (what only the content knows, kept across: the page, the track chosen, what a strip's click
    // folded, what is chosen on SPACE and FX)
    const bool again = content != nullptr;
    const int pageBefore = again ? content->pageShown() : 0, slotBefore = again ? content->slotShown() : GssAudioProcessor::slotA;
    const auto foldedBefore = again ? content->foldedByPick : Content::FoldedByPick {};
    const auto openedBefore = again ? content->openedOrder : std::vector<int> {};
    const auto chosenBefore = again ? content->chosenInSpace() : gssui::SpaceSelection {};
    content = nullptr;
    lookAndFeel.applyTheme();
    content = std::make_unique<Content> (processor, lookAndFeel, simple);
    content->onModeSwitch = [safe = juce::Component::SafePointer<GssAudioProcessorEditor> (this)] (bool simpleNow) {
        juce::MessageManager::callAsync ([safe, simpleNow] {
            if (safe != nullptr)
                safe->setMode (simpleNow);
        });
    };
    content->setLampLight (&live);
    content->onThemeSwitch = [safe = juce::Component::SafePointer<GssAudioProcessorEditor> (this)] {
        // (not from inside the button's own click: the content, the button with it, is made again)
        juce::MessageManager::callAsync ([safe] {
            if (safe != nullptr)
                safe->switchTheme();
        });
    };
    addAndMakeVisible (*content);
    content->setGpu (gpuActive);
    if (again)
    {
        content->chooseInSpace (chosenBefore);
        if (pageBefore != 0)
            content->showPage (pageBefore);
        if (slotBefore != content->slotShown())
            content->showSlot (slotBefore);
        content->foldedByPick = foldedBefore;
        content->openedOrder = openedBefore;
    }
    resized();
    sendLookAndFeelChange();
    repaint();
}

void GssAudioProcessorEditor::sizeForMode (float scale)
{
    const int w = designWidth(), h = designHeight();
    setResizeLimits (w * 3 / 5, h * 3 / 5, w * 2, h * 2);
    if (auto* sizes = getConstrainer())
        sizes->setFixedAspectRatio (static_cast<double> (w) / h);
    const auto* display = fitsToScreen ? juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() : nullptr;
    // (no screen to fit, or none asked for: one so large that only the asked scale counts)
    scale = display != nullptr ? scaleThatFits (scale, w, h, display->userBounds.getWidth(), display->userBounds.getHeight()) : scaleThatFits (scale, w, h, 1.0e6f, 1.0e6f);
    setSize (juce::roundToInt (static_cast<float> (w) * scale), juce::roundToInt (static_cast<float> (h) * scale));
}

void GssAudioProcessorEditor::setMode (bool simpleNow)
{
    if (simpleNow == simple)
        return;
    const float scale = processor.getEditorScale() > 0.0f ? processor.getEditorScale() : 1.0f;
    simple = simpleNow;
    gss::settings::set ("mode", simple ? "simple" : "pro");
    processor.setEditorMode (simple ? 1 : 0);
    makeContent();
    sizeForMode (scale);
    resized();
}

juce::String GssAudioProcessorEditor::stepPickerForTests (int which, int direction)
{
    content->stepPicker (which, direction);
    return content->pickedName (which);
}

void GssAudioProcessorEditor::switchTheme()
{
    const auto& next = gssui::theme().isLight ? gssui::Theme::dark() : gssui::Theme::light();
    unsavedLook() = gss::settings::set ("theme", next.isLight ? "light" : "dark") ? nullptr : &next;
    gssui::useTheme (next);
    for (auto* editor : openEditors())
        editor->makeContent();
}

int GssAudioProcessorEditor::pageShownForTests() const noexcept
{
    return content->pageShown();
}

bool GssAudioProcessorEditor::pageSettledForTests() const noexcept
{
    return content->pageSettled();
}

bool GssAudioProcessorEditor::foldSettledForTests (int fold) const noexcept
{
    return content->foldSettled (fold);
}

void GssAudioProcessorEditor::toggleFoldForTests (int fold)
{
    content->toggleFold (fold);
}

void GssAudioProcessorEditor::setLinkingForTests (int macro)
{
    content->setLinking (macro);
}

void GssAudioProcessorEditor::hoverMacroForTests (int macro)
{
    content->hoverMacro (macro);
}

void GssAudioProcessorEditor::beginLinkGestureForTests (const juce::String& id)
{
    content->linking.began (id);
}

int GssAudioProcessorEditor::linkingMacro() const noexcept
{
    return content->linking.macro;
}

void GssAudioProcessorEditor::linkGesture (const juce::String& id, const std::vector<float>& places)
{
    content->linkGesture (id, places);
}

juce::String GssAudioProcessorEditor::linkBannerSaid() const
{
    return content->bannerSaid();
}

int GssAudioProcessorEditor::armedSource() const noexcept
{
    return content->armedSource();
}

void GssAudioProcessorEditor::armForTests (int source)
{
    content->setArming (source);
}

std::vector<int> GssAudioProcessorEditor::routeAnchorTargets()
{
    return content->routeAnchorTargets();
}

std::vector<std::pair<int, int>> GssAudioProcessorEditor::routeAnchorKindsForTests()
{
    return content->routeAnchorKinds();
}

juce::Point<float> GssAudioProcessorEditor::routeMarkForTests (int target) const
{
    return content->routeMark (target);
}

juce::Rectangle<int> GssAudioProcessorEditor::mixFaderBoundsForTests() const
{
    return content->mixFader != nullptr ? content->mixFader->getBounds() : juce::Rectangle<int>();
}

void GssAudioProcessorEditor::showCurveForTests (int curve)
{
    content->showCurve (curve);
}

void GssAudioProcessorEditor::turnRouteKnobForTests (int source, int target, float depth, bool letGo)
{
    content->routeTurned (source, target, depth);
    if (letGo)
        content->routeReleased (source, target);
}

std::array<float, 3> GssAudioProcessorEditor::routeShownForTests (int target) const
{
    return content->routeShown (target);
}

int GssAudioProcessorEditor::rangeGripsShownForTests() const
{
    return content->rangeGripsShown();
}

gsseditor::RangeGrip* GssAudioProcessorEditor::rangeGripForTests (int slot)
{
    return content->rangeGripFor (slot);
}

void GssAudioProcessorEditor::showRangeGripsForTests (bool shown)
{
    content->showRangeGrips (shown);
    content->refresh();
}

int GssAudioProcessorEditor::routeKnobsByForTests (int source) const
{
    return content->routeKnobsBy (source);
}

void GssAudioProcessorEditor::askControlForTests (const juce::String& id)
{
    content->askControl (id);
}

int GssAudioProcessorEditor::routeTrayRowsForTests() const
{
    return content->trayRows();
}

juce::String GssAudioProcessorEditor::routeTraySaidForTests() const
{
    return content->traySaid();
}

void GssAudioProcessorEditor::pressRouteTrayForTests (int row, bool cross)
{
    content->pressTray ((cross ? content->trayCross (row) : content->trayLamp (row)).getCentre());
}

int GssAudioProcessorEditor::presetsTabShown() const noexcept
{
    return content->presetsTab();
}

void GssAudioProcessorEditor::showPresetsForTests (int tab)
{
    content->showPresets (tab);
}

gsseditor::PresetPanel* GssAudioProcessorEditor::presetPanelForTests() noexcept
{
    return content->presetsPanel();
}

juce::String GssAudioProcessorEditor::presetSlotSaid() const
{
    return content->presetsSlot().shownForTests();
}

void GssAudioProcessorEditor::pressPresetSlotForTests (int zone)
{
    content->presetsSlot().press (static_cast<gsseditor::PresetSlot::Zone> (zone));
}

void GssAudioProcessorEditor::pressPresetLibraryForTests()
{
    if (auto& key = content->libraryKeyForTests(); key.onClick)
        key.onClick();  // (as a press: at once, not posted)
}

gsseditor::PresetDrop* GssAudioProcessorEditor::presetDropForTests() noexcept
{
    return content->presetDropForTests();
}

int GssAudioProcessorEditor::linksListed() const noexcept
{
    return content->linksListed();
}

GssAudioProcessorEditor::GssAudioProcessorEditor (GssAudioProcessor& p) : AudioProcessorEditor (p), processor (p)
{
    // The look the settings say (the other editors open in this process follow, if it is another).
    {
        const auto& wanted = unsavedLook() != nullptr ? *unsavedLook()
                             : gss::settings::get ("theme", "dark") == "light" ? gssui::Theme::light() : gssui::Theme::dark();
        if (&gssui::theme() != &wanted)
        {
            gssui::useTheme (wanted);
            for (auto* editor : openEditors())
                editor->makeContent();
        }
        openEditors().add (this);
    }
    // The size it had last time (saved with the project), else 100 %; never larger than the
    // screen's usable area. Read first: the limits below resize the editor (and resized()
    // records the scale).
    float scale = p.getEditorScale() > 0.0f ? p.getEditorScale() : 1.0f;
    // The mode: the project's, else the one last used anywhere, else (the very first time) simple.
    {
        const int saved = p.getEditorMode();
        const juce::String last = gss::settings::get ("mode", firstModeSimple ? "simple" : "pro");
        simple = saved >= 0 ? saved == 1 : last == "simple";
    }
    setLookAndFeel (&lookAndFeel);
    makeContent();
    setResizable (true, true);
    sizeForMode (scale);
    // The GPU view (S3-8): unless told not to (GSS_SOFTWARE_VIEW), the editor drawn through
    // OpenGL, the sample window by the resin renderer once it draws (updateGpu).
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SOFTWARE_VIEW", {}).isEmpty())
    {
        resin.setContext (&glContext);
        resin.setLiveSource (&live);
        glContext.setRenderer (&resin);
        glContext.setPreferredVersion ({ 3, 2 });
        glContext.setPreferredProfile (juce::OpenGLProfile::core);
        glContext.setComponentPaintingEnabled (true);
        glContext.setContinuousRepainting (true);  // (the frames need no message lock; triggerRepaint would take it)
        glContext.attachTo (*this);
        glAttached = true;
    }
    startTimerHz (60);
}

GssAudioProcessorEditor::~GssAudioProcessorEditor()
{
    openEditors().removeFirstMatchingValue (this);
    stopTimer();
    if (glAttached)
        glContext.detach();  // (before the renderer and the components it draws go)
    content = nullptr;  // before the look and feel it uses (a member declared before it)
    setLookAndFeel (nullptr);
}

void GssAudioProcessorEditor::paint (juce::Graphics& g)
{
    if (! gpuActive)
        g.fillAll (gssui::colours::background);  // (GPU: the GL's)
}

void GssAudioProcessorEditor::resized()
{
    if (content == nullptr || getWidth() <= 0 || getHeight() <= 0)
        return;
    // Whichever side is tighter (a host may not keep the aspect ratio), centred.
    const float w = static_cast<float> (designWidth()), h = static_cast<float> (designHeight());
    const float scale = std::min (static_cast<float> (getWidth()) / w, static_cast<float> (getHeight()) / h);
    content->setBounds (0, 0, designWidth(), designHeight());
    content->setTransform (juce::AffineTransform::scale (scale).translated ((static_cast<float> (getWidth()) - w * scale) * 0.5f,
                                                                            (static_cast<float> (getHeight()) - h * scale) * 0.5f));
    processor.setEditorScale (scale);
}

gssui::SampleView& GssAudioProcessorEditor::sampleView() noexcept
{
    return content->sample;
}

gssui::SpaceView& GssAudioProcessorEditor::spaceView() noexcept
{
    return content->room();
}

bool GssAudioProcessorEditor::windowsShown() const noexcept
{
    return content->stripA.isVisible();
}

gssui::TrackStrip& GssAudioProcessorEditor::trackStrip (int track) noexcept
{
    return track == 1 ? content->stripB : content->stripA;
}

int GssAudioProcessorEditor::spectrumShown() const noexcept
{
    return content->spectrumOn ? content->slotShown() : -1;
}

gssui::SampleView& GssAudioProcessorEditor::sampleViewOf (int slot) noexcept
{
    return slot == GssAudioProcessor::slotB ? content->sampleB : content->sample;
}

juce::String GssAudioProcessorEditor::layersHeaderForTests() const
{
    return content->layersHeaderSaid();
}

juce::String GssAudioProcessorEditor::chooseSceneForTests (int index)
{
    content->controlsOf (false).applyScene (index);
    return juce::String ("Scene: ") + gss::spaceScene (std::clamp (index, 0, gss::numSpaceScenes - 1), gss::InstrumentSettings::maxLayers).name;
}

void GssAudioProcessorEditor::toggleObjectForTests (int column)
{
    // (0 the well, 1 the fog, 2 the strings, 3.. the panes: switched off, or on again)
    static const char* ids[] { "wellOn", "fogOn", "stringsOn", "glass1On", "glass2On", "glass3On" };
    const int c = std::clamp (column, 0, 5);
    const int object = c == 0 ? gssui::SpaceView::wellObject : c == 1 ? gssui::SpaceView::fogObject : c == 2 ? gssui::SpaceView::stringsObject
                                                                                                             : gssui::SpaceView::paneObject + c - 3;
    const bool on = processor.getState().getRawParameterValue (ids[c])->load() > 0.5f;
    content->controlsOf (true).setObject (object, ! on);
}

gssui::SpaceControls& GssAudioProcessorEditor::spaceControlsForTests (bool fx) noexcept
{
    return content->controlsOf (fx);
}

bool GssAudioProcessorEditor::objectsSectionShown() const noexcept
{
    return content->objectsShown();
}

float GssAudioProcessorEditor::windowLight (int slot) const noexcept
{
    return live.light (slot);
}

float GssAudioProcessorEditor::windowCoverage (int slot) const noexcept
{
    return live.coverage (slot);
}

void GssAudioProcessorEditor::pressWindow (int slot, float x)
{
    content->pressWindow (slot, x);
}

void GssAudioProcessorEditor::releaseWindow()
{
    content->releaseWindow();
}

void GssAudioProcessorEditor::refreshNow()
{
    content->refresh();
}

void GssAudioProcessorEditor::showSlot (int slot)
{
    content->showSlot (slot);
}

void GssAudioProcessorEditor::showPage (int page)
{
    content->showPage (page);
}

void GssAudioProcessorEditor::timerCallback()
{
    if (! isShowing())
        return;
    if (logFrames)
        timerTicks.begin();
    content->refresh();
    if (logFrames)
        sceneTicks.begin();
    updateGpu();
    if (logFrames)
    {
        sceneTicks.end();
        timerTicks.end();
    }
}

// The GPU view: on once the renderer has drawn a frame; off for good (the software view) when
// it fails or draws nothing for 2.5 s after the editor shows. While on, each tick's scene.
void GssAudioProcessorEditor::updateGpu()
{
    if (! glAttached)
        return;
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    if (shownSince <= 0.0)
        shownSince = now;
    if (resin.failed() || (resin.framesDrawn() == 0 && now - shownSince > 2.5))
    {
        stopGpu();
        return;
    }
    if (! gpuActive && resin.framesDrawn() > 0)
    {
        gpuActive = true;
        content->setGpu (true);
        repaint();
    }
    gssvis::Scene scene;
    if (gpuActive)
        content->fillScene (scene, now);
    const auto t = content->getTransform();
    scene.contentScale = t.mat00;
    scene.contentOffset = { t.mat02, t.mat12 };
    resin.setScene (scene);
}

void GssAudioProcessorEditor::stopGpu()
{
    if (! glAttached)
        return;
    glContext.detach();
    glAttached = false;
    gpuActive = false;
    content->setGpu (false);
    repaint();
}

bool GssAudioProcessorEditor::gpuViewActive() const noexcept
{
    return gpuActive;
}

bool GssAudioProcessorEditor::isAudioFile (const juce::String& path)
{
    return audioExtensions.contains (juce::File (path).getFileExtension().trimCharactersAtStart (".").toLowerCase());
}

bool GssAudioProcessorEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (isAudioFile (f))
            return true;
    return false;
}

// The window a drag is over (editor px), else the sample in focus.
int GssAudioProcessorEditor::dropSlot (int x, int y) const
{
    const int slot = content->windowAt (content->getLocalPoint (this, juce::Point<int> (x, y)));
    return slot >= 0 ? slot : content->slotShown();
}

void GssAudioProcessorEditor::fileDragEnter (const juce::StringArray& files, int x, int y)
{
    fileDragMove (files, x, y);
}

void GssAudioProcessorEditor::fileDragMove (const juce::StringArray&, int x, int y)
{
    const int slot = dropSlot (x, y);
    content->sample.setDragHover (slot == GssAudioProcessor::slotA);
    content->sampleB.setDragHover (slot == GssAudioProcessor::slotB);
    content->stripA.setDragHover (slot == GssAudioProcessor::slotA);
    content->stripB.setDragHover (slot == GssAudioProcessor::slotB);
}

void GssAudioProcessorEditor::fileDragExit (const juce::StringArray&)
{
    content->sample.setDragHover (false);
    content->sampleB.setDragHover (false);
    content->stripA.setDragHover (false);
    content->stripB.setDragHover (false);
}

void GssAudioProcessorEditor::filesDropped (const juce::StringArray& files, int x, int y)
{
    const auto drop = content->dropAt (content->getLocalPoint (this, juce::Point<int> (x, y)));
    content->sample.setDragHover (false);
    content->sampleB.setDragHover (false);
    content->stripA.setDragHover (false);
    content->stripB.setDragHover (false);
    for (const auto& f : files)
        if (isAudioFile (f) && juce::File (f).existsAsFile())
        {
            processor.loadSample (juce::File (f), drop.slot, true, drop.start);
            return;  // the first audio file
        }
}
