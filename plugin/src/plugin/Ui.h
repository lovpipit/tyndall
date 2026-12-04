#pragma once

// The editor's pieces (stage 3, a simple UI before stage 4's): its colours and look, and the
// sample view, the loaded sample at a glance with the playing note's playheads over it.

#include "plugin/PluginProcessor.h"
#include "plugin/Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace gssui
{

// Colours (stage 4, ART_DIRECTION §4): the theme's roles (Theme.h: colours::text, colours::accent,
// ...), and the layers by their colour temperature (as the analysis orders them, warm to cool).
namespace colours
{
juce::Colour layer (int k, int layers);
} // namespace colours

// The interface's font (stage 4, ART_DIRECTION §5): Inter, embedded (SIL OFL 1.1), its
// SemiBold for bold; at a height (design px). (The system's sans serif if it could not load.)
juce::Font uiFont (float height, bool bold = false);

// The type (2026-11-14, docs/art/main_compact.html; UI_PLAN step 2b): what is written, at sizes a
// 1366 x 768 laptop reads (design px). Names as written, a capital first; capitals only for a
// section's name and a page's tab.
namespace type
{
constexpr float name = 13.0f;   // a control's name, a button, a choice
constexpr float value = 12.5f;  // a value
constexpr float head = 12.0f;   // a section's name, a page's tab: capitals, spaced
constexpr float note = 12.0f;   // a hint, a summary, a table cell's value
constexpr float least = 11.5f;  // nothing is written smaller
} // namespace type
// Tests: the smallest size uiFont has been asked for since the last reset (whatever was drawn or
// built since: every text of the interface is in a font from uiFont).
float smallestTypeAsked (bool reset = false) noexcept;

// Where a knob's ring lies in the slider's rotary area (shared by the software look and the
// GPU's controls): its centre and radius, the resin disc 5 px wider.
struct KnobRing
{
    juce::Point<float> centre;
    float radius = 10.0f;
};
KnobRing knobRing (juce::Rectangle<float> rotaryArea) noexcept;
// Whether a slider's lit part grows from its middle: a range even round 0 (offsets, depths),
// not one merely crossing it (a gain in dB lights from its bottom).
bool bipolar (const juce::Slider& s) noexcept;

// The look (stage 4, ART_DIRECTION §2, §3): knobs resin discs with a ring of beads (the lit part
// in the slider's fill colour; "gssKind" "hero": Shape's line in the middle, "tune": Tune noise's
// comb), sliders a line of beads, toggles and tabs lit text with a warm underline, combo
// boxes their text over a hairline, buttons small resin pills, captions small capitals. With
// gpuControls on, the GL draws the knobs, bead lines and pills (and the glint over them); this
// draws only their text.
class LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();
    // Its colours from the theme in use (again after the theme changes).
    void applyTheme();
    void setGpuControls (bool on) noexcept { gpuControls = on; }
    bool gpuDrawsControls() const noexcept { return gpuControls; }
    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float position, float startAngle, float endAngle,
                           juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height, float position, float minPos, float maxPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
    void drawComboBox (juce::Graphics&, int width, int height, bool down, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    juce::Label* createSliderTextBox (juce::Slider&) override;
    // A rotary slider with "gssLabelGap" (px) leaves that much between its ring and its value
    // box: its name goes there.
    juce::Slider::SliderLayout getSliderLayout (juce::Slider&) override;
    // A bead line's thumb is a thin upright light: its line runs nearly the slider's whole width.
    int getSliderThumbRadius (juce::Slider&) override;
    juce::Font getLabelFont (juce::Label&) override;
    // Small capitals: the captions' and buttons' font (letter-spaced).
    static juce::Font capsFont (float size, bool bold = false);
    juce::Font getPopupMenuFont() override;
    // A menu (a box's choices): a small cast tray, round at its corners (the window itself clear);
    // the row under the mouse lifted, the chosen one a line of light under it (2026-11-18,
    // docs/art/presets_ui.html).
    void drawPopupMenuBackground (juce::Graphics&, int width, int height) override;
    void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>& area, bool isSeparator, bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                            const juce::String& text, const juce::String& shortcutKeyText, const juce::Drawable* icon, const juce::Colour* textColour) override;
    void drawPopupMenuSectionHeader (juce::Graphics&, const juce::Rectangle<int>& area, const juce::String& sectionName) override;
    void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardMenuItemHeight, int& idealWidth, int& idealHeight) override;
    int getPopupMenuBorderSize() override { return 5; }
    void drawPopupMenuUpDownArrow (juce::Graphics&, int width, int height, bool isScrollUpArrow) override;
    // The warm underline of a lit toggle or tab.
    static void underline (juce::Graphics& g, juce::Rectangle<float> under, juce::Colour light);
    // (2026-11-30) A key's body, as a text button's ("gssLit": the light inside it): its software look.
    static void paintKey (juce::Graphics& g, juce::Rectangle<float> area, bool hot, bool down, bool lit);

