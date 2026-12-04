#pragma once

// The SPACE page's room (2026-11-07, stage 5f; docs/art/space_resin.html, the user's choice of
// view B: light cones in haze, ART_DIRECTION "light and space"). The room in perspective, the
// listener at the front: each layer's cloud (Placement.h; Classic: the whole sound's one) a cone
// of solid light falling from above onto the floor where it is (pan left .. right, distance
// near .. far), the pool and ring of beads on the floor as wide as its spread; the attacks' own
// cone when they have their own place. Light only while a note sounds; when it ends, the light
// dies away (only the rings' faint beads stay, to be grabbed).
// Drag a light's spot to move it, its ring to spread it; double click: back to the centre.
// Hovering names it and what its place does to it (level, darkening, lateness, image width).
//
// Its motions (2026-11-08, docs/art/space_motion.html, approved by the user): the handle stays
// where the cloud is placed (its ring of beads and its spot), the light goes where the engines
// move the cloud (moveAt, each sounding note's clock: retrig, from its place again with each note,
// the old one fading where it got to; free, one light running on, the notes joining it). A
// moving cloud's path is one turn of faint beads on the floor (brighter under the mouse); where
// its light has been, the beads keep an afterglow. Each grain's mote goes through its own life
// (bloom out, recede, approach, spectral by its band, warmer and dimmer falling, brighter rising).
// Light crowded into one place dims each share (ART_DIRECTION §3.4: a light, not a white blot).
//
// The room's objects (stage 5e, 2026-11-08, docs/art/space_objects.html, approved by the user;
// SpaceObjects.cpp): each shows only as much as the light it has (light is the only colour: a
// pane's colour is a colour temperature).
// - the gravity well: a dark lens on the floor, a ring of beads as far as it reaches, beads drawn
//   in along a slow spiral (turning while light is near it); grains near it slide in, darker,
//   warmer (lower);
// - the strings: thin lines across the room at their depth, posts at its sides, a line of beads
//   on the floor under them; the strings of the sounding chord ring (glow, shimmer);
// - the panes of glass: columns of cast resin standing where they are, as wide as they reach,
//   tinted (i, e cool; a daylight; o, u warm; the chord warm white, its notes as rings inside);
//   lit from within by what passes through them, the grains and the pools in them tinted;
// - the fog: dotted lines across the floor where it takes 30, 60 and 90 % of a grain; deep cones
//   brighter in it; where light went in deep, an afterglow, cooling, settling into lines (in key).
// Drag a well's or a pane's centre to move it, its ring to size it; the strings (their line or
// themselves) up and down; double click: back where they start.

