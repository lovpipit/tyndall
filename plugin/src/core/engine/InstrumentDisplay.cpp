// Instrument: what the display and the tests read (stats, levels, playheads, bands, motions), split from
// Instrument.cpp 2026-11-09.

#include "core/engine/InstrumentInternal.h"

namespace gss
{
float Instrument::timeLevelForTests() const noexcept
{
    return current != nullptr ? current->part[0].levelTime : 1.0f;
}

float Instrument::tilesLevelForTests() const noexcept
{
    return current != nullptr ? current->part[0].levelTiles : 1.0f;
}

Instrument::Stats Instrument::stats() const noexcept
{
    Stats s = counters;  // plus the voices still sounding
    for (const auto& v : voices)
        if (v->stage != Voice::Stage::idle && v->stage != Voice::Stage::waiting)
            for (Part& p : v->part)
                if (p.on && p.useTime && p.timeStarted)
                {
                    s.displacedGrains += p.time.grains().displacedGrains();
                    s.heldGrains += p.time.grains().heldGrains();
                }
    return s;
}

bool Instrument::noteHeld() const noexcept
{
    return current != nullptr && current->stage == Voice::Stage::sounding;
}

void Instrument::setTileMakeUpForTests (bool enabled) noexcept
{
    for (auto& v : voices)
        if (v != nullptr)
            for (Part& p : v->part)
                if (p.asset != nullptr)
                {
                    settleTiles (p);
                    p.tiles.setSynthesisMakeUp (enabled);
                }
}

void Instrument::setFramesAheadOnHelpers (bool enabled) noexcept
{
    aheadAllowed = enabled;
    aheadHere = false;
    useHelpersAhead (enabled);
}

void Instrument::setRenderAhead (bool enabled) noexcept
{
    for (auto& v : voices)
        if (v != nullptr)
            for (Part& p : v->part)
                if (p.asset != nullptr)
                    p.time.setRenderAhead (enabled);
}

std::size_t Instrument::bytes() const noexcept
{
    std::size_t total = 0;
    for (const auto& part : timeBuffer)
        total += (part[0].size() + part[1].size()) * sizeof (float);
    for (const auto& part : transientBuffer)
        total += (part[0].size() + part[1].size()) * sizeof (float);
    for (const auto& v : voices)
        if (v != nullptr)
        {
            total += sizeof (Voice);
            for (const Part& p : v->part)
                if (p.asset != nullptr)
                    total += p.time.bytes() + p.transientGroups.bytes()
                           + (p.tileOut[0].size() + p.tileOut[1].size() + p.tileNext[0].size() + p.tileNext[1].size()) * sizeof (float)
                           + (p.tileParticles != nullptr ? sizeof (HeldParticles) : 0);
        }
    return total;  // plus each voice's grain pool and tile engine buffers
}

int Instrument::displayPlayheads (double& main, double* at, double* spray, float* gain, int max) const noexcept
{
    const Voice* v = current;
    if (asset == nullptr || v == nullptr || v->stage == Voice::Stage::idle || v->stage == Voice::Stage::waiting)
        return 0;
    const Part& a = v->part[0];
    const GrainSettings& g = v->settings.grains;
    const double seconds = static_cast<double> (v->age) / asset->sampleRate;
    main = g.startSec + a.mainOffset / a.ratio + g.speed * seconds;  // (timeline seconds)
    const int layers = std::min ({ max, asset->numLayers, InstrumentSettings::maxLayers });
    for (int k = 0; k < layers; ++k)
    {
        const GrainProgram& p = a.programs[static_cast<std::size_t> (k)];
        at[k] = g.startSec + p.offsetSec / a.ratio + g.speed * p.speedScale * seconds;
        spray[k] = std::max (0.0, g.spraySec) * p.sprayScale;
        gain[k] = p.gain;
    }
    return layers;
}

int Instrument::displayBands (float* x, double* at, double* spray, int max) const noexcept
{
    const Voice* v = current;
    if (asset == nullptr || v == nullptr || v->stage == Voice::Stage::idle || v->stage == Voice::Stage::waiting)
        return 0;
    const Part& a = v->part[0];
    if (! a.curves.on())
        return 0;
    int n = a.useTiles ? a.tiles.displayBands (x, at, spray, max, a.tileShown) : 0;  // (where the frames taken read)
    if (n == 0 && a.useTime)
        n = a.time.displayBands (x, at, spray, max);
    // (onto the timeline through A's clip: its sample's seconds back to timeline seconds)
    if (a.ratio != 1.0 || a.origin != 0.0)
        for (int i = 0; i < n; ++i)
        {
            at[i] = (at[i] - a.origin) / std::max (1.0e-9, a.ratio);
            spray[i] /= std::max (1.0e-9, a.ratio);
        }
    return n;
}

bool Instrument::displayEnvelope (double& seconds, bool& released) const noexcept
{
    const Voice* v = current;
    seconds = 0.0;
    released = false;
    if (asset == nullptr || v == nullptr || v->stage == Voice::Stage::idle || v->stage == Voice::Stage::waiting)
        return false;
    seconds = static_cast<double> (v->envClock) / std::max (1.0, static_cast<double> (asset->sampleRate));
    released = v->stage != Voice::Stage::sounding;
    return true;
}

int Instrument::displayState (float& level, bool* frozen, int max) const noexcept
{
    const Voice* v = current;
    level = 0.0f;
    if (asset == nullptr || v == nullptr || v->stage == Voice::Stage::idle || v->stage == Voice::Stage::waiting)
        return 0;
    level = static_cast<float> (std::clamp (v->env, 0.0, 1.0));
    const Part& a = v->part[0];
    const bool still = v->frozen || v->settings.playheadMode == PlayheadMode::hold || ! (v->settings.grains.speed > 0.0);
    const int layers = std::min ({ max, asset->numLayers, InstrumentSettings::maxLayers });
    for (int k = 0; k < layers; ++k)
        frozen[k] = still || ! (a.programs[static_cast<std::size_t> (k)].speedScale > 0.0);
    return layers;
}

int Instrument::displayMotions (NoteMotion* out, int max) const noexcept
{
    static_assert (NoteMotion::maxLayers == InstrumentSettings::maxLayers);
    if (asset == nullptr || out == nullptr || max <= 0)
        return 0;
    std::array<const Voice*, maxVoices> sounding {};
    int n = 0;
    for (const auto& v : voices)
        if (v != nullptr && v->stage != Voice::Stage::idle && v->stage != Voice::Stage::waiting)
            sounding[static_cast<std::size_t> (n++)] = v.get();
    std::sort (sounding.begin(), sounding.begin() + n, [] (const Voice* a, const Voice* b) { return a->serial < b->serial; });
    n = std::min (n, max);
    for (int i = 0; i < n; ++i)
    {
        const Voice& v = *sounding[static_cast<std::size_t> (i)];
        NoteMotion& o = out[i];
        o.serial = v.serial;
        o.seconds = static_cast<double> (v.age) / asset->sampleRate;
        o.level = static_cast<float> (std::clamp (v.env * v.xfade, 0.0, 1.0));
        o.whole = v.part[0].curves.on();
        o.motions = layerMotions (v, v.part[0], v.settings);
        {
            // (its chord, as the room's objects take it: renderRoom's, the chord input's if any)
            int pcs[maxChordNotes] {};
            pcsOf (chordOf (v.steps, chordHeld), pcs);
            for (std::size_t j = 0; j < o.chord.size(); ++j)
                o.chord[j] = static_cast<std::int8_t> (static_cast<int> (j) < maxChordNotes ? pcs[j] : -1);
        }
    }
    return n;
}

int Instrument::soundingVoices() const noexcept
{
    int n = 0;
    for (const auto& v : voices)
        n += v->stage != Voice::Stage::idle && v->stage != Voice::Stage::waiting ? 1 : 0;
    return n;
}
} // namespace gss