private:
    bool gpuControls = false;
};

// A band width as said (Classic's bands): whole semitones from 10 up or when whole, else one decimal.
juce::String semitonesText (float semitones);

// A clip's part under the mouse (the spectrum window's and the tracks' strips'): where it moves
// from, its edges (stretch; trim with Alt), its x (off the track).
enum class ClipGrab
{
    none,
    move,
    left,
    right,
    remove
};

// The sample at a glance: its waveform on top, under it one row per timbre layer showing that
// layer's spectrum over time (low notes at the bottom of the row, brighter where the layer is
// louder), the time in seconds below. Over them the main playhead (dashed, across all rows: at
// the Position control while no note plays) and, while a note plays, each layer's playhead on
// its own row with its spray as a band; and the grains, tiles and attack grains as they sound:
// each where it reads in the sample (and in its frequency band within its layer's row), fading
// in and out with its envelope, a grain's read position moving through it (backwards for a
// reversed one); the attacks as flashes on the waveform. With no sample, an invitation to drop
// one; while a file is dragged over the editor, a frame and a hint.
class SampleView final : public juce::Component
{
public:
    SampleView();
    void setOverview (std::shared_ptr<const GssAudioProcessor::Overview> next);
    // Repaints only if they moved.
    void setPlayheads (const GssAudioProcessor::Playheads& next, double restingSeconds);
    // Particles just started (stamped on juce::Time's high-resolution counter, in seconds), and
    // the time now: those over are dropped; repaints while any is shown.
    void addParticles (const gss::Particle* particles, int count, double now);
    int particlesShown() const noexcept { return static_cast<int> (shown.size()); }
    static constexpr int maxShown = 2500;
    void setDragHover (bool hovering);
    // The sample shown (0 A, 1 B: only its particles), and what the view says without one.
    void setSlot (int slotShown, const juce::String& emptyHint);
    int slotShown() const noexcept { return slot; }
    // What its track is doing (shown while busy), and what the user should know about its samples
    // once it is not ("": nothing; one that could not be loaded, one cut to the limit).
    void setStatus (const juce::String& text, bool busy, const juce::String& problem = {});
    juce::String problemShown() const { return busy ? juce::String() : problem; }
    void paint (juce::Graphics&) override;              // the panel
    void paintOverChildren (juce::Graphics&) override;  // the playheads, the drop hint
    void resized() override;

    // The waveform, the layer rows and the time axis.
    juce::Rectangle<int> plotArea() const;
    // Tests: how high the software view's layer rows stand together.
    int rowsHeightForTests() const { return rowArea().getHeight(); }

    // GPU mode (S3-8): the GL renderer draws the window (the resin slab, the light, the beads);
    // the view paints only its text (the title, the note names, the hint) on a clear background
    // and leaves the playheads and particles to the renderer.
    void setGpu (bool on);
    bool gpu() const noexcept { return gpuMode; }
    // GPU mode: where the spectrum lies (the beads, the playheads), local px.
    juce::Rectangle<float> gpuPlot() const;

