#include "plugin/TrackStrip.h"

#include "plugin/SpaceWidgets.h"
#include "plugin/VisualModel.h"

#include "core/engine/Curves.h"

#include <algorithm>
#include <cmath>

namespace gssui
{

TrackStrip::TrackStrip (int trackIndex) : index (trackIndex)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);  // (a click anywhere on it does something)
}

juce::Rectangle<float> TrackStrip::lane() const
{
    return getLocalBounds().toFloat().reduced (inset, 3.0f);
}

float TrackStrip::xOfTimeline (double seconds) const
{
    const auto l = lane();
    const double length = shown.timeline > 0.0 ? shown.timeline : 1.0;
    return l.getX() + l.getWidth() * static_cast<float> (std::clamp (seconds / length, 0.0, 1.0));
}

juce::Rectangle<float> TrackStrip::clipArea (int piece) const
{
    if (piece < 0 || piece >= gss::maxPieces || ! (shown.timeline > 0.0))
        return {};
    const auto& tp = shown.pieces[static_cast<std::size_t> (piece)];
    if (! tp.has)
        return {};
    const auto l = lane();
    const float x0 = xOfTimeline (tp.place.start), x1 = xOfTimeline (tp.place.end);
    return { x0, l.getY(), std::max (1.0f, x1 - x0), l.getHeight() };
}

juce::Rectangle<float> TrackStrip::removeArea (int piece) const
{
    const auto clip = clipArea (piece);
    if (clip.getWidth() < 60.0f)
        return {};
    return { clip.getRight() - 20.0f, clip.getY() + 2.0f, 14.0f, 14.0f };
}

// A clip's parts under the mouse: its x (off the track), its edges (stretch, trim), its body
// (move). The later clip first where two overlap (it is drawn over the other).
ClipGrab TrackStrip::partAt (juce::Point<float> p, int& piece) const
{
    piece = -1;
    for (int q = gss::maxPieces - 1; q >= 0; --q)
    {
        const auto clip = clipArea (q);
        if (clip.isEmpty() || p.y < clip.getY() - 3.0f || p.y > clip.getBottom() + 3.0f)
            continue;
        piece = q;
        if (onRemoveClip && removeArea (q).expanded (2.0f).contains (p))
            return ClipGrab::remove;
        if (std::abs (p.x - clip.getX()) <= 5.0f)
            return ClipGrab::left;
        if (std::abs (p.x - clip.getRight()) <= 5.0f)
            return ClipGrab::right;
        if (p.x > clip.getX() && p.x < clip.getRight())
            return ClipGrab::move;
    }
    piece = -1;
    return ClipGrab::none;
}

void TrackStrip::setTrack (const Track& next)
{
    bool moved = next.timeline != shown.timeline;
    for (std::size_t q = 0; q < next.pieces.size() && ! moved; ++q)
    {
        const auto &a = next.pieces[q], &b = shown.pieces[q];
        moved = a.has != b.has || a.place.start != b.place.start || a.place.end != b.place.end || a.place.rate != b.place.rate
             || a.place.origin != b.place.origin || a.seconds != b.seconds || a.name != b.name || a.overview != b.overview;
    }
    shown = next;
    rows = 0;
    for (const auto& piece : shown.pieces)
        if (piece.has && piece.overview != nullptr)
            rows = std::max ({ rows, 1, piece.overview->layers });  // (a sample said to have no layers: one row, the whole sound's)
    if (moved)
    {
        drawn = {};
        repaint();
    }
}

// The rows: the strip's height but 5 px at its top and bottom, a layer each, the first at the top.
juce::Rectangle<float> TrackStrip::rowArea (int row) const
{
    const auto l = lane();
    const float height = std::max (1.0f, static_cast<float> (getHeight()) - 10.0f) / static_cast<float> (std::max (1, rows));
    return { l.getX(), 5.0f + height * static_cast<float> (row), l.getWidth(), height };
}

void TrackStrip::setSounding (const GssAudioProcessor::Playheads& latest)
{
    heads = latest;
}

// A particle as this strip shows it: of a sample on this track, heard, not over yet, read inside
// its clip (its sample's seconds through the clip onto the timeline).
bool TrackStrip::grainOf (const gss::Particle& p, double now, Grain& out) const
{
    using Kind = gss::Particle::Kind;
    const int piece = static_cast<int> (p.slot) / 2;
    if (static_cast<int> (p.slot) % 2 != index || piece >= gss::maxPieces || ! (p.gain > 0.0f))
        return false;
    const auto& tp = shown.pieces[static_cast<std::size_t> (piece)];
    if (! tp.has || tp.overview == nullptr || ! (tp.place.rate > 0.0) || p.layer >= std::max (1, tp.overview->layers))
        return false;
    const bool attack = p.kind == Kind::attack;
    out.length = std::max (0.01f, p.lengthSec);
    out.life = attack ? 0.4f : std::max (0.08f, p.lengthSec);  // (an attack told later than its flash takes to go is not told)
    const double age = now - p.stamp;
    if (! (age <= static_cast<double> (out.life)) || ! std::isfinite (p.sourceSec) || ! std::isfinite (p.spanSec) || ! std::isfinite (out.life))
        return false;
    const double from = (static_cast<double> (p.sourceSec) - tp.place.origin) / tp.place.rate, span = std::max (0.0, static_cast<double> (p.spanSec)) / tp.place.rate;
    const double middle = from + 0.5 * span;
    if (middle < tp.place.start - 0.02 || middle > tp.place.end + 0.02)
        return false;
    out.kind = p.kind;
    out.backwards = p.backwards;
    out.layer = p.layer;
    out.from = static_cast<float> (from);
    out.span = static_cast<float> (span);
    out.gain = std::clamp (p.gain, 0.0f, 1.0f);
    out.stamp = p.stamp;
    const int layers = std::max (1, rows);
    if (p.layer >= 0)
    {
        out.place = (static_cast<float> (p.layer) + 0.5f) / static_cast<float> (layers);
        out.tone = gssvis::layerLight (p.layer, layers);
    }
    else
    {
        // (no layer: Classic's band by its frequency, the low ones at the bottom; the whole sound's, the middle)
        const float u = p.hiHz > p.loHz && p.loHz > 0.0f
                            ? std::clamp (std::log (std::sqrt (p.loHz * p.hiHz) / gss::curveLowHz) / std::log (gss::curveHighHz / gss::curveLowHz), 0.0f, 1.0f)
                            : 0.5f;
        out.place = 0.04f + 0.92f * (1.0f - u);
        out.tone = u;
    }
    return true;
}

