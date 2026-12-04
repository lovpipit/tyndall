#pragma once

// For display: the grains, spectral tiles and attack grains as the engines start them (the
// editor draws them where they read). Optional: an engine without a sink tells no one, and
// telling changes nothing in what it renders.

#include <cstdint>

namespace gss
{

struct Particle
{
    enum class Kind : std::uint8_t
    {
        grain,   // a time-domain grain (one layer, one sub-band or the full band)
        tile,    // a spectral tile (one layer, one band)
        attack   // a grain of the attacks (the transient part)
    };
    Kind kind = Kind::grain;
    bool backwards = false;
    std::uint8_t slot = 0;           // the sample it reads: its clip slot (clipSlot (track, piece): 0 A's first, 1 B's; slot % 2 its track)
    std::int8_t layer = -1;          // -1: the attacks of every layer
    float sourceSec = 0.0f;          // the earliest source second it reads
    float spanSec = 0.0f;            // how much of the source it reads
    float lengthSec = 0.0f;          // how long it sounds
    float loHz = 0.0f, hiHz = 0.0f;  // its frequency band (both 0: all of it)
    float gain = 1.0f;
    float x = 0.0f, z = 0.0f;        // where it sits in the room (Placement.h; 0, 0: the centre)
    double stamp = 0.0;              // set by the sink (when it was told)
};

// Told of every particle started; called on the audio thread, so it must not block or allocate.
class ParticleSink
{
public:
    virtual ~ParticleSink() = default;
    virtual void add (const Particle& particle) noexcept = 0;
};

} // namespace gss
