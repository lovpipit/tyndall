#pragma once

// A track's timeline strip (2026-11-13, docs/art/main_compact.html; docs/UI_PLAN.md, decisions 2
// and 25): the tracks at the top of the editor, A's over B's, each about 41 px high, the whole
// timeline across it: every sample of the track as its waveform where its clip is (in the track's
// light), the clip's name, length and speed over it, a fine line where the playhead is while a
// note sounds. The clips are worked here as in the spectrum window: moved (by the clip's body),
// stretched by an edge, trimmed with Alt, taken off by the x, the stretch and trim undone by a
// double click. A press let go where it began is a click: the owner shows or hides that track's
// spectrum (an empty track: loads a sample into it).
//
// Cut into the material (ART_DIRECTION §9: what holds things is cut in). The same in the simple
// mode. On the GPU view the renderer draws its well, its waveforms and what sounds on it (2026-11-21,
// below); it draws only its words, the clips' edges and the main playhead's line. On the software
// view it draws all of it.
//
// What sounds, on it (2026-11-21, the user: "with only the time strips at the top, a brief
// animation of how the particles move, as the first demo had"; docs/art/strip_grains.html, the
// first of its two, the five points as proposed): the strip's height is the layers' rows, the
// first at the top (none drawn); while a note sounds each layer's playhead is a tick in its row
// (its spray a faint band round it), each grain a bead in its layer's colour where it reads now,
// moving as it reads (back for one read backwards), lit as long as it sounds; a tile a short dash
// (as long as what it reads, 22 px at most). Each on the strip of the track it reads. The waveform
// dimmer while anything sounds, so they are seen over it.
// How each is drawn (2026-11-21, the user: "the way it is now is better, but it could look better;
// light is welcome", then "the GPU's"; docs/art/strip_polish.html): a playhead a fine line fading
// at its ends, its spray a soft light fading to both sides; a grain a small bright dot with a soft
// light round it; an attack no line of its own (beside the playheads' lines it was the clutter):
// its layer's playhead flashes, taller and brighter for a moment; the waveform dimmer by four
// tenths (by six it was a dull block). The GPU adds the lights up, blooms them and lets them fall
// on the waveform (the windows' own light: the renderer's glow and motes); the software view lays
// the same shapes over each other. Classic: a row a band, the low ones at the bottom (as the spectrum's). Always, the
// spectrum window shown or not, on every page that has the strips, in the simple mode too.
// Drawn in software, for the machines that are not fast: maxGrains at most on a strip (when more
// sound, a fair sample of them: so many of each tick's as keeps about `aimed` lit), and nothing
// drawn again once nothing moves. (The attacks are no grains here: only when each layer's latest
// was told is kept, for its playhead's flash.)