void TrackStrip::sweep (double now)
{
    const auto at = static_cast<std::int64_t> (std::floor (now / dueStep));
    if (! sweeping || at < swept || at - swept >= dueSlots)
    {
        // (the first time, or the time went back or leapt: nothing counted is still lit)
        due.fill (0);
        wouldShow = 0;
        sweeping = true;
        swept = at;
        return;
    }
    for (std::int64_t b = swept + 1; b <= at; ++b)
    {
        int& ending = due[static_cast<std::size_t> (((b % dueSlots) + dueSlots) % dueSlots)];
        wouldShow -= ending;
        ending = 0;
    }
    wouldShow = std::max (0, wouldShow);
    swept = at;
}

// Those started since the last time. All of this strip's while few enough are lit; else a fair
// sample: of these, as many as their share of `aimed` among all that would be lit now (whole ones;
// what is left over is owed to the next time), picked evenly among them, each in the place of one
// shown picked by chance once `aimed` are (so what is shown is a sample of what sounds now, from
// the first tick of a dense note on). The attacks all, while there is room.
void TrackStrip::addGrains (const gss::Particle* particles, int count, double now)
{
    using Kind = gss::Particle::Kind;
    if (particles == nullptr || count <= 0 || rows <= 0 || ! (shown.timeline > 0.0) || ! isVisible())
        return;
    sweep (now);
    const auto chance = [this] {
        dice = dice * 1664525u + 1013904223u;
        return static_cast<double> (dice >> 8) * (1.0 / 16777216.0);
    };
    Grain g;
    int coming = 0;
    for (int i = 0; i < count; ++i)
        if (particles[i].kind != Kind::attack && grainOf (particles[i], now, g))
        {
            ++coming;
            // (counted until the twentieth of a second it ends in is over)
            const auto ends = std::clamp (static_cast<std::int64_t> (std::floor ((g.stamp + static_cast<double> (g.life)) / dueStep)), swept + 1, swept + dueSlots - 1);
            ++due[static_cast<std::size_t> (((ends % dueSlots) + dueSlots) % dueSlots)];
            ++wouldShow;
        }
    int taking = coming;
    if (wouldShow > aimed)
    {
        const double share = static_cast<double> (aimed) * coming / static_cast<double> (wouldShow) + owed;
        taking = std::min (coming, static_cast<int> (share));
        owed = share - static_cast<double> (static_cast<int> (share));
    }
    else
        owed = 0.0;
    int lit = static_cast<int> (grains.size());
    int seen = 0, taken = 0;
    for (int i = 0; i < count; ++i)
    {
        if (! grainOf (particles[i], now, g))
            continue;
        g.jitter = static_cast<float> (chance());
        if (g.kind == Kind::attack)
        {
            // (no grain of its own: its layer's playhead flashes, from when its latest was told. One
            // time a layer, however many attacks come and wherever they read: none is left out.)
            double& latest = lastAttack[static_cast<std::size_t> (g.layer >= 0 && g.layer < GssAudioProcessor::Playheads::maxLayers ? 1 + g.layer : 0)];
            latest = std::max (latest, g.stamp);
            continue;
        }
        // (evenly: each with the chance that the ones still to come leave it)
        const bool take = chance() * static_cast<double> (coming - seen) < static_cast<double> (taking - taken);
        ++seen;
        if (! take)
            continue;
        ++taken;
        if (lit < aimed && static_cast<int> (grains.size()) < maxGrains)
        {
            grains.push_back (g);
            ++lit;
        }
        else if (! grains.empty())
            grains[static_cast<std::size_t> (chance() * static_cast<double> (grains.size())) % grains.size()] = g;  // (in the place of one shown, picked by chance)
    }
}

bool TrackStrip::advance (double now)
{
    const auto dt = static_cast<float> (std::clamp (now - clock, 0.0, 0.1));
    clock = now;
    sweep (now);
    const auto before = grains.size();
    grains.erase (std::remove_if (grains.begin(), grains.end(), [now] (const Grain& g) { return ! (now - g.stamp <= static_cast<double> (g.life)); }), grains.end());
    const bool sounding = isVisible() && rows > 0 && (heads.layers > 0 || ! grains.empty());
    // The waveform's dimming: in about a sixth of a second, back as slowly.
    const float target = sounding ? 1.0f : 0.0f, was = dim;
    dim += (target - dim) * std::min (1.0f, dt * 6.0f);
    if (std::abs (target - dim) < 0.004f)
        dim = target;
    const bool moving = sounding || before != grains.size() || dim != was;
    if (moving && ! gpuMode)  // (the GPU's: it draws what moves at each frame of its own)
        repaint();
    return moving;
}

