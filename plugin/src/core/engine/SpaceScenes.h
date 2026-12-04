#pragma once

// Ready-made scenes for the SPACE page (2026-11-07; the user: "make a few presets with an obvious
// effect"). Each sets every layer's place and motion (Modern), the whole sound's (Classic) and how
// far the layers' movements are staggered; the attacks follow the layers. The clouds that move
// (orbit, swing, drift, breathe, swarm) run free (2026-11-08: the room moving under the notes,
// short ones included); the grains' own motions have no clock (auto). One list for the plug-in's
// Scene menu and the listening renders (bench "scenes", "clocks").

#include "Instrument.h"

#include <algorithm>
#include <array>

namespace gss
{
struct SpaceScene
{
    const char* name = "";
    const char* about = "";  // what is heard, in a line
    std::array<GrainPlace, InstrumentSettings::maxLayers> places {};
    std::array<GrainMotion, InstrumentSettings::maxLayers> motions {};  // (their kind, flow and amount)
    GrainPlace whole {};
    GrainMotion wholeMotion {};
    float stagger = 0.0f;  // 0 the layers together .. 1 each further along (layerPhase)
};

inline constexpr int numSpaceScenes = 10;

// Scene `index` (0 .. numSpaceScenes - 1) for `layers` layers (fanned across their share of the
// room in layer order; any number: the ones past it as the last).
inline SpaceScene spaceScene (int index, int layers) noexcept
{
    const int n = std::clamp (layers, 1, InstrumentSettings::maxLayers);
    const auto fan = [n] (int k, float half) {
        return n > 1 ? -half + 2.0f * half * static_cast<float> (std::min (k, n - 1)) / static_cast<float> (n - 1) : 0.0f;
    };
    SpaceScene s;
    const auto set = [&s, &fan] (float half, float x, float z, float spread, Motion kind, Flow flow, float amount) {
        for (int k = 0; k < InstrumentSettings::maxLayers; ++k)
        {
            const auto i = static_cast<std::size_t> (k);
            s.places[i] = { std::clamp (x + fan (k, half), -1.0f, 1.0f), z, spread };
            s.motions[i].kind = kind;
            s.motions[i].flow = flow;
            s.motions[i].amount = amount;
            s.motions[i].clock = s.motions[i].movesCloud() ? MotionClock::free : MotionClock::automatic;
        }
        s.whole = { x, z, spread > 0.0f ? std::min (1.0f, spread + 0.1f) : 0.0f };  // (one cloud: a little wider)
        s.wholeMotion = s.motions[0];
    };
    switch (std::clamp (index, 0, numSpaceScenes - 1))
    {
        case 0:
            s.name = "Still";
            s.about = "Every cloud back in the middle, still";
            set (0.0f, 0.0f, 0.0f, 0.0f, Motion::none, Flow::none, 0.5f);
            break;
        case 1:
            s.name = "Pendulum";
            s.about = "The whole sound swinging from the far left to the far right and back";
            set (0.15f, 0.0f, 0.1f, 0.15f, Motion::swing, Flow::none, 1.0f);
            break;
        case 2:
            s.name = "Vortex";
            s.about = "Circling round behind its place, the layers trailing one another";
            set (0.0f, 0.0f, 0.1f, 0.2f, Motion::orbit, Flow::none, 0.8f);
            s.stagger = 0.3f;
            break;
        case 3:
            s.name = "Tide";
            s.about = "Going back into the room and coming forward once a bar, the layers in a wave";
            set (0.6f, 0.0f, 0.0f, 0.2f, Motion::breathe, Flow::none, 1.0f);
            s.stagger = 0.5f;
            break;
        case 4:
            s.name = "Flock";
            s.about = "Wandering about the room together, like a flock";
            set (0.2f, 0.0f, 0.15f, 0.25f, Motion::swarm, Flow::none, 1.0f);
            s.stagger = 0.2f;
            break;
        case 5:
            s.name = "Spectrum";  // (2026-11-09: not to be mistaken for the Prism effect)
            s.about = "Split by pitch across the whole room: the sample's lows hard left, its highs hard right";
            set (0.0f, 0.0f, 0.1f, 0.1f, Motion::spectral, Flow::none, 1.0f);
            break;
        case 6:
            s.name = "Wind";
            s.about = "Blown from the left across to the right and back, each grain darkening as it sounds";
            set (0.15f, -0.6f, 0.15f, 0.25f, Motion::drift, Flow::fall, 1.0f);
            s.stagger = 0.2f;
            break;
        case 7:
            s.name = "Bloom";
            s.about = "Each grain born in the middle and opening outwards, brightening as it sounds";
            set (0.2f, 0.0f, 0.1f, 0.6f, Motion::bloom, Flow::rise, 1.0f);
            break;
        case 8:
            s.name = "Fade";
            s.about = "Each grain loud, near and clear as it starts, its tail going back into the room and darker";
            set (0.3f, 0.0f, 0.0f, 0.3f, Motion::recede, Flow::fall, 1.0f);
            break;
        default:
            s.name = "Rewind";
            s.about = "Each grain swelling forward out of the dark at the back, loudest as it arrives, like a reverb played backwards";
            set (0.3f, 0.0f, 0.0f, 0.3f, Motion::approach, Flow::rise, 1.0f);
            break;
    }
    return s;
}

// A scene into the settings: the places and motions (their phases by its stagger), the whole
// sound's, the attacks following the layers; `barSec` a bar at the tempo (breathe).
inline void applySpaceScene (const SpaceScene& scene, InstrumentSettings& s, float barSec) noexcept
{
    for (int k = 0; k < InstrumentSettings::maxLayers; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        s.places[i] = scene.places[i];
        GrainMotion m = scene.motions[i];
        m.barSec = barSec;
        m.phase = layerPhase (k, scene.stagger);
        s.motions[i] = m;
    }
    s.wholePlace = scene.whole;
    s.wholeMotion = scene.wholeMotion;
    s.wholeMotion.barSec = barSec;
    s.wholeMotion.phase = 0.0f;
    s.attackOwnPlace = false;
}
} // namespace gss
