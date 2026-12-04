#include "plugin/LiveLight.h"

#include "core/engine/Curves.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr std::size_t mostKept = 2500;        // particles kept per sample (the newest)
constexpr std::size_t mostFootprints = 1500;  // drawn per window (the newest: the GPU's additive overdraw stays bounded)
} // namespace

LiveLight::LiveLight (GssAudioProcessor& p) : processor (p), positionParam (p.heard ("position"))
{
    for (auto& list : kept)
        list.reserve (mostKept + taken.size());  // (no allocation once drawing)
}

float LiveLight::light (int slot) const noexcept
{
    return shownLight[static_cast<std::size_t> (std::clamp (slot, 0, 1))].load (std::memory_order_relaxed);
}

float LiveLight::coverage (int slot) const noexcept
{
    return shownCoverage[static_cast<std::size_t> (std::clamp (slot, 0, 1))].load (std::memory_order_relaxed);
}

float LiveLight::layerLight (int slot, int k) const noexcept
{
    if (k < 0 || k >= gssvis::Scene::maxRails)
        return 0.0f;
    return shownLayer[static_cast<std::size_t> (std::clamp (slot, 0, 1))][static_cast<std::size_t> (k)].load (std::memory_order_relaxed);
}

// The particles shown: each sample's, sounding, until their light is out.
void LiveLight::keep (const gss::Particle* list, int count, double now, const gssvis::Scene& scene)
{
    for (auto& k : kept)
        k.erase (std::remove_if (k.begin(), k.end(),
                                 [now] (const gss::Particle& p) { return now - p.stamp > std::max (0.6, static_cast<double> (p.lengthSec)) + 0.05; }),
                 k.end());
    for (int i = 0; i < count; ++i)
    {
        const auto& p = list[i];
        const int slot = static_cast<int> (p.slot) % 2;  // (its track's window)
        const auto& w = scene.window[static_cast<std::size_t> (slot)];
        const auto* piece = w.pieceOf (static_cast<int> (p.slot));
        // (a scene without its samples listed, as before the tracks: the window's own, its first)
        const auto& o = piece != nullptr ? piece->overview : (w.numPieces == 0 && p.slot < 2 ? w.overview : nullptr);
        if (o == nullptr || ! (p.gain > 0.0f) || p.layer >= o->layers)
            continue;
        kept[static_cast<std::size_t> (slot)].push_back (p);
    }
    for (auto& k : kept)
        if (k.size() > mostKept)
            k.erase (k.begin(), k.begin() + static_cast<std::ptrdiff_t> (k.size() - mostKept));
}

