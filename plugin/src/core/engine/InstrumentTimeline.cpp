// Instrument: the tracks' timeline (which clip, piece and part a note plays at a time; the parts' gains),
// split from Instrument.cpp 2026-11-09.

#include "core/engine/InstrumentInternal.h"

namespace gss
{
ClipPlace Instrument::clipOf (int slot, const InstrumentSettings& s) const noexcept
{
    if (slot < 0 || slot >= numClipSlots)
        return {};
    const SlotAsset* a = pieceAsset (slot % 2, slot / 2);
    if (a == nullptr || a->numSamples <= 0 || a->sampleRate <= 0)
        return {};
    const double seconds = static_cast<double> (a->numSamples) / a->sampleRate;
    if (slot != 1)
        return placeClip (s.clips[static_cast<std::size_t> (slot)], seconds);
    const ClipPlace placeA = clipOf (0, s);
    // (following A: A's first sample's clip; without it, B's own)
    return placeClip (s.clips[1], seconds, placeA.on ? &placeA : nullptr, static_cast<double> (asset->numSamples) / asset->sampleRate, ratioB);
}

double Instrument::timelineSeconds (const InstrumentSettings& s) const noexcept
{
    double end = 0.0;
    for (int slot = 0; slot < numClipSlots; ++slot)
        if (const ClipPlace c = clipOf (slot, s); c.on)
            end = std::max (end, c.end);
    return end;
}

int Instrument::pieceAt (int track, const InstrumentSettings& s, double t, int prefer) const noexcept
{
    if (! std::isfinite (t))
        return -1;
    if (prefer >= 0 && clipOf (clipSlot (track, prefer), s).covers (t))
        return prefer;
    int best = -1;
    double bestStart = 0.0;
    for (int q = 0; q < maxPieces; ++q)
        if (const ClipPlace c = clipOf (clipSlot (track, q), s); c.covers (t) && (best < 0 || c.start < bestStart))
        {
            best = q;
            bestStart = c.start;
        }
    return best;
}

void Instrument::choosePieces (Voice& v, const InstrumentSettings& s, double t) const noexcept
{
    for (int track = 0; track < 2; ++track)
    {
        const int q = pieceAt (track, s, t, v.piece[static_cast<std::size_t> (track)]);
        v.piece[static_cast<std::size_t> (track)] = q >= 0 && pieceAsset (track, q) != nullptr ? q : std::max (0, firstPiece (track));
    }
}

bool Instrument::bindPart (Voice& v, int track) noexcept
{
    Part& p = v.part[track];
    int& q = v.piece[static_cast<std::size_t> (track)];
    const SlotAsset* s = pieceAsset (track, q);
    if (s == nullptr)
    {
        q = std::max (0, firstPiece (track));
        s = pieceAsset (track, q);
    }
    if (s == nullptr || p.asset == nullptr)
        return false;
    if (p.asset != s)
    {
        dropTileFrame (p);  // (its last note's: not to be heard)
        const SlotAsset* was = p.asset;
        if (! (p.time.bind (*s) && p.tiles.bind (*s) && p.transientGroups.bind (*s)))
        {
            p.time.bind (*was);
            p.tiles.bind (*was);
            p.transientGroups.bind (*was);
            q = p.piece;
            return false;
        }
        p.transients.bind (*s);
        p.asset = s;
        p.transientX = transientCurveX (*s);
        p.excessLayout = nullptr;  // (its sub-bands' overlap again for its spectrum)
    }
    p.piece = q;
    p.shares = &shares[static_cast<std::size_t> (track)][static_cast<std::size_t> (q)];
    const int slot = clipSlot (track, q);
    p.time.setParticleSink (particleSink, slot);
    p.tiles.setParticleSink (particleSink != nullptr ? p.tileParticles.get() : nullptr, slot);
    p.transients.grains().setParticleSink (particleSink, Particle::Kind::attack, 1, nullptr, -1, slot);
    p.transientGroups.setParticleSink (particleSink, slot);
    return true;
}

// Inside the timeline (after its first clip's start, before its last one's end) where no clip of
// either track is: silent. (Before the first and after the last, as ever: the samples read on.)
void Instrument::gapGate (Voice& v, const InstrumentSettings& s, double t) const noexcept
{
    double first = 0.0, last = 0.0;
    bool any = false, covered = false;
    for (int slot = 0; slot < numClipSlots; ++slot)
        if (const ClipPlace c = clipOf (slot, s); c.on)
        {
            first = any ? std::min (first, c.start) : c.start;
            last = any ? std::max (last, c.end) : c.end;
            any = true;
            covered = covered || c.covers (t);
        }
    v.gateTarget = ! any || ! std::isfinite (t) || covered || t <= first || t >= last ? 1.0 : 0.0;
}

InstrumentSettings Instrument::atTimeline (const InstrumentSettings& s, double t) const noexcept
{
    // Over one sample only: every grain from it (the A/B mix, the layers' pushes and the curve
    // aside); over both, or neither, as the controls say.
    if (assetB == nullptr || ! std::isfinite (t))
        return s;
    const bool inA = pieceAt (0, s, t) >= 0, inB = pieceAt (1, s, t) >= 0;
    if (inA == inB)
        return s;
    InstrumentSettings out = s;
    out.mixB = inB ? 1.0f : 0.0f;
    for (auto& layer : out.layers)
        layer.mixB = 0.0f;
    out.curves.mixB = Curve {};
    return out;
}

void Instrument::placeParts (Voice& v, const InstrumentSettings& s) noexcept
{
    for (int i = 0; i < 2; ++i)
    {
        const ClipPlace c = clipOf (clipSlot (i, v.piece[static_cast<std::size_t> (i)]), s);
        v.part[i].ratio = c.on ? c.rate : 1.0;
        v.part[i].origin = c.on ? c.origin : 0.0;
    }
    // A's playheads from the timeline into its seconds (B's: deriveB).
    Part& a = v.part[0];
    a.grains.startSec = a.origin + a.ratio * a.grains.startSec;
    a.grains.speed *= a.ratio;
    a.mainOffset *= a.ratio;
    for (auto& q : a.programs)
        q.offsetSec *= a.ratio;
}

double Instrument::timelineNow (const Voice& v) const noexcept
{
    const Part& a = v.part[0];
    const GrainSettings& g = v.settings.grains;
    return g.startSec + a.mainOffset / a.ratio + g.speed * static_cast<double> (v.age) / asset->sampleRate;
}

float Instrument::mixOf (const InstrumentSettings& s, int layer) const noexcept
{
    if (assetB == nullptr)
        return 0.0f;
    const float main = std::isfinite (s.mixB) ? s.mixB : 0.0f;
    if (s.layerMode == LayerMode::classic)
        return std::clamp (main, 0.0f, 1.0f);
    float own = layer >= 0 && layer < InstrumentSettings::maxLayers && std::isfinite (s.layers[static_cast<std::size_t> (layer)].mixB)
                  ? s.layers[static_cast<std::size_t> (layer)].mixB
                  : 0.0f;
    if (asset->numLayers > InstrumentSettings::maxControlledLayers && layer >= 0)
        own = s.curves.mixB.at (static_cast<float> (layer) / static_cast<float> (asset->numLayers - 1));
    return std::clamp (main + own, 0.0f, 1.0f);
}

float Instrument::partGain (int part, int piece, const InstrumentSettings& s) const noexcept
{
    const auto finiteGain = [] (float g) { return std::isfinite (g) ? std::clamp (g, 0.0f, 16.0f) : 1.0f; };
    if (s.matchLevels)
        return pieceMatch[static_cast<std::size_t> (std::clamp (part, 0, 1))][static_cast<std::size_t> (std::clamp (piece, 0, maxPieces - 1))];
    return finiteGain (part == 0 ? s.gainA : s.gainB);
}
} // namespace gss