TrackStrip::GrainShown TrackStrip::shownAt (const Grain& g, double now) const
{
    using Kind = gss::Particle::Kind;
    GrainShown s;
    s.kind = g.kind;
    s.layer = g.layer;
    const double age = now - g.stamp;
    const float top = 5.0f, height = std::max (1.0f, static_cast<float> (getHeight()) - 10.0f);
    // Where it reads now: through what it reads while it sounds (back, if it reads backwards).
    const auto read = static_cast<float> (std::clamp (age / std::max (1.0e-3, static_cast<double> (g.length)), 0.0, 1.0));
    const float rowHeight = height / static_cast<float> (std::max (1, rows));
    s.at = { xOfTimeline (g.from + (g.backwards ? 1.0f - read : read) * g.span), top + g.place * height + (g.jitter - 0.5f) * std::min (3.0f, 0.5f * rowHeight) };
    s.level = gssvis::stripGrainLevel (age, g.life, g.gain);
    // (a tile's dash as long as what it reads, 5 px at least and 22 at most: tiles read long
    // stretches, and many at once: whole, they are one bar)
    s.halfWidth = g.kind == Kind::tile ? 0.5f * std::clamp (xOfTimeline (g.span) - xOfTimeline (0.0), 5.0f, 22.0f) : beadRadius();
    return s;
}

TrackStrip::GrainShown TrackStrip::grainShown (int i, double now) const
{
    return i >= 0 && i < static_cast<int> (grains.size()) ? shownAt (grains[static_cast<std::size_t> (i)], now) : GrainShown {};
}

// The playheads shown: each layer's in its row (Classic: each band's, by its frequency), where a
// clip of this track is.
void TrackStrip::forTicks (const std::function<void (const TickShown&)>& each) const
{
    if (rows <= 0 || ! (shown.timeline > 0.0) || heads.layers <= 0)
        return;
    const float top = 5.0f, height = std::max (1.0f, static_cast<float> (getHeight()) - 10.0f);
    const auto inClip = [this] (double t) {
        for (const auto& piece : shown.pieces)
            if (piece.has && t >= piece.place.start - 0.01 && t <= piece.place.end + 0.01)
                return true;
        return false;
    };
    const auto tell = [&] (double at, double spray, float y, float rowHeight, float tone, bool heard, int layer) {
        if (at >= 0.0 && at <= shown.timeline && inClip (at))
            each ({ at, std::max (0.0, spray), y, rowHeight, tone, heard, layer });
    };
    if (heads.bands > 0)
    {
        const float rowHeight = height / static_cast<float> (heads.bands);
        for (int b = 0; b < heads.bands; ++b)
        {
            const float u = std::clamp (heads.bandX[b], 0.0f, 1.0f);
            tell (heads.bandAt[b], heads.bandSpray[b], top + (0.04f + 0.92f * (1.0f - u)) * height, rowHeight, u, true, -1);
        }
        return;
    }
    const float rowHeight = height / static_cast<float> (rows);
    for (int k = 0; k < std::min (heads.layers, rows); ++k)
        tell (heads.at[k], heads.spray[k], top + rowHeight * (static_cast<float> (k) + 0.5f), rowHeight, gssvis::layerLight (k, rows), heads.gain[k] > 0.0f, k);
}

// (a layer's own and those of no layer; a playhead of no layer, a band of Classic's: any attack's)
double TrackStrip::attackAt (int layer) const noexcept
{
    if (layer >= 0 && layer < GssAudioProcessor::Playheads::maxLayers)
        return std::max (lastAttack[0], lastAttack[static_cast<std::size_t> (1 + layer)]);
    return *std::max_element (lastAttack.begin(), lastAttack.end());
}

float TrackStrip::flareOf (int layer, double now) const noexcept
{
    return gssvis::attackFlash (now, attackAt (layer));
}

void TrackStrip::setGpu (bool on)
{
    if (on == gpuMode)
        return;
    gpuMode = on;
    drawn = {};
    repaint();
}

namespace
{
gssvis::Rgb rgbOf (juce::Colour c)
{
    return { c.getFloatRed(), c.getFloatGreen(), c.getFloatBlue() };
}

// A soft light's shape (1 in the middle, about a third at 0.45 of the way out, nothing at the
// edge: the renderer's mote), as a picture to be laid in any colour.
const juce::Image& softLight()
{
    static const juce::Image made = [] {
        constexpr int size = 48;
        juce::Image image (juce::Image::SingleChannel, size, size, true, juce::SoftwareImageType());
        juce::Image::BitmapData data (image, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                const float dx = (static_cast<float> (x) + 0.5f) / (0.5f * size) - 1.0f, dy = (static_cast<float> (y) + 0.5f) / (0.5f * size) - 1.0f;
                const float r = std::sqrt (dx * dx + dy * dy);
                const float v = r < 0.45f ? 1.0f + (0.32f - 1.0f) * r / 0.45f : 0.32f * std::clamp (1.0f - (r - 0.45f) / 0.55f, 0.0f, 1.0f);
                *data.getPixelPointer (x, y) = static_cast<juce::uint8> (juce::roundToInt (255.0f * v));
            }
        return image;
    }();
    return made;
}
} // namespace