void LiveLight::fill (gssvis::Scene& scene, double now)
{
    if (! scene.live)
    {
        wasLive = false;
        return;
    }
    if (! wasLive)
    {
        // (the message thread took the particles until now; the ones it kept are its own)
        for (auto& k : kept)
            k.clear();
        sound = {};
        lastFrame = 0.0;
        wasLive = true;
    }
    for (int i = 0; i < 4; ++i)  // (at most four bufferfuls a frame)
    {
        const int n = processor.takeParticles (taken.data(), static_cast<int> (taken.size()));
        keep (taken.data(), n, now, scene);
        if (n < static_cast<int> (taken.size()))
            break;
    }
    // The playheads now (B's at the same percentage of it), or none once the host stopped calling
    // the audio. (The snapshot has one reader at a time: in GPU mode this thread, the message
    // thread no longer reading it.)
    const auto shown = gssvis::shownPlayheads (processor.getPlayheads(), scene.window[0].overview.get(), scene.window[1].overview.get(), now);
    const float position = positionParam != nullptr ? positionParam->load() / 100.0f : 0.0f;
    shownPlayhead.store (shown[0].layers > 0 || shown[1].layers > 0 ? (shown[0].layers > 0 ? shown[0].main : shown[1].main) : -1.0,
                         std::memory_order_relaxed);
    const float snap = processor.getShownSnap();  // (with its modulation)
    // Stage 4 (the user's): the light as much as the grains light: the share of the window their
    // footprints cover, none in silence (the sound under -60 dB); rising fast, falling slowly.
    const float db = 20.0f * std::log10 (std::max (processor.getSoundLevel(), 1.0e-6f));
    const float audible = std::clamp ((db + 66.0f) / 18.0f, 0.0f, 1.0f);
    const double step = lastFrame > 0.0 ? now - lastFrame : 0.0;
    const auto dt = static_cast<float> (std::clamp (step, 0.0, 0.1));
    lastFrame = now;
    glint.follow (step, scene.mouseIn, scene.mouse.x, scene.mouse.y);
    scene.bandX = glint.bandX();
    scene.time = now;
    for (int slot = 0; slot < scene.windows && slot < 2; ++slot)
    {
        const auto s = static_cast<std::size_t> (slot);
        auto& w = scene.window[s];
        const auto& h = shown[s];
        const double resting = position * (w.overview != nullptr ? w.overview->seconds : 0.0);
        w.glintX = glint.across (w.slab.getX(), w.slab.getY(), w.slab.getWidth());
        fillWindow (w, slot, h, resting, snap, now);
        float covered = 0.0f;
        std::array<float, gssvis::Scene::maxRails> byLayer {};
        for (const auto& f : w.footprints)
            if (! f.attack)
            {
                const float area = 4.0f * f.hw * f.hh * std::min (1.0f, f.level);
                covered += area;
                if (f.layer >= 0 && f.layer < gssvis::Scene::maxRails)
                    byLayer[static_cast<std::size_t> (f.layer)] += area;
            }
        const float plotArea = std::max (1.0f, w.plot.getWidth() * w.plot.getHeight());
        const float cover = covered / plotArea;
        // Each layer's rail (and lamp): lit as much as its grains light the window (its share of
        // the window's light at a layer's fair share of the coverage); breathing while split again.
        const int layers = w.overview != nullptr ? std::max (1, w.overview->layers) : 1;
        for (int k = 0; k < gssvis::Scene::maxRails; ++k)
        {
            const auto i = static_cast<std::size_t> (k);
            const float target = audible * std::clamp (std::sqrt (byLayer[i] / plotArea / (0.12f / static_cast<float> (layers))), 0.0f, 1.0f);
            float& e = layerEase[s][i];
            e += (target - e) * std::min (1.0f, dt / (target > e ? 0.05f : 0.3f));
            w.rails[i].level = w.breathing ? gssvis::breathing (now + 0.2 * k) : e;
            shownLayer[s][i].store (e, std::memory_order_relaxed);
        }
        const float target = audible * std::clamp (std::sqrt (cover / 0.12f), 0.0f, 1.0f);
        sound[s] += (target - sound[s]) * std::min (1.0f, dt / (target > sound[s] ? 0.05f : 0.3f));
        w.soundLight = sound[s];
        // Classic's rungs: each lit as much as its band's grains light the window (a grain's band:
        // the rung nearest its middle; its fair share of the coverage as a rail's); one band: the
        // whole window's light.
        // (eased by band; all out again when the bands change: Shape moved, Classic left)
        if (w.rungsWhole || w.numRungs <= 0 || w.rungGap != rungGapEased[s])
        {
            rungEase[s].fill (0.0f);
            rungGapEased[s] = w.rungsWhole || w.numRungs <= 0 ? -1.0f : w.rungGap;
        }
        if (w.rungsWhole && w.numRungs > 0)
            w.rungs[0].level = sound[s];
        else if (w.numRungs > 0 && w.rungGap > 0.0f)
        {
            std::array<float, gssvis::Scene::maxRungs> byRung {};
            const int n = std::min (w.numRungs, gssvis::Scene::maxRungs);
            int inside = 0;
            for (int i = 0; i < n; ++i)
                inside += w.rungs[static_cast<std::size_t> (i)].y >= 0.0f && w.rungs[static_cast<std::size_t> (i)].y <= w.plot.getHeight() ? 1 : 0;
            for (const auto& f : w.footprints)
                if (! f.attack)
                {
                    const int i = static_cast<int> (std::lround ((w.rungs[0].y - f.cy) / w.rungGap));
                    if (i >= 0 && i < n)
                        byRung[static_cast<std::size_t> (i)] += 4.0f * f.hw * f.hh * std::min (1.0f, f.level);
                }
            const float fair = 0.12f / static_cast<float> (std::max (1, inside));
            for (int i = 0; i < n; ++i)
            {
                const auto r = static_cast<std::size_t> (i);
                const float want = audible * std::clamp (std::sqrt (byRung[r] / plotArea / fair), 0.0f, 1.0f);
                float& e = rungEase[s][static_cast<std::size_t> (std::clamp (w.rungs[r].band, 0, gssvis::Scene::maxRungs - 1))];
                e += (want - e) * std::min (1.0f, dt / (want > e ? 0.05f : 0.3f));
                w.rungs[r].level = e;
            }
        }
        w.moteScale = 1.0f / std::max (1.0f, cover / 0.3f);
        for (auto& beam : w.beams)
            beam.glow = beam.level <= 0.15f && beam.frozen ? 1.0f : 0.05f + 0.95f * sound[s];  // (the resting line as it was)
        shownLight[s].store (sound[s], std::memory_order_relaxed);
        shownCoverage[s].store (cover, std::memory_order_relaxed);
    }
}

