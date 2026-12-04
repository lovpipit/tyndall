#include "plugin/SpaceView.h"

#include "plugin/Ui.h"
#include "plugin/VisualModel.h"

#include <algorithm>
#include <cmath>

// The SPACE room's objects (stage 5e, 2026-11-08; docs/art/space_objects.html, approved by the
// user): how the light reaches each (what the engine sends it: Room.h's sendsAt, Placement.h's
// well), and how it is drawn: its material faint at rest, lit as much as the light it has.

namespace gssui
{
namespace
{
constexpr float twoPi = 6.28318530718f, pi = 3.14159265359f;
// (the theme's roles, by the names the room is drawn with)
constexpr Role tungsten { &Theme::accent }, ink { &Theme::text }, smoke { &Theme::dim }, ash { &Theme::ash }, candle { &Theme::candle }, mist { &Theme::mist };
constexpr float paneHeight = 0.72f;                     // the panes' columns (the lights fall from 2.65)
constexpr float stringsLow = 0.3f, stringsHigh = 1.5f;  // the lowest and the highest string's height
constexpr float posts = 1.04f;                          // the strings' posts, just outside the room's sides (x)
constexpr int columnPoints = 40;                        // a pane's edge, top and foot

juce::Colour lightColour (float u)
{
    const auto c = gssvis::lightAt (u);
    return juce::Colour::fromFloatRGBA (c.r, c.g, c.b, 1.0f);
}

// A pane's colour: a colour temperature (the light is the only colour): the vowels with a high
// second formant cooler (i, e), a daylight, the low ones warmer (o, u); the chord warm white.
juce::Colour tintOf (gss::GlassColour c)
{
    switch (c)
    {
        case gss::GlassColour::i: return colours::glassI;
        case gss::GlassColour::e: return colours::glassE;
        case gss::GlassColour::a: return colours::glassA;
        case gss::GlassColour::o: return colours::glassO;
        case gss::GlassColour::u: return colours::glassU;
        case gss::GlassColour::chord: break;
    }
    return colours::glassPlain;
}

const char* colourName (gss::GlassColour c)
{
    static const char* names[] { "A", "E", "I", "O", "U", "chord" };
    return names[std::clamp (static_cast<int> (c), 0, 5)];
}

// Its formants (Glass.cpp's).
const char* formantsOf (gss::GlassColour c)
{
    static const char* f[] { "800 / 1150 / 2900 HZ", "400 / 1600 / 2700 HZ", "280 / 2250 / 2900 HZ", "450 / 800 / 2830 HZ", "325 / 700 / 2530 HZ", "" };
    return f[std::clamp (static_cast<int> (c), 0, 5)];
}

const char* pcName (int pc)
{
    static const char* names[] { "C", "C#", "D", "EB", "E", "F", "F#", "G", "AB", "A", "BB", "B" };
    return names[((pc % 12) + 12) % 12];
}

juce::String percentOf (float v, bool signedToo)
{
    const int n = juce::roundToInt (v * 100.0f);
    if (n == 0)
        return "0 %";
    return juce::String (n < 0 ? juce::CharPointer_UTF8 ("\xe2\x88\x92") : signedToo ? juce::CharPointer_UTF8 ("+") : juce::CharPointer_UTF8 (""))
         + juce::String (std::abs (n)) + " %";
}

// A bead's own brightness (the same each frame).
float beadK (int i, float salt) noexcept
{
    return 0.6f + 0.8f * std::abs (std::sin (static_cast<float> (i) * 12.9898f + salt));
}

const juce::String dotText (juce::CharPointer_UTF8 ("  \xc2\xb7  "));

// The convex hull of points (monotone chain).
std::vector<juce::Point<float>> convexHull (std::vector<juce::Point<float>> p)
{
    std::sort (p.begin(), p.end(), [] (auto a, auto b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    if (p.size() < 3)
        return p;
    const auto cross = [] (juce::Point<float> o, juce::Point<float> a, juce::Point<float> b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    std::vector<juce::Point<float>> h (2 * p.size());
    std::size_t k = 0;
    for (std::size_t i = 0; i < p.size(); ++i)
    {
        while (k >= 2 && cross (h[k - 2], h[k - 1], p[i]) <= 0.0f)
            --k;
        h[k++] = p[i];
    }
    for (std::size_t i = p.size() - 1, t = k + 1; i > 0; --i)
    {
        while (k >= t && cross (h[k - 2], h[k - 1], p[i - 1]) <= 0.0f)
            --k;
        h[k++] = p[i - 1];
    }
    h.resize (k - 1);
    return h;
}
} // namespace

juce::Colour SpaceView::glassColour (gss::GlassColour c)
{
    return tintOf (c);
}

// ------------------------------------------------------------------------------------------------
// What each object takes of a grain at (x, z), as the engine has it.

bool SpaceView::objectOn (int which) const noexcept
{
    if (which == wellObject)
        return model.well.on();
    if (which == stringsObject)
        return model.room.strings.on();
    if (which == fogObject)
        return model.room.fog.on();
    if (which >= paneObject && which < paneObject + gss::Room::maxPanes)
        return model.room.panes[static_cast<std::size_t> (which - paneObject)].on();
    return false;
}

float SpaceView::hotOf (int which) const noexcept
{
    return isObject (which) ? objects.hot[static_cast<std::size_t> (which - clouds)] : 0.0f;
}

float SpaceView::fogSend (float z) const noexcept
{
    const float a = model.room.fog.on() ? std::clamp (model.room.fog.thicken, 0.0f, 1.0f) : 0.0f;
    const float zz = std::clamp (z, 0.0f, 1.0f);
    return a > 0.0f && zz > 0.0f ? std::sqrt (std::max (0.0f, 1.0f - std::exp (-4.0f * a * zz * zz))) : 0.0f;
}

float SpaceView::fogDepth (float share) const noexcept
{
    const float a = std::max (0.01f, std::clamp (model.room.fog.thicken, 0.0f, 1.0f));
    return std::sqrt (-std::log (std::max (1.0e-6f, 1.0f - share * share)) / (4.0f * a));
}

float SpaceView::stringSend (float z) const noexcept
{
    const auto& s = model.room.strings;
    if (! s.on())
        return 0.0f;
    const float d = (std::clamp (z, 0.0f, 1.0f) - s.z) / 0.18f;
    return std::clamp (s.amount, 0.0f, 1.0f) * std::exp (-d * d);
}

float SpaceView::paneShare (int pane, float x, float z) const noexcept
{
    const auto& p = model.room.panes[static_cast<std::size_t> (std::clamp (pane, 0, gss::Room::maxPanes - 1))];
    if (! p.on())
        return 0.0f;
    const float dx = x - p.x, dz = 2.0f * (std::clamp (z, 0.0f, 1.0f) - p.z), r = std::max (0.05f, p.size);
    return std::min (0.95f, p.density) * std::clamp ((r - std::sqrt (dx * dx + dz * dz)) / (0.3f * r), 0.0f, 1.0f);
}

float SpaceView::wellPull (float x, float z) const noexcept
{
    return gss::placement::wellPull (model.well, x, z);
}

float SpaceView::takesFrom (int object, int which) const noexcept
{
    float x = 0.0f, z = 0.0f;
    if (! lightPlace (which, x, z))
    {
        const auto pl = placeOf (which);
        x = pl.x;
        z = pl.z;
    }
    if (object == wellObject)
        return wellPull (x, z);
    if (object == fogObject)
        return fogSend (z);
    if (object == stringsObject)
        return stringSend (z);
    if (object >= paneObject && object < fogObject)
        return paneShare (object - paneObject, x, z);
    return 0.0f;
}

juce::StringArray SpaceView::ringingNotes() const
{
    static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    juce::StringArray out;
    if (! model.room.strings.on())
        return out;
    for (int k = 0; k < objects.strings; ++k)
        if (objects.ring[static_cast<std::size_t> (k)] > 0.05f)
        {
            const int m = objects.midi[static_cast<std::size_t> (k)];
            out.addIfNotAlreadyThere (juce::String (names[((m % 12) + 12) % 12]) + juce::String (m / 12 - 1));
        }
    return out;
}

juce::Colour SpaceView::tinted (juce::Colour c, float x, float z) const
{
    for (int i = 0; i < gss::Room::maxPanes; ++i)
        if (const float s = paneShare (i, x, z); s > 0.0f)
            c = c.interpolatedWith (tintOf (model.room.panes[static_cast<std::size_t> (i)].colour), s);
    return c;
}

void SpaceView::objectPlace (int which, float& x, float& z, float& size) const
{
    x = 0.0f;
    z = 0.5f;
    size = 0.0f;
    if (which == wellObject)
    {
        x = model.well.x;
        z = model.well.z;
        size = std::max (0.05f, model.well.size);
    }
    else if (which == stringsObject)
        z = model.room.strings.z;
    else if (which == fogObject)
    {
        x = 1.0f;
        z = std::min (1.0f, fogDepth (0.6f));
    }
    else if (which >= paneObject && which < paneObject + gss::Room::maxPanes)
    {
        const auto& p = model.room.panes[static_cast<std::size_t> (which - paneObject)];
        x = p.x;
        z = p.z;
        size = std::max (0.05f, p.size);
    }
    x = std::clamp (std::isfinite (x) ? x : 0.0f, -1.0f, 1.0f);
    z = std::clamp (std::isfinite (z) ? z : 0.5f, 0.0f, 1.0f);
}

juce::Point<float> SpaceView::objectSpot (int which) const
{
    float x = 0.0f, z = 0.0f, size = 0.0f;
    objectPlace (which, x, z, size);
    return floorAt (x, z);
}

juce::Point<float> SpaceView::objectRing (int which) const
{
    float x = 0.0f, z = 0.0f, size = 0.0f;
    objectPlace (which, x, z, size);
    return size > 0.0f ? floorAt (x, std::max (-0.28f, z - 0.5f * size)) : floorAt (x, z);
}

float SpaceView::objectLight (int which) const noexcept
{
    if (which == wellObject)
        return objects.wellLit;
    if (which == fogObject)
        return objects.fogLit;
    if (which == stringsObject)
        return stringsRinging();
    if (which >= paneObject && which < paneObject + gss::Room::maxPanes)
        return std::min (1.0f, objects.glow[static_cast<std::size_t> (which - paneObject)]);
    return 0.0f;
}

float SpaceView::stringsRinging() const noexcept
{
    float most = 0.0f;
    for (int s = 0; s < objects.strings; ++s)
        most = std::max (most, objects.ring[static_cast<std::size_t> (s)]);
    return most;
}

void SpaceView::setHotObject (int object)
{
    const int next = isObject (object) ? object : -1;
    if (next == hotObject)
        return;
    hotObject = next;
    wake();
    repaint();
}

// ------------------------------------------------------------------------------------------------
// The strings: every note of the key from E2 (40) to E6 (88), as Strings.cpp lays them out.

void SpaceView::retuneStrings()
{
    objects.strings = 0;
    for (int midi = 40; midi <= 88 && objects.strings < maxStrings; ++midi)
        if (((model.keyPcs >> (midi % 12)) & 1u) != 0u)
            objects.midi[static_cast<std::size_t> (objects.strings++)] = midi;
    objects.ring.fill (0.0f);
    objects.tunedTo = model.keyPcs;
}

float SpaceView::stringHeight (int s) const noexcept
{
    const int n = std::max (2, objects.strings);
    return stringsLow + (stringsHigh - stringsLow) * static_cast<float> (std::clamp (s, 0, n - 1)) / static_cast<float> (n - 1);
}

void SpaceView::paneRing (int pane, float height, juce::Point<float>* out, int n) const
{
    const auto& p = model.room.panes[static_cast<std::size_t> (std::clamp (pane, 0, gss::Room::maxPanes - 1))];
    const float r = std::max (0.05f, p.size);
    for (int i = 0; i < n; ++i)
    {
        const float th = static_cast<float> (i) / static_cast<float> (n) * twoPi;
        const float x = p.x + r * std::cos (th), z = std::max (-0.28f, p.z + 0.5f * r * std::sin (th));
        out[i] = worldAt (x * roomWidth, height, z0 + z * depth);
    }
}

// ------------------------------------------------------------------------------------------------
// Each step: what light each object has, the strings ringing, the fog's afterglows.

void SpaceView::stepObjects (float dt)
{
    const float toHot = 1.0f - std::exp (-dt / 0.075f);
    for (int i = 0; i < things - clouds; ++i)
    {
        const int which = clouds + i;
        const bool hot = hover == which || dragging == which || hotObject == which;
        float& h = objects.hot[static_cast<std::size_t> (i)];
        h += ((hot ? 1.0f : 0.0f) - h) * toHot;
        if (h < 0.002f)
            h = 0.0f;
    }
    if (objects.tunedTo != model.keyPcs)
        retuneStrings();
    // (the latest sounding note's chord)
    std::uint64_t newest = 0;
    for (const auto& n : notes)
        if (n.used && ! n.gone && n.m.chord[0] >= 0 && n.m.serial >= newest)
        {
            newest = n.m.serial;
            objects.chord = n.m.chord;
        }
    // The light each has (the attacks send nothing to the room).
    float wl = 0.0f, fl = 0.0f;
    std::array<float, gss::Room::maxPanes> through {};
    for (const auto& q : lights)
    {
        if (q.which == attacks)
            continue;
        wl += q.v * wellPull (q.x, q.z);
        fl += q.v * fogSend (q.z);
        for (int i = 0; i < gss::Room::maxPanes; ++i)
            through[static_cast<std::size_t> (i)] += q.v * paneShare (i, q.x, q.z);
    }
    objects.wellLit += (std::min (1.0f, 3.0f * wl) - objects.wellLit) * (1.0f - std::exp (-dt / 0.15f));
    objects.fogLit += (std::min (1.0f, fl) - objects.fogLit) * (1.0f - std::exp (-dt / 0.3f));
    for (float* v : { &objects.wellLit, &objects.fogLit })
        if (*v < 0.002f)
            *v = 0.0f;
    // (the spiral turns while light is near it; still at rest)
    objects.wellSpin = std::fmod (objects.wellSpin + dt * (0.2f + 0.8f * std::clamp (model.well.amount, 0.0f, 1.0f)) * std::min (1.0f, 4.0f * objects.wellLit), 1000.0f);
    for (int i = 0; i < gss::Room::maxPanes; ++i)
    {
        float& g = objects.glow[static_cast<std::size_t> (i)];
        const float s = std::min (1.2f, through[static_cast<std::size_t> (i)]);
        g += (s - g) * (1.0f - std::exp (-dt / (s > g ? 0.06f : 0.35f)));
        if (g < 0.002f)
            g = 0.0f;
    }
    // The strings: each ringing on (the higher the shorter; Decay scales them all, Strings.cpp's
    // times), set ringing by the light near their depth: the sounding chord's (only theirs tuned
    // to the chord; in the key, the others a little).
    const auto& st = model.room.strings;
    const float times = std::pow (10.0f, std::clamp (st.decay, 0.0f, 1.0f) - 0.5f);
    const bool known = objects.chord[0] >= 0, toChord = st.tuning == gss::StringTuning::chord;
    for (int s = 0; s < objects.strings; ++s)
    {
        const float f0 = 440.0f * std::exp2 (static_cast<float> (objects.midi[static_cast<std::size_t> (s)] - 69) / 12.0f);
        const float t60 = 3.0f * std::pow (f0 / 220.0f, -0.35f) * times;
        float& e = objects.ring[static_cast<std::size_t> (s)];
        e *= std::exp (-dt * 6.9f / std::max (t60, 0.05f));
        if (e < 0.002f)
            e = 0.0f;
    }
    if (st.on())
        for (const auto& q : lights)
        {
            if (q.which == attacks)
                continue;
            const float d = stringSend (q.z) * q.v;
            if (d < 0.01f)
                continue;
            for (int s = 0; s < objects.strings; ++s)
            {
                const int pc = objects.midi[static_cast<std::size_t> (s)] % 12;
                const bool tone = known && std::find (objects.chord.begin(), objects.chord.end(), static_cast<std::int8_t> (pc)) != objects.chord.end();
                const float shade = 0.6f + 0.4f * std::abs (std::sin (static_cast<float> (s) * 1.7f + static_cast<float> (q.which) * 2.3f));
                const float w = tone ? shade : toChord ? 0.0f : known ? 0.05f : 0.35f * shade;
                float& e = objects.ring[static_cast<std::size_t> (s)];
                e = std::min (1.0f, e + d * dt * 2.0f * w);
            }
        }
    // The fog: deep light leaves a glow behind it, ringing on as long as its tail.
    const auto& fog = model.room.fog;
    const float tau = 1.2f * std::pow (16.0f, std::clamp (fog.tail, 0.0f, 1.0f) - 0.5f);
    int kept = 0;
    for (int i = 0; i < objects.puffCount; ++i)
    {
        Puff p = objects.puffs[static_cast<std::size_t> (i)];
        p.age += dt;
        p.e *= std::exp (-dt / tau);
        if (p.e >= 0.01f)
            objects.puffs[static_cast<std::size_t> (kept++)] = p;
    }
    objects.puffCount = kept;
    if (fog.on())
        for (const auto& q : lights)
        {
            if (q.which == attacks)
                continue;
            const float s = fogSend (q.z) * q.v;
            if (s < 0.03f || nextRandom() > dt * 10.0f * s)
                continue;
            if (objects.puffCount == maxPuffs)
            {
                // (full: the faintest makes room)
                int faint = 0;
                for (int i = 1; i < objects.puffCount; ++i)
                    if (objects.puffs[static_cast<std::size_t> (i)].e < objects.puffs[static_cast<std::size_t> (faint)].e)
                        faint = i;
                objects.puffs[static_cast<std::size_t> (faint)] = objects.puffs[static_cast<std::size_t> (--objects.puffCount)];
            }
            Puff p;
            p.x = q.x + (nextRandom() - 0.5f) * 0.16f;
            p.z = std::clamp (q.z + (nextRandom() - 0.5f) * 0.1f, 0.0f, 1.0f);
            p.h = 0.25f + 0.6f * nextRandom();
            p.e = 0.4f + 0.6f * s;
            p.colour = colourOf (q.which);
            objects.puffs[static_cast<std::size_t> (objects.puffCount++)] = p;
        }
}

bool SpaceView::objectsMoving() const noexcept
{
    if (objects.wellLit > 0.0f || objects.fogLit > 0.0f || objects.puffCount > 0 || stringsRinging() > 0.0f)
        return true;
    for (float g : objects.glow)
        if (g > 0.0f)
            return true;
    for (int i = 0; i < things - clouds; ++i)
    {
        const int which = clouds + i;
        const float target = hover == which || dragging == which || hotObject == which ? 1.0f : 0.0f;
        if (std::abs (objects.hot[static_cast<std::size_t> (i)] - target) > 0.002f)
            return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------
// Drawing.

void SpaceView::drawObjectsFloor (juce::Graphics& g)
{
    // Beads round a disc on the floor (one every 4 px of its edge), one colour.
    const auto beadsRound = [this, &g] (float x, float z, float r, juce::Colour c, float alpha, float size) {
        if (alpha < 0.01f)
            return;
        float per = 0.0f;
        auto prev = floorAt (x + r, z);
        for (int i = 1; i <= 24; ++i)
        {
            const float th = static_cast<float> (i) / 24.0f * twoPi;
            const auto p = floorAt (x + r * std::cos (th), std::max (-0.28f, z + 0.5f * r * std::sin (th)));
            per += prev.getDistanceFrom (p);
            prev = p;
        }
        const int n = std::clamp (juce::roundToInt (per / 4.2f), 16, 300);
        juce::RectangleList<float> beads;
        beads.ensureStorageAllocated (n);
        for (int i = 0; i < n; ++i)
        {
            const float th = static_cast<float> (i) / static_cast<float> (n) * twoPi;
            const auto p = floorAt (x + r * std::cos (th), std::max (-0.28f, z + 0.5f * r * std::sin (th)));
            beads.addWithoutMerging ({ p.x - size * 0.5f, p.y - size * 0.5f, size, size });
        }
        if (gpuOut != nullptr)
            emitRects (beads, c.withAlpha (std::clamp (alpha, 0.0f, 1.0f)));
        else if (! overlayOnly)
        {
            g.setColour (c.withAlpha (std::clamp (alpha, 0.0f, 1.0f)));
            g.fillRectList (beads);
        }
    };
    // A dotted line across the floor at a depth.
    const auto beadsAcross = [this, &g] (float from, float to, float z, float every, juce::Colour c, float alpha, float size) {
        if (alpha < 0.01f)
            return;
        const auto a = floorAt (from, z), b = floorAt (to, z);
        const int n = std::clamp (juce::roundToInt ((b.x - a.x) / every), 4, 600);
        juce::RectangleList<float> beads;
        beads.ensureStorageAllocated (n + 1);
        for (int i = 0; i <= n; ++i)
        {
            const auto p = floorAt (from + (to - from) * static_cast<float> (i) / static_cast<float> (n), z);
            beads.addWithoutMerging ({ p.x - size * 0.5f, p.y - size * 0.5f, size, size });
        }
        if (gpuOut != nullptr)
            emitRects (beads, c.withAlpha (std::clamp (alpha, 0.0f, 1.0f)));
        else if (! overlayOnly)
        {
            g.setColour (c.withAlpha (std::clamp (alpha, 0.0f, 1.0f)));
            g.fillRectList (beads);
        }
    };
    // The fog: where it takes 30, 60 and 90 % of a grain, a dotted line across the room.
    if (model.room.fog.on())
    {
        const float hot = hotOf (fogObject);
        for (int j = 0; j < 3; ++j)
        {
            const float share = 0.3f + 0.3f * static_cast<float> (j), zz = fogDepth (share);
            if (zz < 1.0f)
            {
                beadsAcross (-1.0f, 1.0f, zz, 7.0f, mist, (0.3f + 0.2f * share + 0.35f * objects.fogLit * share) * (1.0f + 1.0f * hot), 1.5f);
                // (2026-11-14, the user's: the fog was hardly seen. The fog itself: a band of haze across the
                // room at each of those depths, thicker further back and with its amount, there whether a
                // light is deep in it or not)
                const float thick = std::clamp (model.room.fog.thicken, 0.0f, 1.0f);
                const float wz = z0 + zz * depth, nearer = z0 / wz;
                const auto c = worldAt (0.0f, 0.2f, wz);
                const float rx = roomWidth * f / wz * 1.05f, ry = 46.0f * nearer + 16.0f;
                const float level = (0.11f + 0.24f * thick) * (0.5f + 0.5f * share) * (1.0f + 0.5f * hot);
                if (gpuOut != nullptr)
                    emitGlow (c, rx, ry, mist, level);
                else if (! overlayOnly)
                {
                    juce::ColourGradient haze (mist.withAlpha (std::min (1.0f, 1.6f * level)), c.x, c.y, mist.withAlpha (0.0f), c.x + rx, c.y, true);
                    haze.addColour (0.6, mist.withAlpha (std::min (1.0f, 0.6f * level)));
                    g.saveState();
                    g.addTransform (juce::AffineTransform::scale (1.0f, ry / rx, c.x, c.y));
                    g.setGradientFill (haze);
                    g.fillEllipse (juce::Rectangle<float> (2.0f * rx, 2.0f * rx).withCentre (c));
                    g.restoreState();
                }
            }
        }
    }
    // The strings: the line on the floor under them (they are moved by it); the mouse on them,
    // how far they hear either side.
    {
        const auto& s = model.room.strings;
        const float hot = hotOf (stringsObject);
        if (s.on() || hot > 0.02f)
        {
            const bool on = s.on();
            const float lit = std::min (1.0f, stringsRinging());
            beadsAcross (-posts, posts, s.z, 3.2f, on ? ink.interpolatedWith (tungsten, 0.4f + 0.6f * lit) : ash,
                         on ? (0.22f + 0.5f * lit) * (1.0f + 1.2f * hot) : 0.6f * hot, 1.2f);
            if (on && hot > 0.02f)
                for (const float zz : { s.z - 0.18f, s.z + 0.18f })
                    if (zz >= 0.0f && zz <= 1.0f)
                        beadsAcross (-1.0f, 1.0f, zz, 7.0f, ink, 0.2f * hot, 1.0f);
        }
    }
    // The panes' feet, in their colour, lit by what passes through them.
    for (int i = 0; i < gss::Room::maxPanes; ++i)
    {
        const auto& p = model.room.panes[static_cast<std::size_t> (i)];
        const float hot = hotOf (paneObject + i);
        if (! p.on() && hot < 0.02f)
            continue;
        const bool on = p.on();
        const float glow = std::min (1.0f, objects.glow[static_cast<std::size_t> (i)]);
        beadsRound (p.x, p.z, std::max (0.05f, p.size), on ? ink.interpolatedWith (tintOf (p.colour), 0.6f + 0.4f * glow) : ash,
                    on ? (0.3f + 0.25f * std::clamp (p.density, 0.0f, 1.0f) + 0.5f * glow) * (1.0f + 1.2f * hot) : 0.6f * hot, hot > 0.5f ? 1.6f : 1.3f);
    }
    // The well: its dark (the floor's light drawn into it), how far it reaches, its spiral, its lens.
    const auto& w = model.well;
    const float hot = hotOf (wellObject);
    if (! w.on() && hot < 0.02f)
        return;
    const bool on = w.on();
    const float size = std::max (0.05f, w.size), lit = std::min (1.0f, objects.wellLit), amount = std::clamp (w.amount, 0.0f, 1.0f);
    if (on && cpuOnly())  // (its dark: drawn over the light, here even on the GPU)
    {
        const auto c = floorAt (w.x, w.z);
        const float rx = std::abs (floorAt (w.x + size, w.z).x - floorAt (w.x - size, w.z).x) * 0.5f;
        const float ry = std::abs (floorAt (w.x, w.z + 0.5f * size).y - floorAt (w.x, std::max (-0.28f, w.z - 0.5f * size)).y) * 0.5f;
        juce::ColourGradient dark (colours::shade.withAlpha (0.6f * amount), c.x, c.y, colours::shade.withAlpha (0.0f), c.x + std::max (rx, 1.0f), c.y, true);
        dark.addColour (0.55, colours::shade.withAlpha (0.25f * amount));
        g.saveState();
        g.addTransform (juce::AffineTransform::scale (1.0f, std::max (ry, 0.7f) / std::max (rx, 1.0f), c.x, c.y));
        g.setGradientFill (dark);
        g.fillEllipse (juce::Rectangle<float> (2.0f * std::max (rx, 1.0f), 2.0f * std::max (rx, 1.0f)).withCentre (c));
        g.restoreState();
    }
    // (2026-11-14, the user's: the well was hardly seen, in the light look not at all: its edge, its
    // spiral and its middle stronger, a soft light in its middle)
    beadsRound (w.x, w.z, size, on ? ink.interpolatedWith (tungsten, 0.5f) : ash, on ? (0.45f + 0.3f * lit) * (1.0f + 1.0f * hot) : 0.6f * hot, hot > 0.5f ? 1.9f : 1.6f);
    if (on && gpuOut != nullptr)
    {
        const auto middle = floorAt (w.x, w.z);
        const float wide = std::abs (floorAt (w.x + size, w.z).x - floorAt (w.x - size, w.z).x) * 0.5f;
        const float tall = std::abs (floorAt (w.x, w.z + 0.5f * size).y - floorAt (w.x, std::max (-0.28f, w.z - 0.5f * size)).y) * 0.5f;
        emitGlow (middle, std::max (4.0f, 0.6f * wide), std::max (3.0f, 0.6f * tall), tungsten, 0.05f + 0.07f * amount + 0.1f * lit);
    }
    if (! on)
        return;
    // (five arms of beads drawn in, slowly, turning while light is near it)
    const juce::Colour c = ink.interpolatedWith (tungsten, 0.5f + 0.5f * lit);
    constexpr int arms = 5, along = 40;
    for (int k = 0; k < arms; ++k)
        for (int j = 0; j < along; ++j)
        {
            const float u = std::fmod (static_cast<float> (j) / along + objects.wellSpin * 0.08f, 1.0f);
            const float r = size * 0.92f * (1.0f - u), th = static_cast<float> (k) * twoPi / arms + 3.4f * u - objects.wellSpin * 0.35f;
            const auto p = floorAt (w.x + r * std::cos (th), w.z + 0.5f * r * std::sin (th));
            const float fade = std::sin (pi * std::min (1.0f, u * 1.15f));
            const float a = ((0.34f + 0.3f * amount) + 0.7f * lit) * fade * (1.0f + 1.0f * hot) * beadK (j, static_cast<float> (k) * 7.13f);
            if (a < 0.02f)
                continue;
            if (gpuOut != nullptr)
                emitRect ({ p.x - 0.8f, p.y - 0.8f, 1.6f, 1.6f }, c.withAlpha (std::min (1.0f, a)));
            else if (! overlayOnly)
            {
                g.setColour (c.withAlpha (std::min (1.0f, a)));
                g.fillRect (p.x - 0.8f, p.y - 0.8f, 1.6f, 1.6f);
            }
        }
    beadsRound (w.x, w.z, size * 0.13f, tungsten.interpolatedWith (candle, lit), (0.6f + 0.2f * amount + 0.6f * lit) * (1.0f + 1.0f * hot), 1.6f);
}

void SpaceView::drawFogScatter (juce::Graphics& g)
{
    // The deep lights scatter in the fog: a wide soft haze round them, as bright as they send it
    // (the lights as drawn: those on one point one, as the cones; bounded, as a cone's haze).
    if (! model.room.fog.on())
        return;
    for (const auto& d : draws)
    {
        if (d.sharp)
            continue;  // (the attacks send nothing to the room)
        const float s = fogSend (d.z) * std::min (d.v, 3.0f);
        if (s < 0.02f)
            continue;
        const float wz = z0 + d.z * depth, scale = z0 / wz;
        const auto c = worldAt (d.x * roomWidth, 0.5f, wz);
        const float rx = std::min ((d.spread * roomWidth * f / wz) * 2.6f + 120.0f * scale, 320.0f), ry = std::min (60.0f * scale + 30.0f, 160.0f);
        const juce::Colour colour = tinted (d.colour(), d.x, d.z);
        if (gpuOut != nullptr)
        {
            emitGlow (c, rx, ry, colour, 0.07f * s);
            continue;
        }
        if (overlayOnly)
            continue;
        juce::ColourGradient haze (colour.withAlpha (std::min (1.0f, 0.07f * s)), c.x, c.y, colour.withAlpha (0.0f), c.x + rx, c.y, true);
        haze.addColour (0.6, colour.withAlpha (std::min (1.0f, 0.02f * s)));
        g.saveState();
        g.addTransform (juce::AffineTransform::scale (1.0f, ry / rx, c.x, c.y));
        g.setGradientFill (haze);
        g.fillEllipse (juce::Rectangle<float> (2.0f * rx, 2.0f * rx).withCentre (c));
        g.restoreState();
    }
}

void SpaceView::drawObjectsLit (juce::Graphics& g)
{
    // The panes: columns of cast resin, barely there unlit, filled with their colour by the light
    // passing through them; their sides and top edge the brightest; the chord's notes as rings.
    for (int i = 0; i < gss::Room::maxPanes; ++i)
    {
        const auto& p = model.room.panes[static_cast<std::size_t> (i)];
        const float hot = hotOf (paneObject + i);
        if (! p.on() && hot < 0.02f)
            continue;
        const bool on = p.on();
        const juce::Colour col = on ? tintOf (p.colour) : ash;
        const float lit = on ? std::min (1.0f, objects.glow[static_cast<std::size_t> (i)]) : 0.0f;
        const float a = on ? 0.55f + 0.45f * std::clamp (p.density, 0.0f, 1.0f) : hot;
        std::array<juce::Point<float>, columnPoints> foot, top;
        paneRing (i, 0.0f, foot.data(), columnPoints);
        paneRing (i, paneHeight, top.data(), columnPoints);
        int li = 0, ri = 0;
        float yt = 1.0e9f, yb = -1.0e9f;
        for (int k = 0; k < columnPoints; ++k)
        {
            const auto fk = foot[static_cast<std::size_t> (k)];
            if (fk.x < foot[static_cast<std::size_t> (li)].x)
                li = k;
            if (fk.x > foot[static_cast<std::size_t> (ri)].x)
                ri = k;
            yt = std::min (yt, top[static_cast<std::size_t> (k)].y);
            yb = std::max (yb, fk.y);
        }
        // (its body: the outline of foot and top together)
        std::vector<juce::Point<float>> both (foot.begin(), foot.end());
        both.insert (both.end(), top.begin(), top.end());
        const auto outline = convexHull (std::move (both));
        juce::Path body;
        for (std::size_t k = 0; k < outline.size(); ++k)
            k == 0 ? body.startNewSubPath (outline[k]) : body.lineTo (outline[k]);
        body.closeSubPath();
        if (cpuOnly())  // (its faint body: the component's, even on the GPU)
        {
            juce::ColourGradient fill (col.withAlpha ((0.008f + 0.08f * lit) * a), 0.0f, yt, col.withAlpha ((0.02f + 0.2f * lit) * a), 0.0f, yb, false);
            g.setGradientFill (fill);
            g.fillPath (body);
        }
        if (lit > 0.02f)
        {
            const auto c = worldAt (p.x * roomWidth, paneHeight * 0.4f, z0 + p.z * depth);
            const float r = std::max (4.0f, (foot[static_cast<std::size_t> (ri)].x - foot[static_cast<std::size_t> (li)].x) * 0.6f);
            if (gpuOut != nullptr)
                emitGlow (c, r, r, col, 0.17f * lit * a);
            else if (! overlayOnly)
            {
                g.setGradientFill (juce::ColourGradient (col.withAlpha (std::min (1.0f, 0.17f * lit * a)), c.x, c.y, col.withAlpha (0.0f), c.x + r, c.y, true));
                g.fillEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (c));
            }
        }
        for (const int k : { li, ri })
        {
            const auto t = top[static_cast<std::size_t> (k)], b = foot[static_cast<std::size_t> (k)];
            const auto ct = col.withAlpha (std::min (1.0f, (0.04f + 0.25f * lit) * a * (1.0f + hot))), cb = col.withAlpha (std::min (1.0f, (0.1f + 0.5f * lit) * a * (1.0f + hot)));
            if (gpuOut != nullptr)
                emitLine (t, b, 1.0f, ct, cb);
            else if (! overlayOnly)
            {
                g.setGradientFill (juce::ColourGradient (ct, t.x, t.y, cb, b.x, b.y, false));
                g.drawLine (t.x, t.y, b.x, b.y, 1.0f);
            }
        }
        const auto rimColour = col.interpolatedWith (colours::core, 0.25f).withAlpha (std::min (1.0f, (0.06f + 0.35f * lit) * a * (1.0f + hot)));
        if (gpuOut != nullptr)
            for (int k = 0; k < columnPoints; ++k)
                emitLine (top[static_cast<std::size_t> (k)], top[static_cast<std::size_t> ((k + 1) % columnPoints)], 0.8f, rimColour, rimColour);
        else if (! overlayOnly)
        {
            juce::Path rim;
            for (int k = 0; k < columnPoints; ++k)
                k == 0 ? rim.startNewSubPath (top[0]) : rim.lineTo (top[static_cast<std::size_t> (k)]);
            rim.closeSubPath();
            g.setColour (rimColour);
            g.strokePath (rim, juce::PathStrokeType (0.8f));
        }
        if (on && p.colour == gss::GlassColour::chord && objects.chord[0] >= 0 && ! overlayOnly)
            for (const auto pc : objects.chord)
            {
                if (pc < 0)
                    continue;  // (2026-11-23: up to eight; the rest -1)
                std::array<juce::Point<float>, 32> notes_ {};
                paneRing (i, paneHeight * (0.12f + 0.76f * static_cast<float> (pc) / 11.0f), notes_.data(), 32);
                const auto noteColour = colours::dust.withAlpha (std::min (1.0f, (0.05f + 0.3f * lit) * a));
                if (gpuOut != nullptr)
                {
                    for (int k = 0; k < 32; ++k)
                        emitLine (notes_[static_cast<std::size_t> (k)], notes_[static_cast<std::size_t> ((k + 1) % 32)], 0.7f, noteColour, noteColour);
                    continue;
                }
                juce::Path note;
                for (int k = 0; k < 32; ++k)
                    k == 0 ? note.startNewSubPath (notes_[0]) : note.lineTo (notes_[static_cast<std::size_t> (k)]);
                note.closeSubPath();
                g.setColour (noteColour);
                g.strokePath (note, juce::PathStrokeType (0.7f));
            }
    }
    // The strings: two posts at the room's sides; each string a thin line of light, faint at rest
    // (fainter still where the chord does not take them), ringing in its pitch's colour, shimmering.
    {
        const auto& s = model.room.strings;
        const float hot = hotOf (stringsObject);
        if (s.on() || hot > 0.02f)
        {
            const bool on = s.on();
            const float vis = on ? 1.0f : hot, wz = z0 + std::clamp (s.z, 0.0f, 1.0f) * depth, x0 = -posts * roomWidth, x1 = posts * roomWidth;
            const juce::Colour post = on ? ink : ash;
            for (const float x : { x0, x1 })
            {
                const auto a = worldAt (x, 0.0f, wz), b = worldAt (x, stringsHigh + 0.1f, wz);
                if (gpuOut != nullptr)
                    emitLine (b, a, 1.0f, post.withAlpha ((0.05f + 0.1f * hot) * vis), post.withAlpha ((0.16f + 0.2f * hot) * vis));
                else if (! overlayOnly)
                {
                    g.setGradientFill (juce::ColourGradient (post.withAlpha ((0.05f + 0.1f * hot) * vis), b.x, b.y, post.withAlpha ((0.16f + 0.2f * hot) * vis), a.x, a.y, false));
                    g.drawLine (a.x, a.y, b.x, b.y, 1.0f);
                }
            }
            const bool toChord = s.tuning == gss::StringTuning::chord, known = objects.chord[0] >= 0;
            const int n = objects.strings;
            for (int k = 0; k < n; ++k)
            {
                const float e = on ? objects.ring[static_cast<std::size_t> (k)] : 0.0f, h = stringHeight (k);
                const auto a = worldAt (x0, h, wz), b = worldAt (x1, h, wz);
                const juce::Colour col = lightColour (static_cast<float> (k) / static_cast<float> (std::max (1, n - 1)));
                const int pc = objects.midi[static_cast<std::size_t> (k)] % 12;
                const bool takes = ! toChord || ! known || std::find (objects.chord.begin(), objects.chord.end(), static_cast<std::int8_t> (pc)) != objects.chord.end();
                const float base = (takes ? 0.035f : 0.012f) * (1.0f + 1.2f * hot) * vis;  // (0.7 px tall: a whisper at rest, 2026-11-09)
                if (! cpuDraws() && gpuOut == nullptr)
                    continue;  // (the GPU's)
                if (! on)
                {
                    if (gpuOut != nullptr)
                        emitRect ({ a.x, a.y - 0.35f, b.x - a.x, 0.7f }, ash.withAlpha (std::min (1.0f, base * 4.0f)));
                    else
                    {
                        g.setColour (ash.withAlpha (std::min (1.0f, base * 4.0f)));
                        g.fillRect (a.x, a.y - 0.35f, b.x - a.x, 0.7f);
                    }
                    continue;
                }
                // (a string across the room at one depth lies level on the screen: thin rectangles,
                // not stroked paths, a fifteenth of the cost in the software view)
                const auto lineColour = ink.interpolatedWith (col, std::min (1.0f, 0.4f + 3.0f * e)).withAlpha (std::min (1.0f, base + 0.55f * e));
                g.setColour (lineColour);
                const float len = b.x - a.x;
                if (e < 0.01f)
                {
                    if (gpuOut != nullptr)
                        emitRect ({ a.x, a.y - 0.35f, len, 0.7f }, lineColour);
                    else
                        g.fillRect (a.x, a.y - 0.35f, len, 0.7f);
                    continue;
                }
                // ringing: in short pieces, each where its shimmer has it (a standing wave)
                constexpr int pieces = 24;
                const float piece = len / pieces, swing = 1.6f * e * std::sin (static_cast<float> (clock) * (0.9f + 0.25f * static_cast<float> (k)) * twoPi + static_cast<float> (k) * 1.3f);
                juce::RectangleList<float> parts;
                parts.ensureStorageAllocated (pieces);
                for (int i = 0; i < pieces; ++i)
                    parts.addWithoutMerging ({ a.x + piece * static_cast<float> (i), a.y - 0.35f + swing * std::sin (pi * (static_cast<float> (i) + 0.5f) / pieces), piece, 0.7f });
                if (gpuOut != nullptr)
                {
                    emitRects (parts, lineColour);
                    if (e > 0.1f)
                        emitLine ({ a.x, a.y }, { a.x + len, a.y }, 3.0f, col.withAlpha (std::min (1.0f, 0.09f * e)), col.withAlpha (std::min (1.0f, 0.09f * e)), true);
                    continue;
                }
                g.fillRectList (parts);
                if (e > 0.1f)
                {
                    g.setColour (col.withAlpha (std::min (1.0f, 0.09f * e)));
                    g.fillRect (a.x, a.y - 1.5f, len, 3.0f);
                }
            }
        }
    }
    // The fog's afterglows: soft, cooling as they ring, settling into a few lines (in key).
    const auto& fog = model.room.fog;
    const float tau = 1.2f * std::pow (16.0f, std::clamp (fog.tail, 0.0f, 1.0f) - 0.5f), inKey = std::clamp (fog.inKey, 0.0f, 1.0f);
    for (int i = 0; i < objects.puffCount; ++i)
    {
        const Puff& p = objects.puffs[static_cast<std::size_t> (i)];
        const float wz = z0 + p.z * depth, scale = std::pow (z0 / wz, 0.9f);
        const auto c = worldAt (p.x * roomWidth, p.h, wz);
        const float r = scale * (30.0f + 46.0f * (1.0f - std::exp (-p.age / 1.2f)));
        const juce::Colour col = p.colour.interpolatedWith (mist, 0.7f * std::min (1.0f, p.age / (1.5f * tau)));
        if (gpuOut != nullptr)
        {
            emitGlow (c, r, 0.45f * r, col, 0.16f * p.e);
            const float kk = inKey * std::min (1.0f, p.age / (0.4f + 0.4f * tau));
            if (kk > 0.04f)
                for (int j = -1; j <= 1; ++j)
                {
                    const auto lc = col.withAlpha (std::min (1.0f, 0.3f * kk * p.e * (1.0f - std::abs (static_cast<float> (j)) / 2.5f)));
                    const float y = c.y + static_cast<float> (j) * 0.09f * r;
                    emitLine ({ c.x - 0.8f * r, y }, { c.x + 0.8f * r, y }, 1.2f, lc, lc, true);
                }
            continue;
        }
        if (overlayOnly)
            continue;
        const auto& glow = glowOf (col);
        g.setOpacity (std::min (1.0f, 0.16f * p.e));
        g.drawImage (glow, juce::Rectangle<float> (c.x - r, c.y - 0.45f * r, 2.0f * r, 0.9f * r));
        const float k = inKey * std::min (1.0f, p.age / (0.4f + 0.4f * tau));
        if (k > 0.04f)
            for (int j = -1; j <= 1; ++j)
            {
                g.setOpacity (std::min (1.0f, 0.3f * k * p.e * (1.0f - std::abs (static_cast<float> (j)) / 2.5f)));
                g.drawImage (glow, juce::Rectangle<float> (c.x - 0.8f * r, c.y + static_cast<float> (j) * 0.09f * r - 0.6f, 1.6f * r, 1.2f));
            }
    }
    g.setOpacity (1.0f);
}

void SpaceView::drawObjectMarks (juce::Graphics& g)
{
    if (bare)
        return;
    // Where each is held, its name (faint at rest, as the clouds' numbers).
    g.setFont (uiFont (type::least));
    const auto nameColour = [this] (int which) {
        const float hot = hotOf (which);
        return objectOn (which) ? smoke.interpolatedWith (ink, hot).withAlpha (0.8f + 0.2f * hot) : ash.withAlpha (std::min (1.0f, hot));
    };
    // the well: a small dark lens at its centre
    {
        const auto& w = model.well;
        const float hot = hotOf (wellObject);
        if (w.on() || hot > 0.02f)
        {
            const auto c = floorAt (w.x, w.z);
            g.setColour (colours::shade.withAlpha (0.85f));
            g.fillEllipse (c.x - 4.5f, c.y - 2.4f, 9.0f, 4.8f);
            g.setColour ((w.on() ? tungsten : ash).withAlpha (w.on() ? 0.45f + 0.5f * hot : hot));
            g.drawEllipse (c.x - 4.5f, c.y - 2.4f, 9.0f, 4.8f, 1.0f);
            const float size = std::max (0.05f, w.size);
            const auto right = floorAt (w.x + 0.72f * size, std::max (-0.28f, w.z - 0.36f * size));
            g.setColour (nameColour (wellObject));
            g.drawText ("Well", juce::Rectangle<float> (right.x + 6.0f, right.y, 80.0f, 14.0f), juce::Justification::centredLeft, false);
        }
    }
    // each pane: a small diamond at its foot's centre; its name and colour by its top
    for (int i = 0; i < gss::Room::maxPanes; ++i)
    {
        const auto& p = model.room.panes[static_cast<std::size_t> (i)];
        const int which = paneObject + i;
        const float hot = hotOf (which);
        if (! p.on() && hot < 0.02f)
            continue;
        const auto c = floorAt (p.x, p.z);
        juce::Path diamond;
        diamond.addQuadrilateral (c.x - 3.2f, c.y, c.x, c.y - 2.0f, c.x + 3.2f, c.y, c.x, c.y + 2.0f);
        g.setColour ((p.on() ? tintOf (p.colour) : ash).withAlpha (p.on() ? 0.5f + 0.5f * hot : hot));
        g.strokePath (diamond, juce::PathStrokeType (1.0f));
        std::array<juce::Point<float>, columnPoints> top;
        paneRing (i, paneHeight, top.data(), columnPoints);
        auto right = top[0];
        for (const auto& pt : top)
            if (pt.x > right.x)
                right = pt;
        g.setColour (nameColour (which));
        g.drawText ("Glass " + juce::String (i + 1) + "  " + colourName (p.colour), juce::Rectangle<float> (right.x + 8.0f, right.y - 9.0f, 120.0f, 14.0f),
                    juce::Justification::centredLeft, false);
    }
    // the strings: their name by the left post's top, small marks where their line ends
    {
        const auto& s = model.room.strings;
        const float hot = hotOf (stringsObject);
        if (s.on() || hot > 0.02f)
        {
            const float wz = z0 + std::clamp (s.z, 0.0f, 1.0f) * depth;
            const auto top = worldAt (-posts * roomWidth, stringsHigh + 0.1f, wz);
            g.setColour (nameColour (stringsObject));
            g.drawText (juce::String ("Strings  ") + (s.tuning == gss::StringTuning::chord ? "chord" : "key"),
                        juce::Rectangle<float> (top.x - 128.0f, top.y - 4.0f, 120.0f, 14.0f), juce::Justification::centredRight, false);
            g.setColour ((s.on() ? tungsten : ash).withAlpha (s.on() ? 0.5f + 0.5f * hot : hot));
            for (const float x : { -posts, posts })
            {
                const auto end = floorAt (x, s.z);
                g.fillRect (end.x - 3.0f, end.y - 0.5f, 6.0f, 1.0f);
            }
        }
    }
    // the fog: its name at its middle line's right end
    if (model.room.fog.on())
    {
        const auto at = objectSpot (fogObject);
        g.setColour (nameColour (fogObject));
        g.drawText ("Fog", juce::Rectangle<float> (at.x + 10.0f, at.y - 7.0f, 60.0f, 14.0f), juce::Justification::centredLeft, false);
    }
}

void SpaceView::drawObjectHover (juce::Graphics& g, int which)
{
    juce::String first, second;
    const juce::String off = objectOn (which) ? juce::String() : dotText + "off";
    if (which == wellObject)
    {
        const auto& w = model.well;
        const float amount = std::clamp (w.amount, 0.0f, 1.0f), st = 12.0f * std::log2 (1.0f - 0.55f * amount);
        first = "Gravity well" + dotText + "amount " + percentOf (amount, false) + dotText + "pan " + percentOf (w.x, true) + dotText + "distance "
              + percentOf (w.z, false) + dotText + "size " + percentOf (w.size, false) + off;
        second = "Pulls the grains near it in" + dotText + "by their end, at its centre "
               + (st < -0.05f ? juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")) : juce::String()) + juce::String (std::abs (st), 1) + " st" + dotText + "darker "
               + juce::String (juce::roundToInt (60.0f * amount)) + " %";
    }
    else if (which == fogObject)
    {
        const auto& f_ = model.room.fog;
        const float times = 0.25f * std::pow (16.0f, std::clamp (f_.tail, 0.0f, 1.0f));
        first = "Fog" + dotText + "amount " + percentOf (f_.thicken, false) + dotText + "tail " + percentOf (f_.tail, false) + dotText + "in key "
              + percentOf (f_.inKey, false) + off;
        second = "Thicker further back: half way " + juce::String (juce::roundToInt (100.0f * fogSend (0.5f))) + " %" + dotText + "at the back "
               + juce::String (juce::roundToInt (100.0f * fogSend (1.0f))) + " %" + dotText + "rings " + juce::String (0.5f * times, 1) + " - "
               + juce::String (7.0f * times, 1) + " s";
    }
    else if (which == stringsObject)
    {
        const auto& s = model.room.strings;
        const bool toChord = s.tuning == gss::StringTuning::chord;
        first = "Strings" + dotText + "amount " + percentOf (s.amount, false) + dotText + "distance " + percentOf (s.z, false) + dotText + "tuning "
              + (toChord ? "chord" : "key") + dotText + "decay " + percentOf (s.decay, false) + off;
        juce::String chord;
        if (objects.chord[0] >= 0)
            for (const auto pc : objects.chord)
                if (pc >= 0)
                    chord << pcName (pc) << " ";
        second = (toChord ? "Only the chord's take up" + (chord.isEmpty() ? juce::String() : " " + chord.trim()) : juce::String (objects.strings) + " strings, E2 - E6, in the key")
               + dotText + "grains within 18 % of their depth" + dotText + "ring "
               + juce::String (3.0f * std::pow (10.0f, std::clamp (s.decay, 0.0f, 1.0f) - 0.5f), 1) + " s at A3";
    }
    else
    {
        const int i = which - paneObject;
        const auto& p = model.room.panes[static_cast<std::size_t> (i)];
        first = "Glass " + juce::String (i + 1) + dotText + "amount " + percentOf (p.density, false) + dotText + "pan " + percentOf (p.x, true) + dotText + "distance "
              + percentOf (p.z, false) + dotText + "size " + percentOf (p.size, false) + dotText + "colour " + colourName (p.colour) + off;
        juce::String chord;
        if (objects.chord[0] >= 0)
            for (const auto pc : objects.chord)
                if (pc >= 0)
                    chord << pcName (pc) << " ";
        second = "Grains inside it " + juce::String (juce::roundToInt (100.0f * std::min (0.95f, std::clamp (p.density, 0.0f, 1.0f)))) + " % through the glass" + dotText
               + (p.colour == gss::GlassColour::chord ? "the chord's notes" + (chord.isEmpty() ? juce::String() : " " + chord.trim())
                                                      : juce::String ("vowel ") + colourName (p.colour) + "  " + formantsOf (p.colour));
    }
    const auto font = uiFont (type::least);
    const float widest = std::max (juce::GlyphArrangement::getStringWidth (font, first), juce::GlyphArrangement::getStringWidth (font, second));
    // (as wide as its longer line needs; no wider than the room)
    const float width = std::min (std::max (330.0f, 20.0f + widest), static_cast<float> (getWidth()) - 16.0f);
    const auto spot = objectSpot (which);
    auto box = juce::Rectangle<float> (spot.x + 14.0f, spot.y - 40.0f, width, 32.0f);
    if (box.getRight() > static_cast<float> (getWidth()) - 8.0f)
        box.setX (spot.x - 14.0f - width);
    box.setX (std::clamp (box.getX(), 8.0f, std::max (8.0f, static_cast<float> (getWidth()) - width - 8.0f)));
    box.setY (std::clamp (box.getY(), 30.0f, std::max (30.0f, static_cast<float> (getHeight()) - 40.0f)));
    g.setColour (colours::scrim.withAlpha (static_cast<juce::uint8> (0xd8)));
    g.fillRoundedRectangle (box, 4.0f);
    hoverDrawn = { box.getWidth(), widest, box.getRight() };
    g.setFont (font);
    g.setColour (ink);
    const auto words = box.withTrimmedLeft (8.0f).withTrimmedRight (6.0f);  // (inside the box)
    g.drawText (first, words.withHeight (16.0f).translated (0.0f, 1.0f), juce::Justification::centredLeft, true);
    g.setColour (smoke);
    g.drawText (second, words.withTrimmedTop (16.0f).withHeight (14.0f), juce::Justification::centredLeft, true);
}

juce::String SpaceView::objectsSaid() const
{
    juce::StringArray on;
    if (model.room.fog.on())
        on.add ("fog");
    if (model.room.strings.on())
        on.add (model.room.strings.tuning == gss::StringTuning::chord ? "strings (chord)" : "strings (key)");
    int panes = 0;
    for (const auto& p : model.room.panes)
        panes += p.on() ? 1 : 0;
    if (panes > 0)
        on.add (juce::String (panes) + (panes > 1 ? " panes of glass" : " pane of glass"));
    if (model.well.on())
        on.add ("gravity well");
    return on.joinIntoString (dotText);
}

juce::String SpaceView::objectsOnCloud (float x, float z) const
{
    juce::StringArray parts;
    for (int i = 0; i < gss::Room::maxPanes; ++i)
        if (const float s = paneShare (i, x, z); s > 0.01f)
            parts.add ("Glass " + juce::String (i + 1) + " " + juce::String (juce::roundToInt (100.0f * s)) + " %");
    if (const float s = fogSend (z); s > 0.01f)
        parts.add ("Fog " + juce::String (juce::roundToInt (100.0f * s)) + " %");
    if (const float s = stringSend (z); s > 0.01f)
        parts.add ("Strings " + juce::String (juce::roundToInt (100.0f * s)) + " %");
    if (const float s = wellPull (x, z); s > 0.0f)
        parts.add ("Well " + juce::String (juce::roundToInt (100.0f * s)) + " %");
    return parts.joinIntoString (dotText);
}

// ------------------------------------------------------------------------------------------------
// The mouse: an object's handle (a well's or a pane's centre, their rings; the strings' line).

float SpaceView::ringDistance (juce::Point<float> p, float x, float z, float r) const
{
    // (its edge as the screen shows it, in 48 pieces: off the middle, the perspective's ellipse is
    // not centred on its centre's x)
    float nearest = 1.0e9f;
    auto prev = floorAt (x + r, z);
    juce::Point<float> on;
    for (int i = 1; i <= 48; ++i)
    {
        const float th = static_cast<float> (i) / 48.0f * twoPi;
        const auto q = floorAt (x + r * std::cos (th), std::max (-0.28f, z + 0.5f * r * std::sin (th)));
        nearest = std::min (nearest, juce::Line<float> (prev, q).getDistanceFromPoint (p, on));
        prev = q;
    }
    return nearest;
}

int SpaceView::objectAt (juce::Point<float> p, bool& onRing, float* distance) const
{
    onRing = false;
    int best = -1;
    float bestD = 1.0e9f;
    const auto disc = [&] (int which) {
        float x = 0.0f, z = 0.0f, s = 0.0f;
        objectPlace (which, x, z, s);
        const auto c = floorAt (x, z);
        const float rx = std::abs (floorAt (x + s, z).x - floorAt (x - s, z).x) * 0.5f;
        const float ringD = ringDistance (p, x, z, s), spotD = p.getDistanceFrom (c);
        if (ringD < 6.0f && ringD < bestD && (rx > 9.0f || spotD > 3.0f))
        {
            best = which;
            bestD = ringD;
            onRing = true;
        }
        if (spotD < 8.0f && spotD < bestD)
        {
            best = which;
            bestD = spotD;
            onRing = false;
        }
    };
    if (model.well.on())
        disc (wellObject);
    for (int i = 0; i < gss::Room::maxPanes; ++i)
        if (model.room.panes[static_cast<std::size_t> (i)].on())
            disc (paneObject + i);
    if (model.room.strings.on())
    {
        const auto a = floorAt (-posts, model.room.strings.z), b = floorAt (posts, model.room.strings.z);
        const float d = std::abs (p.y - a.y) + 1.5f;
        if (p.x >= a.x - 4.0f && p.x <= b.x + 4.0f && d < 6.5f && d < bestD)
        {
            best = stringsObject;
            bestD = d;
            onRing = false;
        }
    }
    if (distance != nullptr)
        *distance = bestD;
    return best;
}

int SpaceView::thingAt (juce::Point<float> p, bool& onRing) const
{
    // The closest handle, a cloud's or an object's.
    bool cloudRing = false, objRing = false;
    const int cloud = cloudAt (p, cloudRing);
    const float cloudD = cloud < 0 ? 1.0e9f : cloudRing ? 3.0f : p.getDistanceFrom (spotOf (cloud));
    float objD = 1.0e9f;
    // (2026-11-09: the objects are grabbed on FX only, where they show)
    const int object = onFx ? objectAt (p, objRing, &objD) : -1;
    if (object >= 0 && objD < cloudD)
    {
        onRing = objRing;
        return object;
    }
    if (cloud >= 0)
    {
        onRing = cloudRing && ! onFx;  // (on FX a light is only selected: no spread by its ring)
        return cloud;
    }
    if (! onFx)
        return -1;
    // Else inside one: a well's or a pane's disc on the floor (the smallest), a pane's column,
    // the strings themselves.
    onRing = false;
    float x = 0.0f, z = 0.0f;
    if (p.y > cy + 4.0f && floorOf (p, x, z))
    {
        int inside = -1;
        float smallest = 1.0e9f;
        for (int which = wellObject; which < fogObject; ++which)
        {
            if (which == stringsObject || ! objectOn (which))
                continue;
            float ox = 0.0f, oz = 0.0f, s = 0.0f;
            objectPlace (which, ox, oz, s);
            if (std::hypot ((x - ox) / s, (z - oz) / (0.5f * s)) < 1.0f && s < smallest)
            {
                smallest = s;
                inside = which;
            }
        }
        if (inside >= 0)
            return inside;
    }
    for (int i = 0; i < gss::Room::maxPanes; ++i)
    {
        if (! model.room.panes[static_cast<std::size_t> (i)].on())
            continue;
        std::array<juce::Point<float>, columnPoints> foot, top;
        paneRing (i, 0.0f, foot.data(), columnPoints);
        paneRing (i, paneHeight, top.data(), columnPoints);
        juce::Rectangle<float> box (foot[0], top[0]);
        for (int k = 0; k < columnPoints; ++k)
            box = box.getUnion (juce::Rectangle<float> (foot[static_cast<std::size_t> (k)], top[static_cast<std::size_t> (k)]));
        if (box.contains (p))
            return paneObject + i;
    }
    if (model.room.strings.on())
    {
        // (on the strings themselves: between the highest and the lowest, post to post)
        const float wz = z0 + std::clamp (model.room.strings.z, 0.0f, 1.0f) * depth;
        const auto low = worldAt (-posts * roomWidth, stringsLow, wz), high = worldAt (posts * roomWidth, stringsHigh, wz);
        if (p.x > low.x && p.x < high.x && p.y > high.y - 4.0f && p.y < low.y + 4.0f)
            return stringsObject;
    }
    return -1;
}

} // namespace gssui