// What the renderer draws of it: its well, each clip's waveform where the software view draws it,
// the playheads and the grains as they are now (the renderer moves each grain on from its start).
void TrackStrip::exportLight (gssvis::StripLight& out) const
{
    using Kind = gss::Particle::Kind;
    out = {};
    if (! isVisible() || getWidth() <= 0 || getHeight() <= 0)
        return;
    const auto origin = getPosition().toFloat();
    out.area = getBounds().toFloat();
    out.alpha = getAlpha();
    out.tint = rgbOf (index == 1 ? colours::trackB : colours::trackA);
    out.wellHi = rgbOf (colours::wellHi);
    out.wellLo = rgbOf (colours::wellLo);
    out.shade = rgbOf (colours::shade);
    out.dim = dim;
    for (int q = 0; q < gss::maxPieces; ++q)
    {
        const auto clip = clipArea (q);
        const auto& tp = shown.pieces[static_cast<std::size_t> (q)];
        if (clip.isEmpty() || tp.overview == nullptr || ! (tp.overview->seconds > 0.0) || tp.overview->waveMax.empty() || tp.overview->waveMin.empty())
            continue;
        const float labelHeight = clip.getHeight() >= 30.0f ? 14.0f : 0.0f;
        const float mid = clip.getY() + labelHeight + (clip.getHeight() - labelHeight) * 0.5f, half = (clip.getHeight() - labelHeight) * 0.46f;
        auto& wave = out.waves[static_cast<std::size_t> (out.numWaves++)];
        wave.overview = tp.overview;
        wave.area = juce::Rectangle<float> (clip.getX(), mid - half, clip.getWidth(), 2.0f * half) + origin;
        wave.from = static_cast<float> ((tp.place.origin + tp.place.rate * tp.place.start) / tp.overview->seconds);
        wave.to = static_cast<float> ((tp.place.origin + tp.place.rate * tp.place.end) / tp.overview->seconds);
    }
    if (rows <= 0 || ! (shown.timeline > 0.0))
        return;
    const float fade = 0.35f + 0.65f * std::clamp (heads.level, 0.0f, 1.0f);
    forTicks ([&] (const TickShown& t) {
        gssvis::StripLight::Tick tick;
        tick.x = origin.x + xOfTimeline (t.at);
        tick.y = origin.y + t.y;
        tick.halfHeight = std::max (2.4f, 0.5f * t.rowHeight);
        tick.halfSpray = std::max (6.0f, xOfTimeline (t.spray) - xOfTimeline (0.0));
        tick.light = t.tone;
        tick.level = fade * (t.heard ? 1.0f : 0.25f);
        tick.attackAt = attackAt (t.layer);
        out.ticks.push_back (tick);
    });
    const float top = 5.0f, height = std::max (1.0f, static_cast<float> (getHeight()) - 10.0f);
    const float rowHeight = height / static_cast<float> (std::max (1, rows)), r = beadRadius();
    for (const Grain& q : grains)
    {
        gssvis::StripLight::Grain g;
        const float x0 = xOfTimeline (q.from), x1 = xOfTimeline (q.from + q.span);
        g.x = origin.x + (q.backwards ? x1 : x0);
        g.dx = q.backwards ? x0 - x1 : x1 - x0;
        g.y = origin.y + top + q.place * height + (q.jitter - 0.5f) * std::min (3.0f, 0.5f * rowHeight);
        g.tile = q.kind == Kind::tile;
        g.halfWidth = g.tile ? 0.5f * std::clamp (xOfTimeline (q.span) - xOfTimeline (0.0), 5.0f, 22.0f) : r;
        g.halfHeight = g.tile ? 0.65f : r;
        g.light = q.tone;
        g.gain = q.gain;
        g.length = q.length;
        g.life = q.life;
        g.stamp = q.stamp;
        out.grains.push_back (g);
    }
}

// Over the waveform, on the software view: the layers' playheads (Classic: the bands'), then what
// sounds (docs/art/strip_polish.html, as far as shapes laid over each other go: the lights do not
// add up and do not bloom, and none falls on the waveform; those are the GPU's).
void TrackStrip::paintSounding (juce::Graphics& g) const
{
    using Kind = gss::Particle::Kind;
    if (rows <= 0 || ! (shown.timeline > 0.0) || (heads.layers <= 0 && grains.empty()))
        return;
    const auto l = lane();
    const bool light = theme().isLight;
    const float fade = 0.35f + 0.65f * std::clamp (heads.level, 0.0f, 1.0f);
    const auto& soft = softLight();
    const auto laid = [&] (juce::Rectangle<float> where, juce::Colour colour, float alpha) {
        g.setColour (colour.withAlpha (std::clamp (alpha, 0.0f, 1.0f)));
        g.drawImage (soft, where, juce::RectanglePlacement::stretchToFit, true);
    };
    // A playhead in its row: its spray a soft light fading to both sides, itself a fine line fading
    // at its ends (fainter as the note fades, and where its layer is silent); at an attack brighter
    // and taller for a moment.
    forTicks ([&] (const TickShown& t) {
        const juce::Colour colour = colours::layer (juce::roundToInt (t.tone * 255.0f), 256);
        const float x = xOfTimeline (t.at), flare = flareOf (t.layer, clock), level = fade * (t.heard ? 1.0f : 0.25f);
        if (t.spray > 0.0)
        {
            const float half = std::max (6.0f, xOfTimeline (t.spray) - xOfTimeline (0.0)), band = std::max (1.5f, t.rowHeight - 1.6f);
            const float x0 = std::max (l.getX(), x - half), x1 = std::min (l.getRight(), x + half);
            juce::ColourGradient across (colour.withAlpha (0.0f), x - half, 0.0f, colour.withAlpha (0.0f), x + half, 0.0f, false);
            across.addColour (0.5, colour.withAlpha ((light ? 0.18f : 0.21f) * (t.heard ? 1.0f : 0.3f) * (1.0f + 0.6f * flare)));
            g.setGradientFill (across);
            g.fillRect (x0, t.y - 0.5f * band, std::max (0.0f, x1 - x0), band);
        }
        const float half = std::max (2.4f, 0.5f * t.rowHeight) * (1.0f + 1.1f * flare);
        laid ({ x - 4.5f - 2.0f * flare, t.y - half - 2.0f, 9.0f + 4.0f * flare, 2.0f * half + 4.0f }, colour, 0.47f * level * (0.7f + 0.6f * flare));
        const juce::Colour core = light ? colour : colour.interpolatedWith (juce::Colours::white, std::min (1.0f, 0.25f + 0.6f * flare));
        juce::ColourGradient along (core.withAlpha (0.0f), 0.0f, t.y - half, core.withAlpha (0.0f), 0.0f, t.y + half, false);
        along.addColour (0.28, core.withAlpha (0.98f * level));
        along.addColour (0.72, core.withAlpha (0.98f * level));
        g.setGradientFill (along);
        g.fillRect (x - 0.65f, std::max (2.0f, t.y - half), 1.3f, std::min (static_cast<float> (getHeight()) - 2.0f, t.y + half) - std::max (2.0f, t.y - half));
    });
    // A grain: the dot it reads at, a soft light round it; a tile a short dash with round ends.
    const float pad = getHeight() < 50 ? 2.8f : 3.9f;
    for (const Grain& q : grains)
    {
        const auto s = shownAt (q, clock);
        if (! (s.level > 0.004f))
            continue;
        const juce::Colour colour = colours::layer (juce::roundToInt (q.tone * 255.0f), 256);
        const juce::Colour core = light ? colour.interpolatedWith (colours::core, 0.5f) : colour.interpolatedWith (juce::Colours::white, 0.7f);
        const float halfHeight = q.kind == Kind::tile ? 0.65f : s.halfWidth;
        // (its soft light in two steps, the outer the fainter: a picture stretched over each of a
        // hundred and more took 3.7 ms a strip, these 0.3)
        const float glow = (light ? 0.41f : 0.5f) * s.level;
        g.setColour (colour.withAlpha (0.2f * glow));
        g.fillEllipse (s.at.x - s.halfWidth - pad, s.at.y - halfHeight - pad, 2.0f * (s.halfWidth + pad), 2.0f * (halfHeight + pad));
        g.setColour (colour.withAlpha (0.36f * glow));
        g.fillEllipse (s.at.x - s.halfWidth - 0.5f * pad, s.at.y - halfHeight - 0.5f * pad, 2.0f * s.halfWidth + pad, 2.0f * halfHeight + pad);
        g.setColour (core.withAlpha (0.95f * s.level));
        if (q.kind == Kind::tile)
        {
            const float x0 = std::max (l.getX(), s.at.x - s.halfWidth), x1 = std::min (l.getRight(), s.at.x + s.halfWidth);
            g.fillRoundedRectangle (x0, s.at.y - 0.65f, std::max (0.0f, x1 - x0), 1.3f, 0.65f);
        }
        else
            g.fillEllipse (s.at.x - s.halfWidth, s.at.y - s.halfWidth, 2.0f * s.halfWidth, 2.0f * s.halfWidth);
    }
}