    // Stage 4: pressing on the spectrum plays there (the owner sets Position and starts the
    // audition), dragging moves it, releasing stops it; x 0..1 across the plot.
    std::function<void (int slot, float x)> onPress, onDrag;
    std::function<void (int slot)> onRelease;
    // Where the mouse is over the plot (0..1, else -1); pressed there.
    float hoverX() const noexcept { return hoverAt; }
    // GPU mode: the layer whose light rail the mouse is on (-1: none), and the one at a point.
    // The tracks (2026-11-07, docs/art/tracks.html): the plot is the shared timeline, `timeline`
    // seconds long; this track's samples on it (step 2: up to gss::maxPieces, each its clip:
    // place, its span, rate and origin; seconds, the sample's length; its name and overview) and
    // every other clip's start and end on either track (for snapping). timeline 0: none (the
    // whole plot this sample, as before).
    struct TrackPiece
    {
        bool has = false;
        gss::ClipPlace place;
        double seconds = 0.0;
        juce::String name;
        std::shared_ptr<const GssAudioProcessor::Overview> overview;
    };
    struct Track
    {
        double timeline = 0.0;
        std::array<TrackPiece, gss::maxPieces> pieces {};
        std::array<double, 4 * gss::maxPieces> edges {};
        int numEdges = 0;
        int first() const noexcept
        {
            for (int q = 0; q < gss::maxPieces; ++q)
                if (pieces[static_cast<std::size_t> (q)].has)
                    return q;
            return -1;
        }
    };
    void setTrack (const Track& next);
    const Track& track() const noexcept { return trackShown; }
    // A clip moved by its header, stretched by an edge (trimmed with Alt), its stretch and trim
    // undone by a double click on its header: the clip its sample (slot: track + 2 x piece) should
    // have now. Its header's x: that sample off the track.
    std::function<void (int slot, const gss::Clip& clip)> onClip;
    std::function<void (int slot)> onRemoveClip;
    bool draggingClip() const noexcept { return grab != Grab::none; }
    // A sample's clip area (local px; empty without it), the clip under a point (-1: none), and a
    // timeline time's x.
    juce::Rectangle<float> clipArea (int piece) const;
    int clipAt (juce::Point<float> p) const;
    float xOfTimeline (double t) const;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    int hoveredLayer() const noexcept
    {
        return gpuMode && overview != nullptr && ! thin() && railHover < overview->layers ? railHover : -1;
    }
    int layerAt (juce::Point<float> p) const;
    void setHoveredLayerForTests (int k) { railHover = k; repaint(); }
    // Classic (2026-11-07, docs/art/classic_bands.html): the bands it splits the sound into (the
    // engine's: gss::classicBands). The title says how many and how wide; in GPU mode the rails'
    // strip shows them as rungs (the renderer's) and names the one under the mouse.
    struct Bands
    {
        bool classic = false;
        float semitones = 120.0f;
        int count = 1;
        bool operator== (const Bands& o) const noexcept { return classic == o.classic && semitones == o.semitones && count == o.count; }
    };
    void setBands (const Bands& next);
    const Bands& bands() const noexcept { return bandsShown; }
    // The title's split: "6 layers", or "Classic · 12 bands · 11 semitones each".
    juce::String splitText() const;
    // GPU mode, Classic: the band whose rung is nearest a point in the strip (-1: none).
    int bandAt (juce::Point<float> p) const;
    int hoveredBand() const noexcept { return bandHover; }
    bool pressed() const noexcept { return pressing; }
    // What a press plays (its note's name) and Position (0..1), for the cursor's label.
    void setAudition (const juce::String& noteName, float position);
    // A strip (an empty or folded B): one line, no spectrum.
    bool thin() const noexcept { return getHeight() < 60; }
    // Stage 4: a press on its title row (or anywhere on a strip): the owner folds or opens it (or loads one).
    std::function<void (int slot)> onTitleClick;
    // How much of the title row's right the owner's controls take (the title stops short of it).
    void setTitleInset (int px)
    {
        if (px != titleInset)
        {
            titleInset = px;
            base.repaint();
            repaint();
        }
    }
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    // A press given up (its release lost, the view hidden): released as if the mouse came up.
    void cancelPress();
    void visibilityChanged() override;
    void parentHierarchyChanged() override;

private:
    bool gpuMode = false;
    float hoverAt = -1.0f, positionAt = 0.0f;
    int railHover = -1;
    Bands bandsShown;
    int bandHover = -1;
    Track trackShown, dragFrom;
    using Grab = ClipGrab;
    Grab grab = Grab::none, clipHover = Grab::none;
    int grabPiece = -1, hoverPiece = -1;  // whose clip
    bool trimming = false;
    float dragX = 0.0f;
    double dragAt = 0.0;  // the timeline time under the mouse when the drag began
    Grab clipPartAt (juce::Point<float> p, int& piece) const;
    juce::Rectangle<float> removeArea (int piece) const;  // its header's x
    gss::Clip draggedClip (float x) const;
    void paintClip (juce::Graphics& g);
    int titleInset = 0;
    bool pressing = false;
    juce::String auditionName { "C4" };
    juce::Rectangle<float> pressArea() const;  // the plot (GPU or software)
    float xAt (juce::Point<float> p) const;
    void paintCursor (juce::Graphics& g);
    void paintGpuText (juce::Graphics& g);
    // What changes only with the sample or the status (title, waveform, rows, axis): buffered
    // to an image at the screen's resolution (sharp when the editor is scaled), kept until it
    // changes, so the 30 Hz playheads only draw themselves over it.
    class Static final : public juce::Component
    {
    public:
        explicit Static (SampleView& v) : view (v)
        {
            setBufferedToImage (true);
            setInterceptsMouseClicks (false, false);
        }
        void paint (juce::Graphics& g) override { view.paintStatic (g); }

    private:
        SampleView& view;
    };