// A window's light: the playheads as beams (a layer's each, Classic's curtain, where a note would
// start as a faint line), the particles' footprints, the attacks' flashes.
void LiveLight::fillWindow (gssvis::Scene::Window& w, int slot, const GssAudioProcessor::Playheads& h, double resting, float snap, double now)
{
    w.beams.clear();
    w.footprints.clear();
    if (w.thin || w.overview == nullptr || ! (w.overview->seconds > 0.0))
        return;
    const auto& o = *w.overview;
    const float pw = w.plot.getWidth(), ph = w.plot.getHeight();
    // The tracks: the plot is the shared timeline; a playhead's timeline time to its x (Global
    // sync wraps it round the timeline), Classic's bands from A's seconds onto it.
    const double seconds = w.timeline > 0.0 ? w.timeline : o.seconds;
    const auto xOf = [&] (double t) { return static_cast<float> (std::fmod (std::fmod (t, seconds) + seconds, seconds) / seconds) * pw; };
    const auto yOf = [&] (float note) { return ph * (1.0f - gssvis::noteToY (note)); };
    const auto halfWidth = [&] (double spray) { return std::max (3.0f, static_cast<float> (spray / seconds) * pw * 0.5f); };
    // (no beam where no clip of this track is: nothing of it sounds there)
    const auto inClip = [&] (float x) {
        if (w.numPieces == 0)
            return true;  // (no samples listed: the whole plot, as before the tracks)
        for (int i = 0; i < w.numPieces && i < gssvis::Scene::maxPieces; ++i)
        {
            const auto& clip = w.pieces[static_cast<std::size_t> (i)].clip;
            if (clip.isEmpty() || (x >= clip.getX() - w.plot.getX() - 1.0f && x <= clip.getRight() - w.plot.getX() + 1.0f))
                return true;
        }
        return false;
    };
    const auto& particlesHere = kept[static_cast<std::size_t> (slot)];
    // The attacks' flashes: a layer's, or (-1) every layer's.
    std::array<float, GssAudioProcessor::Playheads::maxLayers> flash {};
    float flashAll = 0.0f;
    for (const auto& p : particlesHere)
        if (p.kind == gss::Particle::Kind::attack)
        {
            const auto f = static_cast<float> (std::exp (-(now - p.stamp) / 0.12));
            if (p.layer < 0)
                flashAll = std::max (flashAll, f);
            else if (p.layer < GssAudioProcessor::Playheads::maxLayers)
                flash[static_cast<std::size_t> (p.layer)] = std::max (flash[static_cast<std::size_t> (p.layer)], f);
        }
    if (slot == 0)
    {
        float most = flashAll;
        for (float f : flash)
            most = std::max (most, f);
        shownFlash.store (most, std::memory_order_relaxed);
    }
    if (h.layers > 0 && h.bands > 0)
    {
        // Classic: the curtain, a stretch per band between its neighbours' middles.
        const auto noteAt = [] (float x) {
            return 69.0f + 12.0f * std::log2 (gss::curveLowHz * std::pow (gss::curveHighHz / gss::curveLowHz, x) / 440.0f);
        };
        for (int b = 0; b < h.bands; ++b)
        {
            const float note = noteAt (h.bandX[b]);
            const float below = b > 0 ? noteAt (0.5f * (h.bandX[b - 1] + h.bandX[b])) : gssvis::noteBottom - 12.0f;
            const float above = b + 1 < h.bands ? noteAt (0.5f * (h.bandX[b] + h.bandX[b + 1])) : gssvis::noteTop + 12.0f;
            gssvis::Scene::Beam beam;
            beam.x = xOf (h.bandAt[b]);  // (on the timeline: Instrument::displayBands)
            if (! inClip (beam.x))
                continue;
            beam.halfWidth = halfWidth (h.bandSpray[b]);
            beam.top = yOf (above);
            beam.bottom = yOf (below);
            beam.light = std::clamp (gssvis::noteToY (note), 0.0f, 1.0f);
            beam.level = h.level * (1.0f + 0.9f * flashAll);
            beam.fullHeight = false;
            w.beams.push_back (beam);
        }
    }
    else if (h.layers > 0)
        for (int k = 0; k < std::min (h.layers, o.layers); ++k)
        {
            gssvis::Scene::Beam beam;
            beam.x = xOf (h.at[k]);
            if (! inClip (beam.x))
                continue;
            beam.halfWidth = halfWidth (h.spray[k]);
            const bool ranged = static_cast<std::size_t> (k) < o.layerLowNote.size() && o.layerLowNote.size() == o.layerHighNote.size();
            beam.top = yOf (ranged ? o.layerHighNote[static_cast<std::size_t> (k)] : gssvis::noteTop);
            beam.bottom = yOf (ranged ? o.layerLowNote[static_cast<std::size_t> (k)] : gssvis::noteBottom);
            beam.light = gssvis::layerLight (k, o.layers);
            // (a silent layer's, muted or another soloed, barely there; the hovered rail's layer lit, the others dimmed)
            beam.level = h.level * (h.gain[k] > 0.0f ? 1.0f : 0.08f) * (1.0f + 0.9f * std::max (flash[static_cast<std::size_t> (k)], flashAll));
            if (w.highlight >= 0)
                beam.level *= w.highlight == k ? 1.6f : 0.3f;
            beam.frozen = h.frozen[k];
            w.beams.push_back (beam);
        }
    // (No note: no beam. The faint line where a note would start went, 2026-11-07, the user's:
    // once the sound is over the light is too. Hovering shows the cursor.)
    juce::ignoreUnused (resting);
    // Beams on the same place light it once (no layer offsets: all on the main playhead), each
    // sharing the light with those over it.
    for (auto& beam : w.beams)
    {
        int together = 0;
        for (const auto& other : w.beams)
            together += std::abs (other.x - beam.x) < 0.5f * (other.halfWidth + beam.halfWidth) && other.top < beam.bottom && beam.top < other.bottom ? 1 : 0;
        beam.level /= static_cast<float> (std::max (1, together));
    }
    const float perLayers = 3.0f / static_cast<float> (std::max (3, o.layers));  // (the approved sample had three)
    for (auto p = particlesHere.rbegin(); p != particlesHere.rend() && w.footprints.size() < mostFootprints; ++p)
    {
        gssvis::Footprint f;
        // (its sample's seconds through its clip onto the timeline; none outside the clip)
        gssvis::Scene::Piece first;  // (no samples listed: the window's own over the whole plot)
        first.overview = w.overview;
        const auto* piece = w.numPieces == 0 && p->slot < 2 ? &first : w.pieceOf (static_cast<int> (p->slot));
        if (piece == nullptr || piece->overview == nullptr)
            continue;
        const float perSecond = static_cast<float> (pw / seconds / std::max (1.0e-6, piece->rate));
        const float x0 = static_cast<float> (-piece->origin / std::max (1.0e-6, piece->rate) / seconds * pw);
        const float clipX0 = piece->clip.isEmpty() ? -1.0e9f : piece->clip.getX() - w.plot.getX() - 2.0f;
        const float clipX1 = piece->clip.isEmpty() ? 1.0e9f : piece->clip.getRight() - w.plot.getX() + 2.0f;
        if (gssvis::footprintOf (*p, now, *piece->overview, pw, ph, snap, f, x0, perSecond, clipX0, clipX1))
        {
            f.level *= perLayers;
            if (w.highlight >= 0)
                f.level *= f.layer == w.highlight ? 1.6f : 0.25f;
            w.footprints.push_back (f);
        }
    }
}