void TrackStrip::setHits (bool onHits, double positionSec)
{
    positionSec = std::isfinite (positionSec) ? positionSec : 0.0;
    if (onHits == hitsOn && (! onHits || std::abs (positionSec - hitPosition) < 1.0e-4))
        return;
    double fromBefore = -1.0, toBefore = -1.0;
    pickedHit (fromBefore, toBefore);
    const bool wasOn = hitsOn;
    hitsOn = onHits;
    hitPosition = positionSec;
    double from = -1.0, to = -1.0;
    pickedHit (from, to);
    if (onHits != wasOn || from != fromBefore || to != toBefore)
        repaint();
}

void TrackStrip::pickedHit (double& from, double& to) const
{
    from = to = -1.0;
    if (! hitsOn || ! (shown.timeline > 0.0))
        return;
    // (the engine's rule, Instrument::hitAtOrBefore: a start 5 ms before a hit is that hit's)
    constexpr double slack = 0.005;
    double best = -1.0, first = -1.0;
    std::vector<double> all;
    for (const auto& tp : shown.pieces)
    {
        if (! tp.has || tp.overview == nullptr || ! (tp.place.rate > 0.0))
            continue;
        for (const float h : tp.overview->hits)
        {
            const double at = (static_cast<double> (h) - tp.place.origin) / tp.place.rate;
            if (at < tp.place.start || at > tp.place.end)
                continue;
            all.push_back (at);
            first = first < 0.0 ? at : std::min (first, at);
            if (at <= hitPosition + slack)
                best = std::max (best, at);
        }
    }
    from = best >= 0.0 ? best : first;
    if (from < 0.0)
        return;
    to = shown.timeline;
    for (const double at : all)
        if (at > from + slack)
            to = std::min (to, at);
    // (its clip's end, if it comes first)
    for (const auto& tp : shown.pieces)
        if (tp.has && from >= tp.place.start && from <= tp.place.end)
            to = std::min (to, tp.place.end);
}

void TrackStrip::paintHits (juce::Graphics& g) const
{
    if (! hitsOn || ! (shown.timeline > 0.0))
        return;
    const juce::Colour tint = index == 1 ? colours::trackB : colours::trackA;
    double from = -1.0, to = -1.0;
    pickedHit (from, to);
    for (int q = 0; q < gss::maxPieces; ++q)
    {
        const auto clip = clipArea (q);
        const auto& tp = shown.pieces[static_cast<std::size_t> (q)];
        if (clip.isEmpty() || tp.overview == nullptr || ! (tp.place.rate > 0.0))
            continue;
        // The one Position picks: lit faintly to the next hit, its beginning a full line.
        if (from >= tp.place.start && from <= tp.place.end)
        {
            const float x0 = xOfTimeline (from), x1 = std::max (x0 + 1.0f, xOfTimeline (to));
            g.setColour (tint.withAlpha (0.14f));
            g.fillRect (juce::Rectangle<float> (x0, clip.getY() + 1.0f, x1 - x0, clip.getHeight() - 2.0f));
            g.setColour (tint.withAlpha (0.95f));
            g.fillRect (x0 - 0.5f, clip.getY() + 1.0f, 1.5f, clip.getHeight() - 2.0f);
        }
        // Every hit: a short mark at the foot of the clip.
        const float foot = std::max (3.0f, clip.getHeight() * 0.22f);
        g.setColour (tint.withAlpha (0.6f));
        for (const float h : tp.overview->hits)
        {
            const double at = (static_cast<double> (h) - tp.place.origin) / tp.place.rate;
            if (at < tp.place.start || at > tp.place.end || at == from)
                continue;
            g.fillRect (xOfTimeline (at) - 0.5f, clip.getBottom() - 1.0f - foot, 1.0f, foot);
        }
    }
}

