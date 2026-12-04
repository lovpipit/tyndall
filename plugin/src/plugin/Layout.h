#pragma once

// The stage-4 editor's layout (docs/art/editor_layout.html, ART_DIRECTION): the numbers alone,
// apart from the components, so they can be tested. Design px of a 1200 x 680 editor (2026-11-13,
// docs/UI_PLAN.md: a 1366 x 768 laptop; it was 980 high). The tracks at the top take the height
// the sections below them leave (folding a section gives its height to them); the sections stack
// up from the bottom, 12 px apart.

#include <juce_graphics/juce_graphics.h>

#include <vector>

namespace gsslayout
{
constexpr float width = 1200.0f, height = 680.0f;  // (the pages'; the macros' bar under them, 2026-11-25)
constexpr float macroBarTop = 680.0f, macroBarHeight = 60.0f;
constexpr float windowsTop = 56.0f;   // under the top bar
constexpr float bottomMargin = 18.0f;
constexpr float windowsGap = 18.0f;   // between the windows and the first section
constexpr float sectionGap = 12.0f;
constexpr float left = 24.0f, right = 1176.0f;  // the content's edges
constexpr float foldedHeight = 28.0f;  // a folded section: its header line
constexpr float animationSeconds = 0.4f;

// Ease in and out (cubic): folds, pages, B coming and going (ART_DIRECTION §7).
float ease (float t) noexcept;

// A section: its height open, and folded (0: it does not fold).
struct Section
{
    float open = 0.0f, folded = 0.0f;
    float at (float openness) const noexcept;  // its height, openness 0 (folded) .. 1 (open), eased
};

// The pages' sections, top to bottom (Main: the main row, harmony, layers, each grain; Voice:
// filter / voice / random, tempo sync; Mod: LFOs and envelopes, the routes; 3 SPACE, 4 FX: one
// block under the room, 2026-11-09; 2026-11-26: snap, pitch bend and the chord input in harmony).
std::vector<Section> pageSections (int page, int routesShown);
// The Mod page's routes (2026-11-14, UI_PLAN step 2d): the routes in use and one row to add another
// stand in columns. A column has as many rows as leave the tracks their two strips with the
// page's other sections open as they are: routeRowsMax (9 since 2026-11-26); more than that stand in more columns, filled one after another (4 at most: all 16
// routes with everything open).
constexpr int routeSlots = 16;
int routeRowsMax() noexcept;
struct Routes
{
    int rows = 1, columns = 1;
};
Routes routesLayout (int routesShown) noexcept;
// How high a page's sections stand together, given each one's openness.
float stackHeight (const std::vector<Section>& sections, const std::vector<float>& openness);
// Where each section's top is (they stand on the bottom margin).
std::vector<float> sectionTops (const std::vector<Section>& sections, const std::vector<float>& openness);
// The height above a stack that high, for the tracks (0 when the stack leaves none).
float windowsHeight (float stack) noexcept;

// The tracks at the top (2026-11-13, docs/art/main_compact.html): two timeline strips, A over B,
// the A/B mix left of them (a fader as high as both), each track's gain right of its strip, the
// loudness matching at the far right; under them, where there is room, the spectrum of the track
// chosen. The rule: with at least spectrumMin left under two strips of trackStrip, the spectrum
// shows; else the strips share the height alone, each at most trackStripMax.
constexpr float trackStrip = 41.0f, trackStripMax = 86.0f, trackGap = 8.0f, spectrumMin = 120.0f;
constexpr float mixRight = 78.0f, stripLeft = 86.0f, stripRight = 920.0f, gainLeft = 932.0f, gainRight = 1108.0f, matchLeft = 1112.0f;
bool spectrumFits (float area) noexcept;
struct Tracks
{
    juce::Rectangle<float> mix, a, b, gainA, gainB, match, spectrum;  // (spectrum empty: none)
};
// In `area` px from `top`; spectrum 0..1: how far the spectrum has come in (eased: the strips
// give up their extra height as it does).
Tracks tracks (float top, float area, float spectrum) noexcept;

// Where a window's spectrum lies within it (its title row above, the note names and the layers'
// rails left).
juce::Rectangle<float> plotOf (juce::Rectangle<float> window) noexcept;
// The layers' light rails (2026-11-07, docs/art/layer_states.html): a strip this wide between the
// note names and the spectrum; layer k of `layers` (dark to bright, left to right) at railX px
// from the plot's left (negative: in the strip).
constexpr float railWidth = 34.0f;
float railX (int k, int layers) noexcept;

// SPACE and FX (2026-11-14, docs/art/spacefx_side.html; UI_PLAN decision 3): the room on the left,
// the page's controls on the right, both from under the top bar down to the bottom margin.
constexpr float roomRight = 584.0f, controlsLeft = 600.0f;
struct Sides
{
    juce::Rectangle<float> room, controls;
};
Sides spaceSides() noexcept;

} // namespace gsslayout