#include "plugin/Ui.h"
#include "plugin/VisualModel.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace gssui
{

class TrackStrip final : public juce::Component
{
public:
    explicit TrackStrip (int trackIndex);  // 0 A, 1 B

    using Track = SampleView::Track;
    void setTrack (const Track& next);
    const Track& track() const noexcept { return shown; }
    // The playhead's place on the timeline (seconds; negative: none).
    void setPlayhead (double seconds);
    // (2026-11-23, the user: "show on the waveform which place On hits takes") With Position on
    // hits: a fine mark at the foot of each of its samples' hits, and the hit Position picks on
    // this track (as the engine: the one at or before it, before the first the first) lit to the
    // next one. Position: timeline seconds.
    void setHits (bool onHits, double positionSec);
    // Its spectrum is the one shown under the strips: a hairline round the strip in its light.
    void setChosen (bool isChosen);
    bool chosen() const noexcept { return picked; }
    // What an empty track says, what it is busy with, what is wrong with its samples.
    void setHint (const juce::String& emptyHint);
    void setStatus (const juce::String& text, bool busy, const juce::String& problem = {});
    // A file dragged over it.
    void setDragHover (bool hovering);

    // (slot: track + 2 x piece, as the processor's)
    std::function<void (int slot, const gss::Clip& clip)> onClip;
    std::function<void (int slot)> onRemoveClip;
    std::function<void (int track)> onClick;
    bool draggingClip() const noexcept { return grab != ClipGrab::none && dragged; }

    // A sample's clip (local px; empty without it), the clip under a point (-1: none), a
    // timeline time's x and an x's time.
    juce::Rectangle<float> clipArea (int piece) const;
    int clipAt (juce::Point<float> p) const;
    float xOfTimeline (double seconds) const;
    double timeAt (float x) const;

    // What sounds on it. The latest note's playheads (layers 0: no note); the particles started
    // since the last time (every track's: it keeps its own, those of the samples on it; stamped as
    // the processor's ring stamps them) and the time now; each tick, the time now: those over go,
    // the waveform's dimming follows. True while anything on it moves (it repaints itself then).
    static constexpr int maxGrains = 160, aimed = 120;
    void setSounding (const GssAudioProcessor::Playheads& latest);
    void addGrains (const gss::Particle* particles, int count, double now);
    bool advance (double now);
    int grainsShown() const noexcept { return static_cast<int> (grains.size()); }
    int rowsShown() const noexcept { return rows; }  // (its samples' layers)
    juce::Rectangle<float> rowArea (int row) const;
    float beadRadius() const noexcept { return getHeight() < 50 ? 1.05f : 1.4f; }
    // An attack's flash on a layer's playhead now (0 .. 1).
    float flareOf (int layer, double now) const noexcept;
    // The GPU draws its well, its waveforms and what sounds (it: its words, the clips' edges, the
    // main playhead's line, on nothing); what it hands the renderer for that (design px in its
    // parent; nothing while it is hidden).
    void setGpu (bool on);
    bool gpu() const noexcept { return gpuMode; }
    void exportLight (gssvis::StripLight& out) const;
    float waveDim() const noexcept { return dim; }   // 0: the waveform as it is .. 1: as dim as it gets
    static constexpr float waveDimmest = gssvis::stripWaveDimmest;  // (how much of the waveform's light goes then)
    // One of those shown, as it is drawn at a time: where (a bead's or a dash's middle), half its
    // width, how lit (0..1).
    struct GrainShown
    {
        gss::Particle::Kind kind = gss::Particle::Kind::grain;
        int layer = -1;
        juce::Point<float> at;
        float halfWidth = 0.0f, level = 0.0f;
    };
    GrainShown grainShown (int i, double now) const;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void visibilityChanged() override;

private:
    static constexpr float inset = 8.0f;   // the timeline's ends within the strip
    static constexpr float clickSlop = 3.0f;
    juce::Rectangle<float> lane() const;   // where the timeline lies
    juce::Rectangle<float> removeArea (int piece) const;
    ClipGrab partAt (juce::Point<float> p, int& piece) const;
    void drawStatic (float scale);

    int index = 0;
    Track shown, dragFrom;
    double playhead = -1.0;
    bool hitsOn = false;
    double hitPosition = 0.0;
    // The hit Position picks on this track: [from, to) on the timeline (from < 0: none).
    void pickedHit (double& from, double& to) const;
    void paintHits (juce::Graphics& g) const;
    bool picked = false, busy = false, hover = false;
    juce::String hint, status, problem;
    ClipGrab grab = ClipGrab::none, hoverPart = ClipGrab::none;
    int grabPiece = -1, hoverPiece = -1;
    bool trimming = false, dragged = false, pressed = false;
    float downX = 0.0f;
    double dragAt = 0.0;
    juce::Image drawn;  // the well, the clips' tint and words (until they change)
    juce::Image waves;  // the clips' waveforms (apart: dimmer while a note sounds)
    float drawnScale = 0.0f;

    // What sounds on it.
    struct Grain
    {
        gss::Particle::Kind kind = gss::Particle::Kind::grain;
        bool backwards = false;
        std::int8_t layer = -1;
        float from = 0.0f, span = 0.0f;    // on the timeline (s): the earliest it reads, how much it reads
        float length = 0.0f, life = 0.0f;  // how long it sounds, how long it is shown (s)
        float gain = 1.0f;
        float place = 0.5f, jitter = 0.5f;  // down the rows (0 top .. 1 bottom: its row's middle), and within its row
        float tone = 0.5f;                  // its colour along the layers' (0 the first .. 1 the last)
        double stamp = 0.0;
    };
    bool grainOf (const gss::Particle& p, double now, Grain& out) const;
    GrainShown shownAt (const Grain& g, double now) const;
    void sweep (double now);
    void paintSounding (juce::Graphics& g) const;
    // The playheads shown: each one's place on the timeline, its spray, its row (its middle, its
    // height; local px), its colour along the layers', whether its layer is heard, its layer (-1:
    // a band of Classic's).
    struct TickShown
    {
        double at = 0.0, spray = 0.0;
        float y = 0.0f, rowHeight = 0.0f, tone = 0.5f;
        bool heard = true;
        int layer = -1;
    };
    void forTicks (const std::function<void (const TickShown&)>& each) const;
    double attackAt (int layer) const noexcept;  // (the latest told for it; < 0: none)
    // When the latest attack of each layer was told ([0]: of no layer, every layer's; [1 + k]: layer k's).
    std::array<double, 1 + GssAudioProcessor::Playheads::maxLayers> lastAttack = noAttacks();
    static std::array<double, 1 + GssAudioProcessor::Playheads::maxLayers> noAttacks() noexcept
    {
        std::array<double, 1 + GssAudioProcessor::Playheads::maxLayers> none;
        none.fill (-1.0);
        return none;
    }
    bool gpuMode = false;
    std::vector<Grain> grains;
    GssAudioProcessor::Playheads heads;
    int rows = 0;
    float dim = 0.0f;
    double clock = 0.0;
    // How many would be lit now if every one were shown: counted as they come, taken off as they
    // end (by the twentieth of a second they end in).
    static constexpr int dueSlots = 64;
    static constexpr double dueStep = 0.05;
    std::array<int, dueSlots> due {};
    int wouldShow = 0;
    std::int64_t swept = 0;
    bool sweeping = false;
    double owed = 0.0;                 // (the part of a grain a tick's share did not come to)
    std::uint32_t dice = 0x9e3779b9u;
};

// The A/B mix beside the tracks' strips: a fader as high as both, A at its top and B at its
// bottom (how many of the grains come from B), each one's share written at its end in its
// track's light. A press puts it there and a drag moves it (one gesture), a double click puts it
// back where it starts. Cut in, its cap cast (ART_DIRECTION §9); drawn in software on both views.
class MixFader final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit MixFader (juce::RangedAudioParameter& mixB);
    float shareB() const noexcept { return value; }  // 0..1
    juce::Rectangle<float> travel() const;            // where the cap's centre goes (local px)
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void visibilityChanged() override;

private:
    void putAt (float y);
    juce::RangedAudioParameter& parameter;
    float value = 0.5f;
    bool held = false;
    juce::ParameterAttachment attachment;
};

} // namespace gssui