void TrackStrip::setPlayhead (double seconds)
{
    if (seconds == playhead || (seconds < 0.0 && playhead < 0.0))
        return;
    const auto around = [this] (double at) {
        if (at >= 0.0 && shown.timeline > 0.0)
            repaint (juce::Rectangle<float> (xOfTimeline (at) - 2.0f, 0.0f, 4.0f, static_cast<float> (getHeight())).getSmallestIntegerContainer());
    };
    around (playhead);
    playhead = seconds;
    around (playhead);
}

void TrackStrip::setChosen (bool isChosen)
{
    if (isChosen == picked)
        return;
    picked = isChosen;
    repaint();
}

void TrackStrip::setHint (const juce::String& emptyHint)
{
    if (emptyHint == hint)
        return;
    hint = emptyHint;
    drawn = {};
    repaint();
}

void TrackStrip::setStatus (const juce::String& text, bool isBusy, const juce::String& wrong)
{
    if (text == status && isBusy == busy && wrong == problem)
        return;
    status = text;
    busy = isBusy;
    problem = wrong;
    drawn = {};
    repaint();
}

void TrackStrip::setDragHover (bool hovering)
{
    if (hovering == hover)
        return;
    hover = hovering;
    repaint();
}

void TrackStrip::resized()
{
    drawn = {};
}

// What changes only with the samples, their clips and the status: the well, each clip's waveform
// (the part of the sample it reads; each sample by its own loudest point, so a quiet sample's
// shape shows as well as a loud one's) and its words; without a sample, the hint. Kept as images at the
// screen's resolution, so what moves only draws itself over them: the waveforms an image of their
// own (2026-11-21: dimmer while a note sounds; the words are over the waveform, never on it).
void TrackStrip::drawStatic (float scale)
{
    const int w = std::max (1, juce::roundToInt (static_cast<float> (getWidth()) * scale)), h = std::max (1, juce::roundToInt (static_cast<float> (getHeight()) * scale));
    drawn = juce::Image (juce::Image::ARGB, w, h, true);
    waves = juce::Image (juce::Image::ARGB, w, h, true);
    drawnScale = scale;
    juce::Graphics g (drawn), gw (waves);
    g.addTransform (juce::AffineTransform::scale (scale));
    gw.addTransform (juce::AffineTransform::scale (scale));
    const auto bounds = getLocalBounds().toFloat();
    if (! gpuMode)  // (the GPU's: the renderer's well, and the waveforms from the samples themselves)
        mat::well (g, bounds, 9.0f);
    const juce::Colour tint = index == 1 ? colours::trackB : colours::trackA;
    const auto l = lane();
    bool any = false;
    for (int q = 0; q < gss::maxPieces; ++q)
    {
        const auto clip = clipArea (q);
        const auto& tp = shown.pieces[static_cast<std::size_t> (q)];
        if (clip.isEmpty() || tp.overview == nullptr)
            continue;
        any = true;
        const auto& o = *tp.overview;
        const auto& pl = tp.place;
        g.setColour (tint.withAlpha (0.07f));
        g.fillRoundedRectangle (clip.reduced (0.5f, 0.0f), 4.0f);
        const int columns = static_cast<int> (std::min (o.waveMax.size(), o.waveMin.size()));
        const float labelHeight = clip.getHeight() >= 30.0f ? 14.0f : 0.0f;  // (its words along the top, the waveform under them)
        if (columns > 0 && ! gpuMode)  // (the GPU's: drawn from the samples themselves)
        {
            const float mid = clip.getY() + labelHeight + (clip.getHeight() - labelHeight) * 0.5f, half = (clip.getHeight() - labelHeight) * 0.46f;
            const double from = pl.origin + pl.rate * pl.start, to = pl.origin + pl.rate * pl.end;
            const float x0 = clip.getX(), x1 = clip.getRight();
            const auto columnAt = [&] (float x) {
                const double u = (x - x0) / std::max (1.0f, x1 - x0);
                return static_cast<std::size_t> (std::clamp (static_cast<int> ((from + (to - from) * u) / std::max (1.0e-6, o.seconds) * columns), 0, columns - 1));
            };
            float peak = 1.0e-3f;
            for (int c = 0; c < columns; ++c)
                peak = std::max ({ peak, std::abs (o.waveMax[static_cast<std::size_t> (c)]), std::abs (o.waveMin[static_cast<std::size_t> (c)]) });
            const float gain = 1.0f / peak;
            juce::Path wave;
            for (float x = x0; x <= x1; x += 1.0f)
            {
                const float y = mid - std::clamp (o.waveMax[columnAt (x)] * gain, 0.0f, 1.0f) * half;
                if (x == x0)
                    wave.startNewSubPath (x, y);
                else
                    wave.lineTo (x, y);
            }
            for (float x = x1; x >= x0; x -= 1.0f)
                wave.lineTo (x, mid - std::clamp (o.waveMin[columnAt (x)] * gain, -1.0f, 0.0f) * half);
            wave.closeSubPath();
            gw.setColour (tint.withAlpha (0.7f));
            gw.fillPath (wave);
        }
        if (labelHeight > 0.0f)
        {
            const double length = pl.end - pl.start, from = pl.origin + pl.rate * pl.start, to = from + pl.rate * length;
            juce::String text;
            text << tp.name << juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) << juce::String (length, 2) << " s" << juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 \xc3\x97"))
                 << juce::String (pl.rate, 2);
            if (from > 0.001 || to < tp.seconds - 0.001)
                text << juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 trimmed ")) << juce::String (from, 2) << juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x93")) << juce::String (to, 2) << " s";
            g.setFont (uiFont (12.0f));
            g.setColour (colours::value);
            g.drawText (text, clip.withHeight (labelHeight + 2.0f).withTrimmedLeft (9.0f).withTrimmedRight (removeArea (q).isEmpty() ? 6.0f : 26.0f),
                        juce::Justification::centredLeft, true);
        }
    }
    if (! any)
    {
        // An empty track: what it is busy with, what went wrong, or what to do with it.
        g.setFont (uiFont (12.0f));
        g.setColour (problem.isNotEmpty() && ! busy ? juce::Colour (colours::accent) : juce::Colour (colours::faint));
        g.drawText (busy ? status : problem.isNotEmpty() ? problem : hint, l.withTrimmedLeft (6.0f).withTrimmedRight (6.0f), juce::Justification::centredLeft, true);
    }
}

