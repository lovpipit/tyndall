#pragma once

// The SPACE room's light for the GPU renderer (2026-11-10, docs/UI_REVIEW_2026-11-10.md: the room
// drawn as MAIN's windows are). SpaceView works it out each frame on the message thread (its
// lights as cones, its motes, its floor's beads), in design px of the editor's content;
// ResinRenderer draws it: the cones' soft light in the resin, diffused; their rays and edges and
// the motes sharp, with an afterglow; the floor's beads lit by the light.
//
// Each cone: its haze, body, sides and pool in the resin; its rays and sides sharp. (2026-11-10
// the user chose this, the room as it was drawn, over a "solid light" and a "particle light"
// look, all three compared on the GPU.) look 0: off, the component draws the room in software.
// Step 2 (2026-11-10): on FX too, with the objects; what lies on the light (paths, handles, the
// objects' beads and lines) and the objects' soft light also here; the component keeps only the
// words, the well's dark lens and the panes' faint bodies.

#include <juce_graphics/juce_graphics.h>

#include <array>
#include <memory>
#include <vector>

namespace gssvis
{

struct RoomLight
{
    struct Colour3
    {
        float r = 1.0f, g = 1.0f, b = 1.0f;
    };
    static constexpr int footPoints = 24;
    struct Cone
    {
        juce::Point<float> apex, centre;   // its source (may be above the room), its pool's middle
        juce::Point<float> sideA, sideB;   // where its silhouette's two sides meet the floor
        float rx = 1.0f, ry = 1.0f;        // its pool's half axes
        std::array<juce::Point<float>, footPoints> foot {};  // its edge on the floor, round
        Colour3 colour;
        float level = 0.0f;                // as the component draws it (its light, crowding, selection)
        bool sharp = false;                // the attacks' own (narrower, crisper)
    };
    struct Mote
    {
        float x = 0.0f, y = 0.0f;  // design px
        float r = 1.0f;            // its glow's radius (design px)
        float depth = 0.0f;        // 0 near .. 1 far (far ones softer)
        Colour3 colour;
        float level = 0.0f;
    };
    struct FloorBead
    {
        float x = 0.0f, y = 0.0f;  // 0..1 over `area`, y from its top
        float factor = 1.0f, phase = 0.0f;
        float ambient = 0.3f;      // its own faint light (the rows at the front and back brighter)
    };
    // (step 2) What lies on the light, sharp (in the motes' buffer: glowing, a short afterglow):
    // the paths' and afterglow's beads, the handles' rings and spots, the objects' beads and lines;
    // and soft light in the resin (the fog's scatter and afterglows, the panes lit from within).
    struct Dot
    {
        float x = 0.0f, y = 0.0f, size = 1.2f;  // design px
        Colour3 colour;
        float alpha = 0.0f;
    };
    struct Line
    {
        juce::Point<float> a, b;  // design px
        float width = 1.0f;
        Colour3 colourA, colourB;
        float alphaA = 0.0f, alphaB = 0.0f;
        bool soft = false;        // in the resin, diffused (else sharp)
    };
    struct Glow
    {
        juce::Point<float> centre;
        float rx = 1.0f, ry = 1.0f;
        Colour3 colour;
        float level = 0.0f;
    };
    std::vector<Dot> dots;
    std::vector<Line> lines;
    std::vector<Glow> glows;
    int look = 0;                 // 1: drawn by the GPU; 0: by the component (no GPU, or forced: GSS_ROOM_LOOK=0)
    juce::Rectangle<float> area;  // the room (design px)
    std::vector<Cone> cones;      // far to near
    std::vector<Mote> motes;
    std::shared_ptr<const std::vector<FloorBead>> floor;  // laid once per size
};

} // namespace gssvis
