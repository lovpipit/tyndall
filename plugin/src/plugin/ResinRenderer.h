#pragma once

// The visualization's GPU renderer (S3-8, stage 4; docs/ART_DIRECTION.md): each window a slab of
// cast resin with the light inside it, glass microbeads on it along the spectrum, one glint
// band. Per frame:
// - the sounding grains as glowing motes (an ellipse their size and a core line along it) into a
//   full-size buffer that keeps an afterglow (30 % gone a frame at 60 frames a second);
// - the light (the playheads' beams, the spectrum's glow, the motes again) into a float buffer,
//   with a light field the beads read (the beams; the grains' edges only: their rims sparkle);
// - the light diffused (three blurs); the slab (body, shadow, inner shadow, rim, sheen) with the
//   diffused light in it; the motes, sharp; the beads, their bloom and a few stars; the
//   position cursor.
// Each window shows its sample's share (WindowLight: brighter and in colour, or dimmer and
// greyer; A warmer, B cooler). The message thread hands it a Scene (setScene); it draws on the
// GL thread; nothing here touches the audio thread.

#include "plugin/FrameLog.h"
#include "plugin/RoomLight.h"
#include "plugin/VisualModel.h"

#include <juce_opengl/juce_opengl.h>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace gssvis
{

// Round each slab, the margin the renderer draws in (its shadow); the editor leaves it clear.
constexpr int slabMargin = 7;

struct Scene
{
    // A beam: one layer's playhead (Modern), or a stretch of Classic's curtain.
    struct Beam
    {
        float x = 0.0f;              // plot px from its left
        float halfWidth = 4.0f;      // its spray (px), at least a few
        float top = 0.0f, bottom = 0.0f;  // where it is brighter (its layer's range; plot px from the top)
        float light = 0.5f;          // lightAt's u
        float level = 1.0f;          // 1, more in an attack's flash, less in the release
        float glow = 1.0f;           // how much light it sheds (stage 4: as loud as it sounds); its line keeps some
        bool frozen = false;         // narrow and sharp: it stands still
        bool fullHeight = true;      // its faint part over the whole height (Classic stretches: only its own)
    };
    // A layer's light rail (2026-11-07): left of the plot, over its layer's range; lit as much as
    // its grains light the window, a faint line when they do not, an unlit grey line when the
    // layer is silent (muted, or another soloed), a short tungsten tick over and under it when
    // soloed.
    struct Rail
    {
        float x = 0.0f;                   // plot px from its left (negative: the strip left of it)
        float top = 0.0f, bottom = 0.0f;  // its layer's range, plot px from the top
        float light = 0.5f;               // lightAt's u
        float alpha = 0.0f;               // fading in or out (the layers' count changing)
        float level = 0.0f;               // live: how much its grains light the window (0..1)
        bool silent = false, solo = false;
    };
    static constexpr int maxRails = 16;
    // Classic's bands (2026-11-07, docs/art/classic_bands.html): in the rails' strip instead of
    // the layers' rails, a rung across it at each band's centre, lit as much as the band's grains
    // light the window, its glow out towards its neighbours' centres.
    struct Rung
    {
        float y = 0.0f;      // plot px from the top
        float light = 0.5f;  // lightAt's u (by its pitch, as Classic's curtain)
        float level = 0.0f;  // live: how much its grains light the window (0..1)
        int band = 0;        // its band (0: the lowest)
    };
    static constexpr int maxRungs = 128;
    // A sample on a window's track (2026-11-07, the tracks' step 2: several on each): its
    // overview, its beads, where its clip is (design px) and the part of it the clip shows
    // (shares of its length), how it reads the timeline (origin + rate x t), its clip slot.
    struct Piece
    {
        std::shared_ptr<const GssAudioProcessor::Overview> overview;
        std::shared_ptr<const std::vector<Bead>> beads;  // laid once for the largest plot (in random order)
        float beadsShown = 1.0f;      // the share of them this clip's area holds (the first ones)
        juce::Rectangle<float> clip;  // empty: the whole plot (no tracks)
        float clipFrom = 0.0f, clipTo = 1.0f;
        double origin = 0.0, rate = 1.0;
        int slot = 0;
    };
    static constexpr int maxPieces = gss::maxPieces;
    struct Window
    {
        juce::Rectangle<float> slab;  // design px within the content
        juce::Rectangle<float> plot;  // where the spectrum lies (design px within the content)
        std::shared_ptr<const GssAudioProcessor::Overview> overview;  // its track's first sample (its layers, its rails); null: an empty slot
        std::array<Piece, maxPieces> pieces {};  // every sample of its track, the first first
        int numPieces = 0;
        std::vector<Beam> beams;
        std::vector<Footprint> footprints;  // plot px from its top left
        float glintX = 0.5f;          // the glint band (GlintBand::x)
        float dim = 0.0f;             // 0 .. 1: an empty or inactive window darker
        bool thin = false;            // a strip only (an empty or folded B): the slab, nothing in it
        WindowLight look;             // its sample's share (stage 4)
        float soundLight = 1.0f;      // 0 .. 1: how much the grains light the window (stage 4: the light follows what sounds)
        float moteScale = 1.0f;       // each mote's share when they crowd (many large grains: a curtain, not a white block)
        float cursorX = -1.0f;        // the position cursor (plot px; < 0: none)
        bool cursorActive = false;    // pressed: auditioning there (brighter)
        std::array<Rail, maxRails> rails {};
        int numRails = 0;             // (with those fading out)
        // The tracks (2026-11-07): the plot is the shared timeline, `timeline` seconds long (0: the
        // first sample's length, no tracks).
        double timeline = 0.0;
        // The piece whose clip slot is `slot` (null: none on this window).
        const Piece* pieceOf (int slot) const noexcept
        {
            for (int i = 0; i < numPieces && i < maxPieces; ++i)
                if (pieces[static_cast<std::size_t> (i)].slot == slot)
                    return &pieces[static_cast<std::size_t> (i)];
            return nullptr;
        }
        int highlight = -1;           // the layer whose rail the mouse is on: it lit, the others dimmed (-1: none)
        bool hidden = false;          // not drawn (the SPACE page: the GL thread still works out its light)
        bool bare = false;            // no body, rim or shadow: its light alone, fading to nothing at its edges (the simple mode's picture)
        bool breathing = false;       // its layers being split again: the rails breathe
        // Classic's rungs: those within the plot and the nearest past each edge, lowest first,
        // evenly `rungGap` px apart; one band (the whole sound): a single line down the strip.
        std::array<Rung, maxRungs> rungs {};
        int numRungs = 0;
        float rungGap = 0.0f;
        float rungsAlpha = 0.0f;      // fading in or out (Classic switched on or off)
        bool rungsWhole = false;
    };
    int windows = 0;
    std::array<Window, 2> window;
    // The tracks' strips (2026-11-21, VisualModel's StripLight): A's and B's; an empty area: none.
    std::array<StripLight, 2> strips;
    // (2026-11-10) The SPACE room drawn as the windows are (RoomLight.h), in window[1]'s slab; its
    // floor's beads as that window's first piece. look 0: none (the component draws the room).
    RoomLight room;
    // Design px -> the attached component's px: p * contentScale + contentOffset.
    float contentScale = 1.0f;
    juce::Point<float> contentOffset;
    juce::Rectangle<float> clearArea;  // design px: the GL draws here (the margin round the slabs)
    juce::Colour background { 0xff15151b };
    bool ink = false;  // (the light look: what shines is laid as ink)
    double time = 0.0;                 // seconds (the beads' shimmer, the stars)
    float contrast = 0.65f;            // the glint's contrast (ART_DIRECTION §2)
    float glint = 1.0f;                // 2026-11-09: the glint band (its sheen, its spot on the slabs' top edge, the beads
                                       // brighter under it) only on MAIN; 0 elsewhere: every bead at one level, a flat edge
    float bandX = 520.0f;              // the glint band over the editor (GlintBand::bandX, design px)
    std::vector<ControlLight> controls;  // stage 4: the knobs, bead lines, pills, lamps (their bodies and beads)
    bool stars = true, bloom = true, deepBlur = true;
    // Live (the editor's): each frame's moving part (the beams, the footprints, the windows'
    // light and glint, bandX, time) is filled in on the GL thread at the frame's own time by the
    // renderer's LiveSource; the mouse (design px over the editor) for the glint to follow.
    bool live = false;
    juce::Point<float> mouse;
    bool mouseIn = false;
};

// Fills in a live scene's moving part on the GL thread at each frame's time (seconds on
// juce::Time's high-resolution counter); it must only assign (a scene can be drawn again).
class LiveSource
{
public:
    virtual ~LiveSource() = default;
    virtual void fill (Scene& scene, double now) = 0;
};

class ResinRenderer final : public juce::OpenGLRenderer
{
public:
    ResinRenderer();
    ~ResinRenderer() override;

    // Message thread: the next frame's scene (copied under a lock; the GL thread takes it).
    void setScene (const Scene& next);
    // True once the GL could not do what it needs (no GL 3.2, a shader, a float buffer): the
    // owner falls back to the software view.
    bool failed() const noexcept { return failure.load(); }
    juce::String failureReason() const;
    int framesDrawn() const noexcept { return frames.load(); }
    // The picture's quality now (QualityGovernor: 0 everything .. 3 the lightest).
    int pictureQuality() const noexcept { return shownQuality.load (std::memory_order_relaxed); }
    // For the demo / tests: the last frame's pixels (GL thread fills it when asked).
    void requestSnapshot() noexcept { snapshotWanted.store (true); }
    bool takeSnapshot (juce::Image& out);

    void newOpenGLContextCreated() override;
    void renderOpenGL() override;
    void openGLContextClosing() override;

    // Set by the owner before attaching (the GL thread reads them).
    void setContext (juce::OpenGLContext* c) noexcept { context = c; }
    void setLiveSource (LiveSource* source) noexcept { live = source; }

private:
    struct Gpu;
    std::unique_ptr<Gpu> gpu;
    juce::OpenGLContext* context = nullptr;
    LiveSource* live = nullptr;
    std::mutex sceneLock;
    Scene pending, drawing;
    bool fresh = false;
    std::atomic<bool> failure { false };
    juce::String reason;
    mutable std::mutex reasonLock;
    std::atomic<int> frames { 0 };
    int paceFrames = 0;          // (GL thread) frame pacing: measured once, then checked
    double paceLast = 0.0;
    std::vector<double> paceIntervals;
    int paceStage = 0;           // 0 measuring the refresh, 1 checking the interval chosen, 2 done
    int paceEvery = 1;           // refreshes a frame
    double refreshSec = 1.0 / 60.0;
    // (GL thread) the picture's quality (2026-11-06, slower GPUs): from the GPU's time per frame
    // (timer queries, read three frames late), else the frames' intervals.
    QualityGovernor governor;
    int appliedQuality = -1;
    std::atomic<int> shownQuality { 0 };
    std::array<unsigned int, 4> timeQueries {};
    int queryAt = 0, queriesIssued = 0;
    bool gpuTiming = false;
    double lastGovernorFrame = 0.0;
    void setInterval() noexcept;
    double lastFrame = 0.0;      // (GL thread) the afterglow's time step
    std::atomic<bool> snapshotWanted { false };
    std::mutex snapshotLock;
    juce::Image snapshot;
    void fail (const juce::String& why);
    void drawFrame();
    const bool logFrames = FrameLog::get().enabled();  // (GSS_FRAME_LOG: each frame timed)
    FrameSeries glFrames { "gl" }, gpuFrames { "gpu" };
    // The controls' pass (stage 4): their bodies, then their beads, over everything else.
    void drawControls (const Scene& s, int W, int H, float k, const std::function<juce::Point<float> (float, float)>& dev);
};

} // namespace gssvis