    void paintStatic (juce::Graphics& g);
    void paintParticles (juce::Graphics& g);
    float xOf (double seconds) const;
    // Within row k (of `layers`) of `rows`: the y of a frequency (the row's range, log).
    float yOf (const juce::Rectangle<int>& rows, int k, int layers, float hz) const;
    juce::Rectangle<int> rowArea() const;
    // The waveform row's height (0 in a low window, 2026-11-14: the track's strip above shows the
    // waveform, and the layers' rows need the room).
    int waveRoom() const;
    struct Shown
    {
        gss::Particle p;
        double life = 0.0;  // seconds on screen (at least a few frames)
    };

    Static base { *this };
    std::shared_ptr<const GssAudioProcessor::Overview> overview;
    std::vector<juce::Image> levels;  // per layer: its spectrum (rows x columns), coloured
    std::vector<Shown> shown;
    double clock = 0.0;               // the time of the last addParticles
    GssAudioProcessor::Playheads playheads;
    double resting = -1.0;
    bool hover = false, busy = false;
    juce::String status, problem;
    // The title row: the problem at its right end (as much of the row as it needs, at most
    // three fifths of it), the title in what is left.
    void splitTitle (juce::Rectangle<int> row, const juce::Font& font, juce::Rectangle<int>& forTitle, juce::Rectangle<int>& forProblem) const;
    // Without a sample: the hint, and the problem (if any) above it.
    void paintEmpty (juce::Graphics& g, juce::Rectangle<int> area, juce::Colour hintColour, juce::Colour problemColour, float fontHeight) const;
    int slot = 0;
    juce::String hint { "Drop an audio file here (wav, aiff, flac, mp3), or click an empty track" };
};

// The clip a drag makes of a track's sample (the spectrum window's and the tracks' strips'):
// `from` the track as it was when the drag began, its `piece` held by `grab` (trimming: Alt on an
// edge), the mouse now at x. The timeline lies over `area` (its x and width count) and is
// `shownTimeline` seconds long now (it grows while a clip is dragged past its end, and the clip
// stays under the mouse); dragAt: the timeline time under the mouse when the drag began. What is
// moved, stretched or (2026-11-21) trimmed snaps to the timeline's start and to the other clips'
// ends (from.edges) within 6 px.
gss::Clip draggedClip (const SampleView::Track& from, int piece, ClipGrab grab, bool trimming, double shownTimeline, juce::Rectangle<float> area,
                       double dragAt, float x);

// Choices as lit text (stage 4, ART_DIRECTION §3): a choice parameter's items in a row or a
// column, the one chosen paper with a warm underline, the others ash (smoke under the mouse); a
// click chooses it (the user's change, one gesture).
class Segmented final : public juce::Component, public juce::SettableTooltipClient
{
public:
    Segmented (juce::RangedAudioParameter& parameter, const juce::StringArray& labels, bool vertical, int step = 20, int gap = 16);
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    int chosen() const noexcept { return value; }
    int preferredWidth() const;   // a row's whole width (its items and the gaps)

private:
    juce::StringArray items;
    bool vertical = false;
    int step = 20, gap = 16, value = 0, hover = -1;
    juce::ParameterAttachment attachment;
    juce::Rectangle<float> itemArea (int i) const;
    int itemAt (juce::Point<float> p) const;
};

// The playhead curves (S3-5): one at a time, over frequency (Classic: note names along the
// bottom) or over the layers (Modern past eight layers). Its tilt / bend shape, or its
// breakpoints: a click adds one, a drag moves it, a double click takes it away, a right click
// takes them all away (back to tilt and bend). y from -1 (bottom) to 1 (top). The owner gives
// the curve to draw and is told of new points.
class CurveView final : public juce::Component
{
public:
    // What to draw: the curve (tilt, bend, its points) and the axis (Classic: frequency; else
    // `layers` layers).
    void setCurve (const gss::Curve& curve, bool overFrequency, int layers, const juce::String& meaning);
    // Classic: its bands (count, semitones apart from 40 Hz), a faint line at each centre along
    // the frequency axis (2026-11-07). count < 2: none.
    void setBands (int count, float semitones);
    std::function<void (std::vector<juce::Point<float>>)> onPointsChanged;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    juce::Rectangle<float> plot() const;
    juce::Point<float> toScreen (float x, float y) const;
    juce::Point<float> fromScreen (juce::Point<float> p) const;
    int pointAt (juce::Point<float> screen) const;
    std::vector<juce::Point<float>> points() const;
    void send (std::vector<juce::Point<float>> next);

    gss::Curve curve;
    bool frequency = true;
    int numLayers = 6;
    int bandCount = 0;
    float bandSemitones = 120.0f;
    juce::String meaningText;
    int dragging = -1;
};

} // namespace gssui