#include "core/engine/Placement.h"
#include "core/engine/Room.h"
#include "plugin/RoomLight.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace gssui
{

class SpaceView final : public juce::Component, private juce::Timer
{
public:
    static constexpr int maxLayers = 16;              // the layers with places of their own (every layer, 2026-11-10)
    static constexpr int attacks = maxLayers, whole = maxLayers + 1;  // the other clouds' numbers
    static constexpr int clouds = maxLayers + 2;
    // The room's objects' numbers (after the clouds'): the well, the strings, the panes, the fog.
    static constexpr int wellObject = clouds, stringsObject = clouds + 1, paneObject = clouds + 2,  // (pane i: paneObject + i)
        fogObject = paneObject + gss::Room::maxPanes, things = fogObject + 1;
    static constexpr bool isObject (int which) noexcept { return which >= wellObject && which < things; }
    // A pane's colour as drawn: a colour temperature (i, e cool; a daylight; o, u warm; the chord warm white).
    static juce::Colour glassColour (gss::GlassColour c);
    struct Model
    {
        int layers = 0;                               // shown (0: no sample)
        std::array<gss::GrainPlace, maxLayers> layer {};
        gss::GrainPlace attack, all;                  // the attacks' own, the whole sound's (Classic)
        bool attackOwn = false;
        bool classic = false;                         // the whole sound in one cloud (its bands'), not the layers
        std::array<bool, maxLayers> silent {}, solo {};
        // How the clouds move as the controls set them (their paths; the sounding notes' own
        // come with setNotes).
        std::array<gss::GrainMotion, maxLayers> motion {};
        gss::GrainMotion wholeMotion;
        // The room's objects as the controls set them (stage 5e), the key the strings are tuned
        // to (a bit a pitch class; C major unless told).
        gss::Room room;
        gss::GravityWell well;
        std::uint16_t keyPcs = 0x0ab5;
        bool operator== (const Model&) const = default;
    };
    SpaceView();
    ~SpaceView() override;

    // The camera: a floor point (x -1..1 across, z 0 near .. 1 far) on the screen and back, and
    // where the lamp over it hangs (a light's cone starts there).
    juce::Point<float> floorAt (float x, float z) const;
    bool floorOf (juce::Point<float> screen, float& x, float& z) const;
    juce::Point<float> lampAt (float x, float z) const;
    void setModel (const Model& next);
    // Live (the owner's timer): each layer's light (0..1, as its grains light the window) and the
    // attacks' flash (0..1).
    void setLight (const std::array<float, maxLayers>& layerLight, float wholeLight, float attackFlash);
    // Live (the owner's timer): the sounding notes' clouds as the engines move them, oldest
    // first, taken at `stamp` (seconds, juce::Time's high-resolution counter).
    void setNotes (const gss::NoteMotion* notes, int count, double stamp);
    // GPU mode: the slab under it is the renderer's (it paints the room on a clear background).
    void setGpu (bool on);
    // A cloud moved or spread by the mouse (which: a layer 0..7, attacks, whole): its gesture's
    // begin and end, and its place as it goes.
    std::function<void (int which)> onBegin, onEnd;
    std::function<void (int which, const gss::GrainPlace& place)> onPlace;
    // An object moved or sized by the mouse (the well, the strings, a pane; begun and ended with
    // onBegin / onEnd and its number): its place as it goes (the strings: their depth z only).
    std::function<void (int object, float x, float z, float size)> onObject;
    // The object the mouse is on in the controls (-1: none): brighter in the room; off, its ghost.
    void setHotObject (int object);
    // The page it shows (2026-11-09, docs/art/space_ui.html): SPACE, the lights moved by hand (the
    // objects faint, not to be grabbed); FX, the objects moved by hand (a light clicked selects its
    // layer, no more).
    void setFxPage (bool fx);
    // Bare (the simple mode's picture): no frame and no words; it fades into the window round it.
    void setBare (bool on) noexcept { bare = on; }
    bool isBare() const noexcept { return bare; }
    bool fxPage() const noexcept { return onFx; }
    // The cloud or object selected in the controls (-1: none, ALL LAYERS): a layer in full, the
    // other layers dimmer; an object, the layers a little dimmer.
    void setSelected (int which);
    int selectedThing() const noexcept { return selected; }
    // Tests: a thing as if the mouse were over it; and the box last drawn for what is under the
    // mouse: how wide it is, how wide its longest line, how far right it reaches.
    void setHoverForTests (int which)
    {
        hover = which;
        hoverDrawn = {};
        repaint();
    }
    struct HoverDrawn
    {
        float box = 0.0f, text = 0.0f, right = 0.0f;
    };
    HoverDrawn hoverDrawnForTests() const noexcept { return hoverDrawn; }
    // A cloud or an object clicked (as it is grabbed), a layer Alt-clicked (its solo).
    std::function<void (int which)> onSelect;
    std::function<void (int layer)> onSolo;
    // Tests: how much the objects show now (eased: 0.12 on SPACE, 1 on FX).
    float objectsShown() const noexcept { return objV; }
    // (2026-11-10) The room drawn by the GPU renderer as MAIN's windows are (RoomLight.h): on
    // SPACE and FX whenever the GPU view is on (without it, the software room); look 0 forces the
    // software room (GSS_ROOM_LOOK=0, to compare).
    // exportRoom: this frame's cones, motes and floor for the renderer.
    int roomLook() const noexcept { return look; }
    void setRoomLook (int next);
    bool gpuRoom() const noexcept { return gpu && look > 0; }
    void exportRoom (gssvis::RoomLight& out, juce::Point<float> at);
    // For the controls (2026-11-09): a cloud's light now (0..1, eased); how much an object takes of
    // a cloud where its light is now (its share: the well's pull, the fog's, the strings', a pane's);
    // the strings: how many, the sounding chord's pitch classes (-1: none), the notes ringing.
    float cloudLight (int which) const noexcept { return lightOf (which); }
    float takesFrom (int object, int which) const noexcept;
    int stringCount() const noexcept { return objects.strings; }
    std::array<std::int8_t, 8> chordNow() const noexcept { return objects.chord; }
    juce::StringArray ringingNotes() const;
    // Live: how much of the light each object has now (0..1: its lamp in the controls).
    float objectLight (int object) const noexcept;
    // Tests: an object's handle (a well's or a pane's centre on the floor, the strings' line in
    // the middle), its ring's front; the object under a point (and how far its handle is).
    juce::Point<float> objectSpot (int object) const;
    juce::Point<float> objectRing (int object) const;
    int objectAt (juce::Point<float> p, bool& onRing, float* distance = nullptr) const;
    // Tests: the strings ringing now (the brightest's level), the fog's afterglows.
    float stringsRinging() const noexcept;
    int fogGlows() const noexcept { return objects.puffCount; }
    // Tests: the screen point of a cloud's spot on the floor and of its ring's front.
    juce::Point<float> spotOf (int which) const;
    juce::Point<float> ringOf (int which) const;
    int cloudAt (juce::Point<float> p, bool& onRing) const;
    // Tests (the timer's own step): the room's moving part at `now` (seconds on juce::Time's
    // high-resolution counter).
    void step (double now);
    // Tests: where a cloud's brightest light is on the floor now (false: it is dark); the motes
    // in the room; the frames a second it runs at.
    bool lightPlace (int which, float& x, float& z) const;
    int motesShown() const noexcept { return moteCount; }
    int frameRate() const noexcept { return rate; }
    double paintCost() const noexcept { return paintMs; }  // (ms a frame, eased)
    // A drag under way given up (its mouse-up lost, the room hidden, the editor going): its
    // gesture ended.
    void cancelDrag();
    bool isDragging() const noexcept { return dragging >= 0; }
    void visibilityChanged() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    void wake();                                // the timer running (at the rate the frames allow)
    juce::Point<float> worldAt (float wx, float wy, float wz) const;  // (the camera: a point of its world on the screen)
    gss::GrainPlace placeOf (int which) const;  // its own place (as the engine has it: a layer's alone)
    gss::GrainMotion motionOf (int which) const;  // as the controls set it (the attacks': none)
    juce::Colour colourOf (int which) const;
    float lightOf (int which) const;
    bool silentOf (int which) const;
    bool shownCloud (int which) const;
    // A sounding note's motion for a cloud (Classic: the whole's), and where its centre is.
    const gss::GrainMotion& noteMotion (int note, int which) const;
    void centreOf (int which, const gss::GrainMotion& m, double t, float& x, float& z) const;
    // Drawing: a light at a place (a cloud's spread, its colour); the ring of beads round a place.
    void drawLight (juce::Graphics& g, float x, float z, float spread, juce::Colour colour, float v, bool sharp);
    void drawRing (juce::Graphics& g, float x, float z, float spread, juce::Colour colour, float alpha, float size);
    void drawAnchor (juce::Graphics& g, int which);
    void drawMotes (juce::Graphics& g);
    void drawHover (juce::Graphics& g);
    void makeStill();                           // the haze and the floor's beads (on resize)
    // A mote's soft light in its colour (made once a colour, kept: an image used as a mask costs
    // the software renderer a millisecond a mote).
    const juce::Image& glowOf (juce::Colour c);
    void drawPaths (juce::Graphics& g);         // the moving clouds' paths
    void makeBackdrop();                        // the still part and the paths, one image (on a change)
    // A cloud or an object under a point (the closest handle; inside a pane's or the well's
    // disc, or on the strings, the object).
    int thingAt (juce::Point<float> p, bool& onRing) const;
    // How far a point is from a disc's edge on the floor (x, z, radius), as the screen shows it.
    float ringDistance (juce::Point<float> p, float x, float z, float r) const;

    // The room's objects (SpaceObjects.cpp).
    static constexpr int maxStrings = 32, maxPuffs = 140;
    struct Puff
    {
        float x = 0.0f, z = 0.0f, h = 0.0f, e = 0.0f, age = 0.0f;
        juce::Colour colour;
    };
    struct Objects
    {
        float wellLit = 0.0f, wellSpin = 0.0f, fogLit = 0.0f;
        std::array<float, gss::Room::maxPanes> glow {};
        std::array<float, maxStrings> ring {};       // each string's ringing (0..1)
        std::array<int, maxStrings> midi {};         // its note
        int strings = 0;
        std::uint16_t tunedTo = 0;                   // the key they were laid out for
        std::array<std::int8_t, 8> chord { -1, -1, -1, -1, -1, -1, -1, -1 };  // the sounding note's (the latest; 2026-11-23: the chord input's, up to eight)
        std::array<Puff, maxPuffs> puffs {};         // the fog's afterglows
        int puffCount = 0;
        std::array<float, things - clouds> hot {};   // each under the mouse (eased)
    } objects;
    int hotObject = -1;                              // the controls'
    void stepObjects (float dt);
    bool objectsMoving() const noexcept;
    bool objectOn (int which) const noexcept;
    float hotOf (int which) const noexcept;
    float fogSend (float z) const noexcept;
    float fogDepth (float share) const noexcept;  // where the fog takes this share of a grain
    float stringSend (float z) const noexcept;
    float paneShare (int pane, float x, float z) const noexcept;
    float wellPull (float x, float z) const noexcept;
    juce::Colour tinted (juce::Colour c, float x, float z) const;
    float stringHeight (int s) const noexcept;
    void retuneStrings();
    void paneRing (int pane, float height, juce::Point<float>* out, int n) const;
    void objectPlace (int which, float& x, float& z, float& size) const;
    void drawObjectsFloor (juce::Graphics& g);   // under the lights: the well, the panes' feet, the strings' line, the fog's depths
    void drawFogScatter (juce::Graphics& g);     // the deep lights' haze in the fog
    void drawObjectsLit (juce::Graphics& g);     // over the lights: the panes, the strings, the fog's afterglow
    void drawObjectMarks (juce::Graphics& g);
    void drawObjectHover (juce::Graphics& g, int which);
    juce::String objectsSaid() const;            // the room's title: the objects on
    juce::String objectsOnCloud (float x, float z) const;  // a cloud's readout: what the objects take of it

    struct Note
    {
        gss::NoteMotion m;
        double stamp = 0.0;     // when m was taken
        double at = 0.0;        // its time on its clock now (gone: where it stopped)
        float level = 0.0f;     // as drawn (gone: dying away)
        bool used = false, gone = false;
    };
    struct Light
    {
        int which = 0, note = -1;   // its cloud, its note's slot (-1: none known, at its place)
        float x = 0.0f, z = 0.0f;   // where its centre is now
        float v = 0.0f;             // as drawn (crowding taken in)
        float share = 1.0f;         // its note's share of its cloud's light
        float crowd = 1.0f;
    };
    struct Mote
    {
        int which = 0, note = -1;
        std::uint64_t serial = 0;   // its note's (gone with it)
        float u = 0.0f, w = 0.0f;   // born this far from the centre
        float h = 0.0f;             // its height up the cone (0 the floor .. 1 the source)
        float age = 0.0f, life = 1.0f, k = 1.0f, band = 0.5f, seed = 0.5f;
    };
    struct Trail
    {
        float x = 0.0f, z = 0.0f, heat = 0.0f;
    };
    // A light as drawn: lights on one point with one spread are one (their colours mixed, as
    // bright as together; a stack of layers in one place costs one cone).
    struct Draw
    {
        float x = 0.0f, z = 0.0f, spread = 0.0f, v = 0.0f, r = 0.0f, g = 0.0f, b = 0.0f;
        bool sharp = false, moved = false;
        juce::Colour colour() const noexcept;
    };
    static constexpr int maxNotes = 8, maxMotes = 420, maxTrail = 120;
    int look = 1;
    // Each mote as drawn this frame (findMotes; drawMotes and exportRoom read it).
    struct MoteSpot
    {
        juce::Point<float> p;
        float v = 0.0f, d = 0.0f, scale = 1.0f, life = 0.0f, k = 1.0f;
        juce::Colour c;
    };
    std::vector<MoteSpot> spots;
    void findMotes();
    void collectDraws();  // the lights as drawn (draws)
    gssvis::RoomLight::Cone coneOf (float x, float z, float spread, juce::Colour colour, float v, bool sharp) const;
    std::shared_ptr<const std::vector<gssvis::RoomLight::FloorBead>> floorBeads;
    int floorW = 0, floorH = 0;
    void layFloorBeads();
    // (step 2) The drawing shared by the software room and the GPU's: exportRoom sets gpuOut
    // and draws, each element that the GPU draws going there (emit...); paint on the GPU sets
    // overlayOnly, drawing only what the GPU does not (the words, the well's dark lens, the
    // panes' faint bodies). emitScale: the objects' share (faint on SPACE).
    gssvis::RoomLight* gpuOut = nullptr;
    juce::Point<float> gpuAt;
    bool overlayOnly = false;
    float emitScale = 1.0f;
    bool cpuDraws() const noexcept { return gpuOut == nullptr && ! overlayOnly; }  // a GPU-drawn element, drawn here
    bool cpuOnly() const noexcept { return gpuOut == nullptr; }                       // an element only drawn here
    void emitRect (juce::Rectangle<float> r, juce::Colour c);
    void emitRects (const juce::RectangleList<float>& list, juce::Colour c);
    void emitLine (juce::Point<float> a, juce::Point<float> b, float width, juce::Colour ca, juce::Colour cb, bool soft = false);
    void emitGlow (juce::Point<float> c, float rx, float ry, juce::Colour colour, float level);
    void drawTrails (juce::Graphics& g);
    bool objectsShownNow() const;

    Model model;
    std::array<float, maxLayers> light {};
    float wholeLight = 0.0f, flash = 0.0f;
    std::array<float, clouds> shown {};          // each cloud's light as drawn (eased)
    std::array<Note, maxNotes> notes {};
    std::vector<Light> lights;                   // this frame's (far to near)
    std::vector<Draw> draws;                     // (paint's, kept: no allocation a frame)
    std::array<Mote, maxMotes> motes {};
    int moteCount = 0;
    float spawn = 0.0f;                          // motes owed (fractions carried over)
    std::array<std::array<Trail, maxTrail>, clouds> trails {};
    std::array<int, clouds> trailStart {}, trailCount {};
    std::uint32_t random = 0x9e3779b9u;
    float nextRandom() noexcept;
    // The haze and floor beads; with the paths' beads on them (one image a frame to lay: the
    // software view's frames cost half as much); a mote's soft light.
    // (in memory where the renderer draws in software, its own kind elsewhere: a software
    // renderer reading back native images every frame would take a hundred times as long)
    juce::Image still, backdrop;
    struct Glow
    {
        std::uint32_t key = 0;
        juce::Image image;
    };
    std::vector<Glow> glows;
    bool softwareImages = false, imagesChosen = false;
    juce::Image newImage (int w, int h) const;
    Model pathsFor;                  // what of the model the backdrop's paths were drawn for (pathsOf), and their hover
    int pathsHover = -2, pathsSelected = -2;
    bool onFx = false;               // (2026-11-09) the FX page's room
    bool bare = false;
    int selected = -1;               // the controls' selection (-1: none)
    float objV = 0.12f;              // how much the objects show (eased to 0.12 on SPACE, 1 on FX)
    float selK (int which) const noexcept;  // a cloud's light by the selection (1: as it is)
    void drawArchitecture (juce::Graphics& g);  // the far wall, the horizon, the floor's sheen (in the still part)
    bool gpu = false;
    int hover = -1, dragging = -1;
    HoverDrawn hoverDrawn;
    bool hoverRing = false, dragRing = false;
    gss::GrainPlace dragFrom;
    float dragX = 0.0f, dragZ = 0.0f, dragSize = 0.0f;  // (an object's place when grabbed)
    juce::Point<float> dragStart, grabSpot;  // (where it was grabbed, where its spot was then)
    double clock = 0.0, lastStep = 0.0;
    // The frames: as many a second as its painting allows (60, 30 or 20), by its cost.
    int rate = 60;
    double paintMs = 0.0, rateCheckedAt = 0.0;
    // (the camera, in its own units: the floor from z0 to z0 + depth ahead, roomWidth either side)
    float cx = 0.0f, cy = 0.0f, f = 1.0f;
    // (chosen in resized() by the room's shape; as they start: the wide room's, 2026-11-09)
    static constexpr float z0 = 2.3f, roomWidth = 1.95f;
    float eye = 1.1f, depth = 4.6f, lightHeight = 2.65f;
    bool wideCamera = true;
};

} // namespace gssui