void TrackStrip::paint (juce::Graphics& g)
{
    const float scale = static_cast<float> (g.getInternalContext().getPhysicalPixelScaleFactor());
    if (! drawn.isValid() || drawnScale != scale)
        drawStatic (scale);
    const auto bounds = getLocalBounds().toFloat();
    // (two pictures that stay as they are, the second drawn fainter: nothing made again while the
    // dimming changes, so the GPU view keeps both as it has them)
    g.drawImage (drawn, bounds);
    if (! gpuMode)
    {
        g.setOpacity (1.0f - waveDimmest * dim);
        g.drawImage (waves, bounds);
        g.setOpacity (1.0f);
        paintSounding (g);
    }
    paintHits (g);
    const juce::Colour tint = index == 1 ? colours::trackB : colours::trackA;
    // The clips' edges (their handles) and x; the part under the mouse lit.
    for (int q = 0; q < gss::maxPieces; ++q)
    {
        const auto clip = clipArea (q);
        if (clip.isEmpty())
            continue;
        const ClipGrab part = grabPiece == q ? grab : hoverPiece == q ? hoverPart : ClipGrab::none;
        const float handle = std::max (6.0f, clip.getHeight() - 12.0f);
        for (const ClipGrab side : { ClipGrab::left, ClipGrab::right })
        {
            const bool on = part == side;
            g.setColour (on ? colours::accent.withAlpha (0.95f) : colours::text.withAlpha (0.5f));
            g.fillRect (side == ClipGrab::left ? clip.getX() + 1.0f : clip.getRight() - 3.0f, clip.getCentreY() - handle * 0.5f, 2.0f, handle);
        }
        if (part == ClipGrab::move)
        {
            g.setColour (colours::accent.withAlpha (grab == ClipGrab::move && dragged ? 0.5f : 0.3f));
            g.drawRoundedRectangle (clip.reduced (0.5f), 4.0f, 1.0f);
        }
        if (const auto x = removeArea (q); ! x.isEmpty() && onRemoveClip && (hoverPiece == q || grabPiece == q))
        {
            g.setColour (part == ClipGrab::remove ? colours::accent.withAlpha (0.95f) : colours::dim.withAlpha (0.8f));
            const auto r = x.reduced (3.5f);
            g.drawLine (r.getX(), r.getY(), r.getRight(), r.getBottom(), 1.2f);
            g.drawLine (r.getRight(), r.getY(), r.getX(), r.getBottom(), 1.2f);
        }
    }
    if (playhead >= 0.0 && shown.timeline > 0.0)
    {
        g.setColour (colours::text.withAlpha (0.9f));
        g.fillRect (xOfTimeline (playhead) - 0.5f, 2.0f, 1.0f, bounds.getHeight() - 4.0f);
    }
    if (picked || hover)
    {
        // (chosen: its spectrum is the one below; a file over it: it would land here)
        g.setColour (tint.withAlpha (hover ? 0.9f : 0.55f));
        g.drawRoundedRectangle (bounds.reduced (0.5f), 9.0f, 1.0f);
    }
}

void TrackStrip::mouseMove (const juce::MouseEvent& e)
{
    int piece = -1;
    const ClipGrab part = onClip ? partAt (e.position, piece) : ClipGrab::none;
    setMouseCursor (part == ClipGrab::left || part == ClipGrab::right ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor);
    if (part == hoverPart && piece == hoverPiece)
        return;
    hoverPart = part;
    hoverPiece = part != ClipGrab::none ? piece : -1;
    repaint();
}

void TrackStrip::mouseExit (const juce::MouseEvent&)
{
    if (hoverPart == ClipGrab::none && hoverPiece < 0)
        return;
    hoverPart = ClipGrab::none;
    hoverPiece = -1;
    repaint();
}

void TrackStrip::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown() || e.mods.isPopupMenu())
        return;
    pressed = true;
    dragged = false;
    downX = e.position.x;
    int piece = -1;
    const ClipGrab part = onClip ? partAt (e.position, piece) : ClipGrab::none;
    if (part == ClipGrab::remove && piece >= 0)
    {
        pressed = false;
        hoverPiece = -1;
        hoverPart = ClipGrab::none;
        if (onRemoveClip)
            onRemoveClip (index + 2 * piece);
        repaint();
        return;
    }
    grab = part;
    grabPiece = part != ClipGrab::none ? piece : -1;
    trimming = e.mods.isAltDown() && (part == ClipGrab::left || part == ClipGrab::right);
    dragFrom = shown;
    const auto l = lane();
    dragAt = (e.position.x - l.getX()) * shown.timeline / std::max (1.0f, l.getWidth());
    repaint();
}

void TrackStrip::mouseDrag (const juce::MouseEvent& e)
{
    if (! pressed)
        return;
    if (! dragged && std::abs (e.position.x - downX) <= clickSlop)
        return;  // (not yet a drag: a click, if it ends here)
    dragged = true;
    if (grab != ClipGrab::none && grabPiece >= 0 && onClip)
        onClip (index + 2 * grabPiece, draggedClip (dragFrom, grabPiece, grab, trimming, shown.timeline > 0.0 ? shown.timeline : dragFrom.timeline, lane(), dragAt,
                                                    e.position.x));
}

