#pragma once

// The visualization's model (S3-8, docs/ART_DIRECTION.md) apart from drawing it: the light
// (colour temperatures), where the beads lie, the glint band, where a particle lights the
// window and how much. Plain functions and small types, tested without a GPU; the GL renderer
// draws from them.

#include "plugin/PluginProcessor.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace gssvis
{

struct Rgb
{
    float r = 1.0f, g = 1.0f, b = 1.0f;
};

// The light (ART_DIRECTION §4): u 0 the warmest (candle, 2400 K) .. 1 the coolest (15000 K).
Rgb lightAt (float u) noexcept;
// Layer k of `layers`, dark to bright, evenly along the light by rank (the analysis orders the
// layers by their spectral centroid); the light's u.
float layerLight (int k, int layers) noexcept;

// The pitch range a window shows: MIDI notes at its bottom and top edges (C2 .. C8).
constexpr float noteBottom = 36.0f, noteTop = 108.0f;
// y 0 at the bottom edge .. 1 at the top.
float noteToY (float note) noexcept;
float yToNote (float y) noexcept;

// A bead on a window's surface (ART_DIRECTION §2): where it lies (0..1 across the window: x the
// sample's time, y pitch, 0 at the bottom), how much spectrum lies under it (`strand`, 0..1),
// how much of a key line (`keyLine`, 0..1, the root's lines 1), its own brightness factor and
// shimmer phase, and its light (lightAt's u, by its pitch).
struct Bead
{
    float x = 0.0f, y = 0.0f;
    float strand = 0.0f, keyLine = 0.0f;
    float factor = 1.0f, phase = 0.0f;
    float light = 0.5f;
};

// The spectrum's strength at (x, y) of a window `heightPx` high: a thin line (about a pixel)
// through the middle of each semitone row, by the row's level (only its top 33 dB show).
float strandAt (const GssAudioProcessor::Overview& o, float x, float y, float heightPx) noexcept;
// A key line at y of a window `heightPx` high: a pixel-thin line through every in-key note
// (the tonic's 1, the others 0.45), else 0.
float keyLineAt (const gss::Key& key, float y, float heightPx) noexcept;
// The beads for a window of `widthPx` x `heightPx` design pixels at `density` (0..1; 0.6 by
// default): mostly along the overview's spectrum and its key lines (a bead's chance is
// 0.012 + strand + 0.4 key line), as many as the approved sample had for its area at the same
// density (fewer for a sparse spectrum: at most 20 tries a bead); the same for the same
// overview, size and seed. Not real-time (tens of ms for a large window): the editor lays them
// on a worker.
// `cancel` (if given) is polled: once set, it returns what it has.
std::vector<Bead> layBeads (const GssAudioProcessor::Overview& o, float widthPx, float heightPx, float density, std::uint32_t seed = 7,
                            const std::atomic<bool>* cancel = nullptr);

// The picture's quality on slower GPUs (2026-11-06; ARCHITECTURE §11.12): level 0 everything ..
// 3 the lightest (the renderer: 1 the motes at half resolution, no stars; 2 also the light at a
// quarter, no bloom, no deep blur; 3 the motes at a quarter, the light at an eighth; the frame
// rate stays: drivers keep a swap interval of 2 very differently). Fed each frame's GPU time, or
// without timer queries its interval (`byInterval`), against the frame's due interval (ms):
// one level lighter after a second in which frames run long (GPU: the 90th percentile over half
// the due interval; intervals: a fifth of them over 1.5 x due, so a lone stall does not count),
// one level fuller after five calm seconds in a row (GPU: under 0.18 x due; intervals: under 2 %
// over 1.2 x due) and at least five since the last change. A step up that has to be taken back
// within 30 s doubles the calm needed (up to 80 s): no see-sawing where a lighter level does not
// help (stalls from elsewhere) or the fuller one is just too much. The first two seconds after
// reset() are not judged (the first frames are slow to come). force(): fixed (GSS_VIEW_QUALITY),
// -1 adaptive again.
class QualityGovernor
{
public:
    static constexpr int lightest = 3;
    void reset (double nowSec) noexcept;
    int frame (double nowSec, float ms, float dueMs, bool byInterval) noexcept;
    int level() const noexcept { return forced >= 0 ? forced : current; }
    void force (int fixedLevel) noexcept { forced = fixedLevel < 0 ? -1 : std::min (fixedLevel, lightest); }

private:
    std::array<float, 1024> samples {};
    int count = 0;
    int current = 0, forced = -1, calm = 0, calmNeeded = 5;
    double windowStart = -1.0, judgedFrom = 0.0, changed = -1.0e9, steppedUp = -1.0e9;
};

// The playheads each window shows: A's as the processor has them, B's at the same percentage of
// B (none without B), neither once the host stopped calling the audio (taken over 0.3 s before
// `nowSec`).
std::array<GssAudioProcessor::Playheads, 2> shownPlayheads (const GssAudioProcessor::Playheads& heads, const GssAudioProcessor::Overview* a,
                                                            const GssAudioProcessor::Overview* b, double nowSec) noexcept;

// The glint band (ART_DIRECTION §2; stage 4): one diagonal highlight over the whole editor
// (x = bandX + y * slope, design px), following the mouse anywhere over it (time constant
// 0.12 s); with the mouse still or away it stays where it is (no sweep of its own: the user's
// choice, 2026-11-05).
class GlintBand
{
public:
    static constexpr float slope = 0.45f;   // x moved per y, down the editor (px per px)
    static constexpr float sigmaPx = 58.0f; // its width
    void follow (double dt, bool mouseIn, float mouseX, float mouseY) noexcept;
    float bandX() const noexcept { return x0; }  // where it crosses y = 0
    // Its x at a slab's top edge, 0..1 across the slab (the renderer's glintX).
    float across (float slabX, float slabY, float slabWidth) const noexcept;
    // Its light (0..1) at (xPx, yPx), design px over the editor.
    float at (float xPx, float yPx) const noexcept;

private:
    float x0 = 520.0f;
};

// How a window's light shows its sample's share of the grains (stage 4, ART_DIRECTION §6, §9):
// the larger share at full light and colour, the smaller dimmer (down to 14 %) and greyer
// (saturation as its share against the larger one); with both samples loaded A a little warmer
// and B a little cooler (45 % towards amber / blue-white). `share` is this window's (0..1):
// 1 - the A/B mix for A, the mix for B (a layer's own: with its A/B added).
struct WindowLight
{
    float brightness = 1.0f, saturation = 1.0f;
    Rgb tint;
    float tintAmount = 0.0f;
};
WindowLight windowLight (int slot, bool bothLoaded, float share) noexcept;
// A light as the window shows it (as the shaders do).
Rgb shownLight (const Rgb& c, const WindowLight& w) noexcept;

// Where a particle lights a window now and how much (S3-8: the beads under it light up): its
// footprint's centre and half sizes (design px from the window's top left), its light
// (lightAt's u) and level (by its envelope, times its power: gain squared; the attacks a
// flash). Its width is the
// source time it reads, its height its frequency band (a full-band grain: its layer's range;
// the attacks: all of it). Narrow bands glide onto the key line nearest their middle, by `snap`,
// over the first 40 % of their life. False when it is over, not yet sounding or outside.
struct Footprint
{
    float cx = 0.0f, cy = 0.0f, hw = 0.0f, hh = 0.0f;
    float light = 0.5f, level = 0.0f;
    bool attack = false;
    int layer = -1;  // its layer (-1: every layer's, the attacks)
    float strength = 1.0f;  // as drawn: the sound its layer has in its band (bandStrength); not in `level` (the window's light counts what sounds)
};
// Lights breathing (the layers being split again): 0..1, slowly up and down (ART_DIRECTION §3.5:
// brightness only, no jump), at `seconds` on any clock.
float breathing (double seconds) noexcept;
// The tracks: x0 and pxPerSecond map the sample's seconds to plot px (default: the whole plot its
// length); a footprint outside [clipX0, clipX1] is not drawn (its clip trimmed there).
bool footprintOf (const gss::Particle& p, double now, const GssAudioProcessor::Overview& o, float widthPx, float heightPx, float snap,
                  Footprint& out, float x0 = 0.0f, float pxPerSecond = -1.0f, float clipX0 = -1.0e9f, float clipX1 = 1.0e9f) noexcept;
// How much sound layer `layer` (-1: the whole sample) has in [loHz, hiHz] at `atSec` of the
// sample, from the overview's spectra (0..1, -60..0 dB cubed and averaged over the band's rows;
// 1 without them): the light of a grain or tile in that band.
float bandStrength (const GssAudioProcessor::Overview& o, int layer, float loHz, float hiHz, double atSec) noexcept;

// A track's strip as the GPU draws it (2026-11-21, docs/art/strip_polish.html, the user's: "the
// GPU's"): its well, each clip's waveform, and what sounds on it as light (each layer's playhead a
// fine line with a soft light as wide as its spray, a grain a small light with a bright core, a
// tile a short dash; an attack its layer's playhead flashing). The strip's component hands it over
// each tick (TrackStrip::exportLight; design px within the content) and draws only its words, the
// clips' edges and the main playhead's line over it; the renderer works out where each grain is at
// each frame's own time.
struct StripLight
{
    juce::Rectangle<float> area;  // empty: none
    float alpha = 1.0f;           // (its page fading)
    struct Wave
    {
        std::shared_ptr<const GssAudioProcessor::Overview> overview;
        juce::Rectangle<float> area;    // where the waveform lies (its middle line through the middle)
        float from = 0.0f, to = 1.0f;   // the part of the sample the clip shows (shares of its length)
    };
    std::array<Wave, gss::maxPieces> waves {};
    int numWaves = 0;
    Rgb tint;                     // the track's colour, the well's floor (top, bottom) and its shadow: the theme's
    Rgb wellHi, wellLo, shade;
    float dim = 0.0f;             // 0: the waveform as it is .. 1: as dim as it gets (a note sounds)
    struct Tick
    {
        float x = 0.0f, y = 0.0f;       // its middle
        float halfHeight = 0.0f, halfSpray = 0.0f;
        float light = 0.5f;             // lightAt's u
        float level = 1.0f;             // less as the note fades, and where its layer is silent
        double attackAt = -1.0;         // when its layer's latest attack was told (the particles' clock; < 0: none)
    };
    std::vector<Tick> ticks;
    struct Grain
    {
        float x = 0.0f, dx = 0.0f, y = 0.0f;  // where it reads as it starts, how far it goes while it sounds
        float halfWidth = 0.0f, halfHeight = 0.0f;
        float light = 0.5f, gain = 1.0f;
        float length = 0.0f, life = 0.0f;     // how long it sounds, how long it is shown (s)
        bool tile = false;
        double stamp = 0.0;
    };
    std::vector<Grain> grains;
};
// How much of a strip's waveform's light goes while a note sounds (by six tenths it was a dull block).
constexpr float stripWaveDimmest = 0.4f;
// An attack's flash on its layer's playhead: 1 as it is told, gone in a moment (and 0 before it).
inline float attackFlash (double now, double attackAt) noexcept
{
    const double age = now - attackAt;
    return attackAt >= 0.0 && age >= 0.0 && age < 1.0 ? static_cast<float> (std::exp (-age / 0.12)) : 0.0f;
}
// A grain's light over its life (0 .. 1 .. 0), by how loud it is.
inline float stripGrainLevel (double age, float life, float gain) noexcept
{
    if (! (age >= 0.0) || ! (age < static_cast<double> (life)) || ! (life > 0.0f))
        return 0.0f;
    return std::pow (std::sin (3.14159265f * static_cast<float> (age / static_cast<double> (life))), 0.7f) * (0.45f + 0.55f * std::clamp (gain, 0.0f, 1.0f));
}

// Stage 4: the controls' light (ART_DIRECTION §2: knobs a resin disc with a ring of beads, the
// sliders a line of beads, buttons small resin pills, the layers' lamps), drawn by the GL so
// the glint can move over them without the components repainting; the components draw only
// their text. Design px over the editor.
struct ControlLight
{
    enum class Kind : std::uint8_t
    {
        knob,    // x, y its centre; size the ring's radius
        hero,    // a large knob (Shape): its centre a short line from upright (0) to flat (1), `extra`
        tune,    // a large knob (Tune noise, Follow's place until 2026-11-30): its centre a comb whose teeth grow with the value
        line,    // a line of beads: x, y its left end; size its length
        pill,    // a button: x, y its top left; size its width, height its height
        lamp     // a layer's light: x, y its centre; size its radius; extra its brightness
    };
    Kind kind = Kind::knob;
    float x = 0.0f, y = 0.0f, size = 16.0f, height = 0.0f;
    float value = 0.0f, from = 0.0f;   // 0..1; where the lit part starts (0, or 0.5 when bipolar)
    Rgb colour { 1.0f, 216.0f / 255.0f, 183.0f / 255.0f };  // the lit part (tungsten by default)
    float hot = 0.0f;                  // hovered or dragged, 0..1 (brighter)
    float dim = 0.0f;                  // 0..1: not in use (fainter)
    float alpha = 1.0f;                // folding, a page fading
    float extra = 0.0f;
    bool thumb = true, beads = true;   // a line: its thumb drawn, its beads drawn (the A/B mix: halves and a thumb apart)
    juce::Rectangle<float> clip;       // where it may draw (empty: anywhere)
};
// A knob's ring or a line's beads: where each lies (design px), lit or not, its own factor
// (0.6 .. 1.4, steady). The ring runs from 135 degrees round to 405 (clockwise from the right),
// a bead every 1.5 px; a line a bead every 3 px.
struct ControlBead
{
    float x = 0.0f, y = 0.0f;
    bool lit = false;
    float factor = 1.0f;
};
void controlBeads (const ControlLight& c, std::vector<ControlBead>& out);

} // namespace gssvis