void TrackStrip::mouseUp (const juce::MouseEvent& e)
{
    if (! pressed)
        return;
    pressed = false;
    // A press let go where it began, on a clip's body or beside the clips: a click (an edge
    // pressed and let go is nothing; nor is a double click's second press: mouseDoubleClick).
    const bool click = ! dragged && (grab == ClipGrab::move || grab == ClipGrab::none) && e.getNumberOfClicks() < 2;
    grab = ClipGrab::none;
    grabPiece = -1;
    dragged = false;
    mouseMove (e);
    repaint();
    if (click && onClick)
        onClick (index);
}

void TrackStrip::mouseDoubleClick (const juce::MouseEvent& e)
{
    int piece = -1;
    if (onClip && partAt (e.position, piece) == ClipGrab::move && piece >= 0)
    {
        // Its stretch and trim undone, where it is (the first sample of a track: back to the start
        // too, as before there were several).
        const double start = shown.pieces[static_cast<std::size_t> (piece)].place.start;
        onClip (index + 2 * piece, gss::Clip { piece == 0 ? 0.0 : start, -1.0, 0.0, -1.0, false });
        // (its first press was a click: taken back, so a double click leaves what is shown as it was)
        if (onClick)
            onClick (index);
    }
}

void TrackStrip::visibilityChanged()
{
    // Hidden while pressed (the page changed, the editor closed): the press given up.
    if (isShowing() || ! pressed)
        return;
    pressed = false;
    dragged = false;
    grab = ClipGrab::none;
    grabPiece = -1;
}

int TrackStrip::clipAt (juce::Point<float> p) const
{
    int found = -1;
    for (int q = 0; q < gss::maxPieces; ++q)
        if (clipArea (q).contains (p))
            found = q;  // (the later one where two overlap: drawn over)
    return found;
}

double TrackStrip::timeAt (float x) const
{
    const auto l = lane();
    return std::max (0.0, static_cast<double> ((x - l.getX()) / std::max (1.0f, l.getWidth())) * shown.timeline);
}

MixFader::MixFader (juce::RangedAudioParameter& mixB)
    : parameter (mixB), attachment (mixB, [this] (float v) {
          const float share = parameter.convertTo0to1 (v);
          if (share != value)
          {
              value = share;
              repaint();
          }
      })
{
    attachment.sendInitialUpdate();
}

juce::Rectangle<float> MixFader::travel() const
{
    const auto b = getLocalBounds().toFloat();
    return { b.getCentreX() - 6.0f, 24.0f, 12.0f, std::max (1.0f, b.getHeight() - 48.0f) };  // (the shares' words above and below it)
}

void MixFader::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    const auto t = travel();
    const int shareOfB = juce::roundToInt (value * 100.0f);
    g.setFont (uiFont (12.5f));
    g.setColour (colours::trackA);
    g.drawText ("A " + juce::String (100 - shareOfB), b.withHeight (16.0f), juce::Justification::centred);
    g.setColour (colours::trackB);
    g.drawText ("B " + juce::String (shareOfB), b.withTop (b.getBottom() - 16.0f), juce::Justification::centred);
    mat::well (g, t.expanded (0.0f, 5.0f), 6.0f);
    g.setColour (colours::text.withAlpha (0.18f));
    for (float y = t.getY(); y <= t.getBottom() + 0.01f; y += 3.5f)
        g.fillRect (t.getCentreX() - 0.75f, y - 0.75f, 1.5f, 1.5f);
    // Its cap: cast, the light a line across it.
    const float cy = t.getY() + t.getHeight() * value;
    const juce::Rectangle<float> cap (t.getCentreX() - 9.0f, cy - 4.5f, 18.0f, 9.0f);
    g.setColour (colours::shade.withAlpha (0.55f));
    g.fillRoundedRectangle (cap.translated (0.0f, 1.5f), 3.0f);
    g.setGradientFill (juce::ColourGradient (colours::capHi, 0.0f, cap.getY(), colours::capLo, 0.0f, cap.getBottom(), false));
    g.fillRoundedRectangle (cap, 3.0f);
    g.setColour (colours::sheen.withAlpha (held ? 0.3f : 0.17f));
    g.fillRect (cap.getX() + 2.0f, cap.getY(), cap.getWidth() - 4.0f, 1.0f);
    g.setColour (colours::accent);
    g.fillRect (cap.getX() + 4.0f, cy - 0.5f, cap.getWidth() - 8.0f, 1.0f);
}

void MixFader::putAt (float y)
{
    const auto t = travel();
    const float share = std::clamp ((y - t.getY()) / t.getHeight(), 0.0f, 1.0f);
    attachment.setValueAsPartOfGesture (parameter.convertFrom0to1 (share));
}

void MixFader::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown() || e.mods.isPopupMenu())
        return;
    held = true;
    attachment.beginGesture();
    putAt (e.position.y);
    repaint();
}

void MixFader::mouseDrag (const juce::MouseEvent& e)
{
    if (held)
        putAt (e.position.y);
}

void MixFader::mouseUp (const juce::MouseEvent&)
{
    if (! held)
        return;
    held = false;
    attachment.endGesture();
    repaint();
}

void MixFader::visibilityChanged()
{
    // Hidden while held (the page changed, the editor closed): its gesture ended, not left open.
    if (! isShowing() && held)
    {
        held = false;
        attachment.endGesture();
    }
}

void MixFader::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || e.mods.isRightButtonDown())
        return;  // (the left button's only)
    attachment.setValueAsCompleteGesture (parameter.convertFrom0to1 (parameter.getDefaultValue()));
}

} // namespace gssui
