#include "plugin/SpaceView.h"

#include "plugin/Ui.h"
#include "plugin/VisualModel.h"

#include <algorithm>
#include <cmath>

namespace gssui
{
namespace
{
constexpr float twoPi = 6.28318530718f, pi = 3.14159265359f;
// (the theme's roles, by the names the room is drawn with)
constexpr Role tungsten { &Theme::accent }, ink { &Theme::text }, smoke { &Theme::dim }, ash { &Theme::ash }, daylight { &Theme::daylight };
constexpr Role ember { &Theme::ember };  // a mote its flow darkens: warmer (the sample's 255, 150, 90)
constexpr Role candle { &Theme::candle };  // a mote the well pulls in: lower, warmer

juce::Colour lightColour (float u)
{
    const auto c = gssvis::lightAt (u);
    return juce::Colour::fromFloatRGBA (c.r, c.g, c.b, 1.0f);
}

// A small generator for the haze's fixed randomness (the same every time).
struct Random
{
    std::uint32_t s;
    float next() noexcept
    {
        s = s * 1664525u + 1013904223u;
        return static_cast<float> (s >> 8) / 16777216.0f;
    }
};

// The convex hull of points (monotone chain), anticlockwise.
std::vector<juce::Point<float>> hull (std::vector<juce::Point<float>> p)
{
    std::sort (p.begin(), p.end(), [] (auto a, auto b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    if (p.size() < 3)
        return p;
    const auto cross = [] (juce::Point<float> o, juce::Point<float> a, juce::Point<float> b) {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };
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

// What of the model the moving clouds' paths depend on (not the room's objects: a pane dragged
// does not lay the backdrop again every frame).
SpaceView::Model pathsOf (SpaceView::Model m)
{
    m.room = {};
    m.well = {};
    m.keyPcs = 0;
    return m;
}

juce::String percent (float v, bool signedToo)
{
    const int n = juce::roundToInt (v * 100.0f);
    if (n == 0)
        return "0 %";
    return juce::String (n < 0 ? juce::CharPointer_UTF8 ("\xe2\x88\x92") : signedToo ? juce::CharPointer_UTF8 ("+") : juce::CharPointer_UTF8 ("")) + juce::String (std::abs (n))
         + " %";
}

// One turn of a moving cloud's path (seconds; 0: it has none, swarming).
double periodOf (const gss::GrainMotion& m)
{
    const double a = std::clamp (static_cast<double> (m.amount), 0.0, 1.0);
    switch (m.kind)
    {
        case gss::Motion::orbit: return 4.0 - 2.5 * a;
        case gss::Motion::swing: return 4.8;
        case gss::Motion::drift: return 10.0;
        case gss::Motion::breathe: return std::max (0.25, static_cast<double> (m.barSec));
        default: return 0.0;
    }
}

const char* motionName (gss::Motion m)
{
    static const char* names[] { "none", "orbit", "swing", "drift", "breathe", "bloom", "recede", "approach", "swarm", "spectral" };
    return names[std::clamp (static_cast<int> (m), 0, 9)];
}
} // namespace

juce::Colour SpaceView::Draw::colour() const noexcept
{
    const float w = std::max (v, 1.0e-6f);
    return juce::Colour::fromFloatRGBA (std::clamp (r / w, 0.0f, 1.0f), std::clamp (g / w, 0.0f, 1.0f), std::clamp (b / w, 0.0f, 1.0f), 1.0f);
}

SpaceView::SpaceView()
{
    lights.reserve (static_cast<std::size_t> (maxNotes * clouds));
    draws.reserve (static_cast<std::size_t> (maxNotes * clouds));
    glows.reserve (256);
    setOpaque (false);
    retuneStrings();  // (the room's strings laid out for the key, before any frame steps)
    spots.reserve (static_cast<std::size_t> (maxMotes));
    look = juce::SystemStats::getEnvironmentVariable ("GSS_ROOM_LOOK", "1").getIntValue() == 0 ? 0 : 1;  // (0: the software room forced, to compare)
}

juce::Image SpaceView::newImage (int w, int h) const
{
    if (softwareImages)
        return juce::Image (juce::Image::ARGB, std::max (1, w), std::max (1, h), true, juce::SoftwareImageType());
    return juce::Image (juce::Image::ARGB, std::max (1, w), std::max (1, h), true);
}

const juce::Image& SpaceView::glowOf (juce::Colour c)
{
    // (its colour to 16 steps a channel: a few dozen at most)
    const std::uint32_t key = (static_cast<std::uint32_t> (c.getRed() >> 4) << 8) | (static_cast<std::uint32_t> (c.getGreen() >> 4) << 4)
                            | static_cast<std::uint32_t> (c.getBlue() >> 4);
    for (const auto& one : glows)
        if (one.key == key)
            return one.image;
    if (glows.size() >= 256)  // (the panes' tints and the cooling afterglows: more colours than the clouds')
        glows.clear();
    const auto colour = juce::Colour::fromRGB (static_cast<juce::uint8> ((key >> 8 & 15u) * 17u), static_cast<juce::uint8> ((key >> 4 & 15u) * 17u),
                                               static_cast<juce::uint8> ((key & 15u) * 17u));
    juce::Image image = newImage (24, 24);
    {
        // (its alpha falling away from the middle)
        juce::Graphics g (image);
        juce::ColourGradient r (colour, 12.0f, 12.0f, colour.withAlpha (0.0f), 24.0f, 12.0f, true);
        r.addColour (0.3, colour.withAlpha (0.4f));
        g.setGradientFill (r);
        g.fillEllipse (0.0f, 0.0f, 24.0f, 24.0f);
    }
    glows.push_back ({ key, image });
    return glows.back().image;
}

SpaceView::~SpaceView() = default;

float SpaceView::nextRandom() noexcept
{
    random = random * 1664525u + 1013904223u;
    return static_cast<float> (random >> 8) / 16777216.0f;
}

void SpaceView::setModel (const Model& next)
{
    if (next == model)
        return;
    model = next;
    if (objects.tunedTo != model.keyPcs)
        retuneStrings();  // (the strings drawn at rest too: not only once a frame has stepped)
    // (a cloud no longer shown, an object off: no hover on it)
    if (hover >= 0 && (isObject (hover) ? ! objectOn (hover) : ! shownCloud (hover)))
    {
        hover = -1;
        wake();  // (an object's brightness easing back)
    }
    repaint();
}

void SpaceView::setLight (const std::array<float, maxLayers>& layerLight, float whole_, float attackFlash)
{
    for (std::size_t k = 0; k < light.size(); ++k)
        light[k] = std::isfinite (layerLight[k]) ? std::clamp (layerLight[k], 0.0f, 1.0f) : 0.0f;
    wholeLight = std::isfinite (whole_) ? std::clamp (whole_, 0.0f, 1.0f) : 0.0f;
    flash = std::isfinite (attackFlash) ? std::clamp (attackFlash, 0.0f, 1.0f) : 0.0f;
    bool any = flash > 0.001f || wholeLight > 0.001f;
    for (float l : light)
        any = any || l > 0.001f;
    for (float s : shown)
        any = any || s > 0.001f;
    if (any)
        wake();
}

void SpaceView::setNotes (const gss::NoteMotion* given, int count, double stamp)
{
    count = given != nullptr ? std::clamp (count, 0, maxNotes) : 0;
    std::array<bool, maxNotes> seen {};
    for (int i = 0; i < count; ++i)
    {
        const gss::NoteMotion& m = given[i];
        int slot = -1;
        for (int s = 0; s < maxNotes && slot < 0; ++s)
            if (notes[static_cast<std::size_t> (s)].used && notes[static_cast<std::size_t> (s)].m.serial == m.serial)
                slot = s;
        if (slot < 0)
        {
            // (a new note: a free slot, else the faintest one gone)
            for (int s = 0; s < maxNotes && slot < 0; ++s)
                if (! notes[static_cast<std::size_t> (s)].used)
                    slot = s;
            float faintest = 2.0f;
            if (slot < 0)
                for (int s = 0; s < maxNotes; ++s)
                    if (notes[static_cast<std::size_t> (s)].gone && notes[static_cast<std::size_t> (s)].level < faintest)
                    {
                        faintest = notes[static_cast<std::size_t> (s)].level;
                        slot = s;
                    }
            if (slot < 0)
                continue;
            notes[static_cast<std::size_t> (slot)] = {};
            notes[static_cast<std::size_t> (slot)].used = true;
        }
        Note& n = notes[static_cast<std::size_t> (slot)];
        n.m = m;
        if (! std::isfinite (n.m.seconds))
            n.m.seconds = 0.0;
        n.stamp = std::isfinite (stamp) ? stamp : 0.0;
        n.level = std::isfinite (m.level) ? std::clamp (m.level, 0.0f, 1.0f) : 0.0f;
        n.gone = false;
        seen[static_cast<std::size_t> (slot)] = true;
    }
    bool any = false;
    for (std::size_t s = 0; s < notes.size(); ++s)
    {
        if (notes[s].used && ! seen[s])
            notes[s].gone = true;  // (where it got to: it dies away there)
        any = any || notes[s].used;
    }
    if (any)
        wake();
}

void SpaceView::visibilityChanged()
{
    if (isShowing())
        return;
    cancelDrag();
    // (hidden: dark, nothing running; it lights again as the sound is when it shows)
    light.fill (0.0f);
    shown.fill (0.0f);
    wholeLight = flash = 0.0f;
    notes.fill ({});
    lights.clear();
    moteCount = 0;
    trailCount.fill (0);
    // (the room's objects dark too)
    objects.wellLit = objects.fogLit = 0.0f;
    objects.glow.fill (0.0f);
    objects.ring.fill (0.0f);
    objects.puffCount = 0;
    objects.hot.fill (0.0f);
    hotObject = -1;
    stopTimer();
    lastStep = 0.0;
}

void SpaceView::cancelDrag()
{
    if (dragging < 0)
        return;
    const int which = dragging;
    dragging = -1;
    if (onEnd)
        onEnd (which);
    wake();
    repaint();
}

void SpaceView::setGpu (bool on)
{
    if (on == gpu)
        return;
    gpu = on;
    still = {};
    repaint();
}

void SpaceView::wake()
{
    if (! isTimerRunning() && isShowing())
    {
        lastStep = 0.0;
        startTimerHz (rate);
    }
}

void SpaceView::timerCallback()
{
    if (! isShowing())
    {
        stopTimer();
        return;
    }
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    step (now);
    repaint();
    bool any = dragging >= 0 || moteCount > 0 || ! lights.empty() || flash > 0.001f || wholeLight > 0.001f || objectsMoving()
            || std::abs (objV - (onFx ? 1.0f : 0.12f)) > 0.004f;
    for (int c : trailCount)
        any = any || c > 0;
    for (const auto& n : notes)
        any = any || n.used;
    for (float l : light)
        any = any || l > 0.001f;
    if (! any)
    {
        stopTimer();
        lastStep = 0.0;
        return;
    }
    // The frames a second by what one costs to paint (checked each second): 60 while under
    // about 5 ms, 30 under about 13, else 20 (an average machine's software view stays smooth;
    // the motion is worked out at each frame's own time, so fewer frames only step coarser).
    if (now - rateCheckedAt > 1.0)
    {
        rateCheckedAt = now;
        int next = rate;
        if (rate == 60 && paintMs > 6.0)
            next = 30;
        else if (rate == 30 && paintMs < 4.0)
            next = 60;
        else if (rate == 30 && paintMs > 15.0)
            next = 20;
        else if (rate == 20 && paintMs < 10.0)
            next = 30;
        if (next != rate)
        {
            rate = next;
            startTimerHz (rate);
        }
    }
}

void SpaceView::step (double now)
{
    const float dt = lastStep > 0.0 ? static_cast<float> (std::clamp (now - lastStep, 0.0, 0.1)) : 1.0f / 60.0f;
    lastStep = now;
    clock += dt;
    // Each cloud's light eased: up fast, down slowly (the light dies away with the sound).
    const float up = 1.0f - std::exp (-dt / 0.055f), down = 1.0f - std::exp (-dt / 0.27f);
    for (int k = 0; k < clouds; ++k)
    {
        const float target = k < maxLayers ? (silentOf (k) || k >= model.layers ? 0.0f : light[static_cast<std::size_t> (k)])
                           : k == attacks ? flash : wholeLight;
        float& s = shown[static_cast<std::size_t> (k)];
        s += (target - s) * (target > s ? up : down);
        if (s < 0.002f)
            s = 0.0f;
    }
    // The notes: their time on their clocks, on from when it was taken (at most a quarter
    // second: the sound stopped, they stop); one gone dies away where it got to.
    float strongest = 0.0f;
    for (auto& n : notes)
    {
        if (! n.used)
            continue;
        if (n.gone)
        {
            n.level *= std::exp (-dt / 0.25f);
            if (n.level < 0.003f)
            {
                n = {};
                continue;
            }
        }
        else
            n.at = n.m.seconds + std::clamp (now - n.stamp, 0.0, 0.25);
        strongest = std::max (strongest, n.level);
    }
    // The lights: each cloud's from each note (its share of the cloud's light by its level),
    // where its motion has the cloud now; notes on one point (free: they join one light) one.
    lights.clear();
    for (int which = 0; which < clouds; ++which)
    {
        if (! shownCloud (which) || silentOf (which))
            continue;
        const float lit = lightOf (which);
        if (lit < 0.002f)
            continue;
        bool any = false;
        if (which != attacks && strongest > 0.002f)
            for (int s = 0; s < maxNotes; ++s)
            {
                const Note& n = notes[static_cast<std::size_t> (s)];
                const float share = n.used ? n.level / strongest : 0.0f;
                if (share < 0.01f)
                    continue;
                Light q;
                q.which = which;
                q.note = s;
                q.share = share;
                centreOf (which, noteMotion (s, which), n.at, q.x, q.z);
                q.v = lit * share * (1.0f - 0.45f * q.z);
                bool merged = false;
                for (auto& o : lights)
                    if (o.which == which && std::abs (o.x - q.x) < 0.01f && std::abs (o.z - q.z) < 0.01f)
                    {
                        o.v = std::sqrt (o.v * o.v + q.v * q.v);
                        if (q.share > o.share)
                        {
                            o.note = q.note;
                            o.share = q.share;
                        }
                        merged = true;
                        break;
                    }
                if (! merged)
                    lights.push_back (q);
                any = true;
            }
        if (! any)
        {
            const auto pl = placeOf (which);
            Light q;
            q.which = which;
            q.x = pl.x;
            q.z = pl.z;
            q.v = lit * (1.0f - 0.45f * pl.z);
            lights.push_back (q);
        }
    }
    // Light crowded into one place: each share dimmed by the root of how many share it.
    for (auto& q : lights)
    {
        float s = 0.0f;
        for (const auto& o : lights)
        {
            const float dx = o.x - q.x, dz = 2.0f * (o.z - q.z);
            s += o.v * std::exp (-(dx * dx + dz * dz) / 0.02f);
        }
        q.crowd = 1.0f / std::sqrt (std::max (1.0f, s / std::max (q.v, 1.0e-6f)));
    }
    for (auto& q : lights)
        q.v *= q.crowd;
    std::stable_sort (lights.begin(), lights.end(), [] (const Light& a, const Light& b) { return a.z > b.z; });
    // Where the moving lights have been: the beads they pass keep a little of it (0.8 s).
    const float cool = std::exp (-dt / 0.8f);
    for (int c = 0; c < clouds; ++c)
    {
        auto& trail = trails[static_cast<std::size_t> (c)];
        int& start = trailStart[static_cast<std::size_t> (c)];
        int& count = trailCount[static_cast<std::size_t> (c)];
        for (int i = 0; i < count; ++i)
            trail[static_cast<std::size_t> ((start + i) % maxTrail)].heat *= cool;
        while (count > 0 && trail[static_cast<std::size_t> (start)].heat < 0.01f)
        {
            start = (start + 1) % maxTrail;
            --count;
        }
    }
    for (const auto& q : lights)
    {
        if (q.note < 0 || ! noteMotion (q.note, q.which).movesCloud())
            continue;
        auto& trail = trails[static_cast<std::size_t> (q.which)];
        int& start = trailStart[static_cast<std::size_t> (q.which)];
        int& count = trailCount[static_cast<std::size_t> (q.which)];
        if (count > 0)
        {
            const Trail& last = trail[static_cast<std::size_t> ((start + count - 1) % maxTrail)];
            if (std::hypot (last.x - q.x, last.z - q.z) < 0.006f)
                continue;
        }
        if (count == maxTrail)
        {
            start = (start + 1) % maxTrail;
            --count;
        }
        trail[static_cast<std::size_t> ((start + count) % maxTrail)] = { q.x, q.z, q.v };
        ++count;
    }
    // The motes: each grain's, through its life; gone with its note.
    int kept = 0;
    for (int i = 0; i < moteCount; ++i)
    {
        Mote m = motes[static_cast<std::size_t> (i)];
        m.age += dt;
        m.h = std::max (0.0f, m.h - dt * 0.03f);
        if (m.age >= m.life)
            continue;
        if (m.note >= 0 && (! notes[static_cast<std::size_t> (m.note)].used || notes[static_cast<std::size_t> (m.note)].m.serial != m.serial))
            continue;
        motes[static_cast<std::size_t> (kept++)] = m;
    }
    moteCount = kept;
    // born as its light sounds (before crowding: as many as it sounds), at a point of its cloud
    for (const auto& q : lights)
    {
        float owed = 36.0f * (q.v / std::max (q.crowd, 0.05f)) * dt * (q.which == attacks ? 0.6f : 1.0f);
        const float sv = std::max (placeOf (q.which).spread, 0.018f);
        for (; owed > 0.0f && moteCount < maxMotes; owed -= 1.0f)
        {
            if (nextRandom() >= owed)
                continue;
            Mote m;
            m.which = q.which;
            m.note = q.note;
            m.serial = q.note >= 0 ? notes[static_cast<std::size_t> (q.note)].m.serial : 0;
            const float r = sv * std::sqrt (nextRandom()), th = nextRandom() * twoPi;
            m.u = r * std::cos (th);
            m.w = 0.5f * r * std::sin (th);
            m.h = 1.0f - std::cbrt (nextRandom());
            m.life = 0.45f + 0.9f * nextRandom();
            m.k = 0.55f + 0.9f * nextRandom();
            m.band = nextRandom();
            m.seed = nextRandom();
            motes[static_cast<std::size_t> (moteCount++)] = m;
        }
    }
    // The room's objects: the light each has now (stage 5e); how much they show (the page's).
    stepObjects (dt);
    objV += ((onFx ? 1.0f : 0.12f) - objV) * (1.0f - std::exp (-dt / 0.25f));
}

void SpaceView::resized()
{
    const float w = static_cast<float> (getWidth()), h = static_cast<float> (getHeight());
    cx = w * 0.5f;
    if (const bool wide = w >= 1.5f * h; wide != wideCamera)
    {
        wideCamera = wide;
        still = {};  // (the other camera's picture: laid again)
    }
    if (w >= 1.5f * h)
    {
        // (2026-11-09, docs/art/space_ui.html: the camera for a 1152 x 400 room, at any size that
        // wide: the horizon a quarter down, the near edge of the floor near the bottom)
        eye = 1.1f;
        depth = 4.6f;
        lightHeight = 2.65f;
        cy = h * 0.25f;
        f = (h * 0.89f - cy) * z0 / eye;
    }
    else
    {
        // (2026-11-14, docs/art/spacefx_side.html: beside its controls the room is nearly square.
        // Seen from higher up, so the floor is deep on the screen: its near edge at 88 % of the
        // height and across 94 % of the width, its far edge half way up and half as wide; the
        // lamps hang near the top, the one over the middle of the floor 4 % down.)
        depth = z0;  // (the far edge twice as far away as the near one)
        cy = h * 0.12f;
        const float nearY = std::max (1.0f, h * 0.88f - cy), nearHalf = std::max (1.0f, w * 0.47f);
        f = nearHalf * z0 / roomWidth;
        eye = roomWidth * nearY / nearHalf;
        lightHeight = eye + (cy - h * 0.04f) * 1.5f * z0 / f;
    }
    // (the still part laid again in paint() only once the size is far from its own: not every
    // frame of a page's or a fold's animation)
}

juce::Point<float> SpaceView::worldAt (float wx, float wy, float wz) const
{
    const float z = std::max (0.2f, wz);
    return { cx + f * wx / z, cy + f * (eye - wy) / z };
}

juce::Point<float> SpaceView::floorAt (float x, float z) const
{
    return worldAt (x * roomWidth, 0.0f, z0 + z * depth);
}

juce::Point<float> SpaceView::lampAt (float x, float z) const
{
    return worldAt (x * roomWidth, lightHeight, z0 + z * depth);
}

bool SpaceView::floorOf (juce::Point<float> s, float& x, float& z) const
{
    const float wz = f * eye / std::max (3.0f, s.y - cy);
    x = (s.x - cx) * wz / f / roomWidth;
    z = (wz - z0) / depth;
    return std::isfinite (x) && std::isfinite (z);
}

gss::GrainPlace SpaceView::placeOf (int which) const
{
    if (which == whole)
        return model.all.clean();
    return (which == attacks ? model.attack : model.layer[static_cast<std::size_t> (std::clamp (which, 0, maxLayers - 1))]).clean();
}

gss::GrainMotion SpaceView::motionOf (int which) const
{
    if (which == attacks)
        return {};
    return (which == whole ? model.wholeMotion : model.motion[static_cast<std::size_t> (std::clamp (which, 0, maxLayers - 1))]).used();
}

juce::Colour SpaceView::colourOf (int which) const
{
    if (which == whole)
        return lightColour (0.45f);
    if (which == attacks)
        return daylight;
    return lightColour (gssvis::layerLight (which, std::max (1, model.layers)));
}

float SpaceView::lightOf (int which) const
{
    return shown[static_cast<std::size_t> (std::clamp (which, 0, clouds - 1))];
}

float SpaceView::selK (int which) const noexcept
{
    if (selected < 0 || which == attacks || model.classic || model.layers < 2 || isObject (which))
        return 1.0f;
    if (selected < maxLayers)
        return which == selected ? 1.08f : 0.5f;
    return isObject (selected) ? 0.72f : 1.0f;
}

void SpaceView::setFxPage (bool fx)
{
    if (fx == onFx)
        return;
    onFx = fx;
    hover = -1;
    cancelDrag();
    if (! isShowing())
        objV = fx ? 1.0f : 0.12f;  // (not on the screen: at once)
    wake();
    repaint();
}

void SpaceView::setSelected (int which)
{
    if (which == selected)
        return;
    selected = which;
    wake();
    repaint();
}

bool SpaceView::silentOf (int which) const
{
    return which >= 0 && which < maxLayers && model.silent[static_cast<std::size_t> (which)];
}

bool SpaceView::shownCloud (int which) const
{
    if (model.layers <= 0)
        return false;
    return which == whole ? model.classic : which == attacks ? model.attackOwn : (! model.classic && which >= 0 && which < std::min (model.layers, maxLayers));
}

const gss::GrainMotion& SpaceView::noteMotion (int note, int which) const
{
    static const gss::GrainMotion none;
    if (note < 0 || note >= maxNotes || which == attacks)
        return none;
    const gss::NoteMotion& n = notes[static_cast<std::size_t> (note)].m;
    if (which == whole || n.whole)
        return n.motions[0];
    return n.motions[static_cast<std::size_t> (std::clamp (which, 0, maxLayers - 1))];
}

void SpaceView::centreOf (int which, const gss::GrainMotion& m, double t, float& x, float& z) const
{
    const auto pl = placeOf (which);
    x = pl.x;
    z = pl.z;
    if (! m.movesCloud())
        return;
    float darken = 0.0f;
    gss::placement::moveAt (pl, m, t, 0.0, 0.0, 0.0f, 0.0f, 0.5f, 0.5f, x, z, darken);
}

bool SpaceView::lightPlace (int which, float& x, float& z) const
{
    float best = 0.0f;
    for (const auto& q : lights)
        if (q.which == which && q.v > best)
        {
            best = q.v;
            x = q.x;
            z = q.z;
        }
    return best > 0.0f;
}

juce::Point<float> SpaceView::spotOf (int which) const
{
    const auto p = placeOf (which);
    return floorAt (p.x, p.z);
}

juce::Point<float> SpaceView::ringOf (int which) const
{
    const auto p = placeOf (which);
    const float s = std::max (p.spread, which == whole ? 0.045f : 0.018f);
    return floorAt (p.x, std::max (-0.28f, p.z - 0.5f * s));
}

// The cloud under a point: its ring (the beads round its pool) or its spot (inside it); the
// closest of them, the nearest in the room first where they tie (clouds in one place: the front).
// Where it is placed: the handle stays there while its light moves.
int SpaceView::cloudAt (juce::Point<float> p, bool& onRing) const
{
    onRing = false;
    int best = -1;
    float bestD = 1.0e9f;
    const auto consider = [&] (int which) {
        const auto pl = placeOf (which);
        const float s = std::max (pl.spread, which == whole ? 0.045f : 0.018f);
        // (the ellipse on the floor as the screen shows it: its extents' middle and half sizes; its
        // spot where its centre lands, nearer the back in perspective)
        const auto c = floorAt (pl.x, pl.z);
        const float rx = std::abs (floorAt (pl.x + s, pl.z).x - floorAt (pl.x - s, pl.z).x) * 0.5f;
        // (2026-11-08: the distance from its edge as the screen shows it; the ellipse round its
        // centre's x missed the front of a ring off the middle)
        const float ringD = ringDistance (p, pl.x, pl.z, s), spotD = std::hypot (p.x - c.x, p.y - c.y);
        // (a small ring: its spot within 3 px, the ring a little further out)
        if (ringD < 6.0f && ringD < bestD && (rx > 9.0f || spotD > 3.0f))
        {
            best = which;
            bestD = ringD;
            onRing = true;
        }
        if (spotD < 12.0f && spotD < bestD)
        {
            best = which;
            bestD = spotD;
            onRing = false;
        }
    };
    if (model.layers > 0)
    {
        std::vector<int> order;
        for (int which = 0; which < clouds; ++which)
            if (shownCloud (which))
                order.push_back (which);
        std::stable_sort (order.begin(), order.end(), [this] (int a, int b) { return placeOf (a).z < placeOf (b).z; });
        for (int which : order)
            consider (which);
    }
    return best;
}

void SpaceView::makeStill()
{
    // The haze (soft noise, brighter low down) and the floor's beads (denser near by), once per size.
    const int w = std::max (1, getWidth()), h = std::max (1, getHeight());
    still = newImage (w, h);
    juce::Graphics g (still);
    if (! gpu)
    {
        g.setColour (colours::roomFloor);
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 8.0f);
    }
    juce::ColourGradient haze (colours::haze.withAlpha (static_cast<juce::uint8> (0x00)), 0.0f, cy, colours::haze.withAlpha (static_cast<juce::uint8> (0x0c)), 0.0f, static_cast<float> (h), false);
    g.setGradientFill (haze);
    g.fillRect (0.0f, cy, static_cast<float> (w), static_cast<float> (h) - cy);
    drawArchitecture (g);
    // (2026-11-09, docs/art/space_ui.html) The floor: glass beads set in rows across the room (as
    // the spectrum's bead lines on MAIN), closer together further back, at least 7 px apart on the
    // screen (no scanlines); the rows at its front and back a little brighter; past its sides
    // fading. At one even level (off MAIN no glint).
    std::vector<float> rows;
    for (float z = 0.0f; z < 1.0f;)
    {
        rows.push_back (z);
        const float wz = z0 + z * depth, perZ = f * eye * depth / (wz * wz);  // (screen px per unit of z)
        z += std::max (0.04f, 7.0f / std::max (perZ, 1.0f));
    }
    rows.push_back (1.0f);
    const juce::Colour paper = colours::text;
    int r = 0;
    juce::RectangleList<float> beads;
    for (const float zr : rows)
    {
        ++r;
        const float xl = floorAt (-1.4f, zr).x, xr = floorAt (1.4f, zr).x;
        const int n = std::max (8, juce::roundToInt ((xr - xl) / 3.6f));
        const bool edge = zr == 0.0f || zr == 1.0f;
        // (beads of one row in a few levels: a list each)
        std::array<juce::RectangleList<float>, 4> level;
        for (int i = 0; i <= n; ++i)
        {
            const float x = -1.4f + 2.8f * static_cast<float> (i) / static_cast<float> (n);
            const auto p = floorAt (x, zr);
            if (p.x < 3.0f || p.x > static_cast<float> (w) - 3.0f || p.y < 3.0f || p.y > static_cast<float> (h) - 3.0f)
                continue;
            const float out = std::clamp ((std::abs (x) - 1.0f) / 0.4f, 0.0f, 1.0f);
            const float k = 0.7f + 0.6f * std::abs (std::sin (static_cast<float> (i) * 12.9898f + static_cast<float> (r) * 78.233f));
            const float amb = (edge ? 1.5f : 1.0f) * (1.0f - 0.55f * zr) * (1.0f - 0.8f * out) * k;
            level[static_cast<std::size_t> (std::clamp (static_cast<int> (amb * 2.4f), 0, 3))].addWithoutMerging ({ p.x - 0.6f, p.y - 0.6f, 1.2f, 1.2f });
        }
        for (std::size_t l = 0; l < level.size(); ++l)
            if (! level[l].isEmpty())
            {
                g.setColour (paper.withAlpha (0.085f * (static_cast<float> (l) + 0.5f) / 2.4f));
                g.fillRectList (level[l]);
            }
    }
}

void SpaceView::drawArchitecture (juce::Graphics& g)
{
    // The room's architecture (2026-11-09): a quiet field on the far wall above the floor's back
    // edge, the horizon there a faint line, a low sheen on the floor's middle.
    const auto back = floorAt (0.0f, 1.0f), backL = floorAt (-1.0f, 1.0f), backR = floorAt (1.0f, 1.0f);
    const auto frontL = floorAt (-1.0f, 0.0f), frontR = floorAt (1.0f, 0.0f), front = floorAt (0.0f, 0.0f);
    const juce::Colour warm = colours::warm;
    {
        // (in strips: the field's sides fading in over a fifth of its width each)
        const float x0 = backL.x - 60.0f, width = backR.x - backL.x + 120.0f;
        constexpr int strips = 64;
        for (int i = 0; i < strips; ++i)
        {
            const float u = (static_cast<float> (i) + 0.5f) / strips;
            const float m = std::clamp (std::min (u, 1.0f - u) / 0.18f, 0.0f, 1.0f);
            juce::ColourGradient wall (warm.withAlpha (0.0f), 0.0f, 0.0f, warm.withAlpha (0.05f * m), 0.0f, back.y, false);
            wall.addColour (0.55, warm.withAlpha (0.014f * m));
            g.setGradientFill (wall);
            g.fillRect (x0 + width * static_cast<float> (i) / strips, 0.0f, width / strips + 0.5f, back.y);
        }
    }
    {
        juce::ColourGradient line (warm.withAlpha (0.0f), backL.x - 40.0f, 0.0f, warm.withAlpha (0.0f), backR.x + 40.0f, 0.0f, false);
        line.addColour (0.5, warm.withAlpha (0.11f));
        g.setGradientFill (line);
        g.fillRect (backL.x - 40.0f, std::round (back.y), backR.x - backL.x + 80.0f, 1.0f);
    }
    {
        const float rx = (frontR.x - frontL.x) * 0.62f;
        juce::ColourGradient sheen (warm.withAlpha (0.03f), front.x, front.y, warm.withAlpha (0.0f), front.x + rx, front.y, true);
        g.saveState();
        g.addTransform (juce::AffineTransform::scale (1.0f, 0.22f, front.x, front.y));
        g.setGradientFill (sheen);
        g.fillEllipse (juce::Rectangle<float> (2.0f * rx, 2.0f * rx).withCentre (front));
        g.restoreState();
    }
}

void SpaceView::makeBackdrop()
{
    // The still part with the paths on it, laid again only when a place, a motion or the mouse's
    // cloud changes (one image a frame).
    pathsFor = pathsOf (model);
    pathsHover = hover < clouds ? hover : -1;
    pathsSelected = selected;
    backdrop = still.createCopy();
    juce::Graphics g (backdrop);
    g.reduceClipRegion (getLocalBounds().reduced (1));
    drawPaths (g);
}

void SpaceView::drawPaths (juce::Graphics& g)
{
    // Where each moving cloud goes: one turn of its path in faint beads, brighter under the mouse.
    // Clouds on one path (one place, motion and amount: the stagger only sets them apart along
    // it) draw it once, in their colours mixed.
    struct Path
    {
        int first = 0, count = 0;
        float r = 0.0f, g = 0.0f, b = 0.0f;
        bool hot = false;
    };
    std::array<Path, clouds> shared {};
    int pathCount = 0;
    for (int which = 0; which < clouds; ++which)
    {
        if (which == attacks || ! shownCloud (which) || silentOf (which))
            continue;
        const auto m = motionOf (which);
        if (! m.movesCloud() || periodOf (m) <= 0.0)
            continue;
        const auto pl = placeOf (which);
        Path* same = nullptr;
        for (int i = 0; i < pathCount && same == nullptr; ++i)
        {
            const int o = shared[static_cast<std::size_t> (i)].first;
            const auto om = motionOf (o);
            const auto op = placeOf (o);
            if (om.kind == m.kind && om.amount == m.amount && om.barSec == m.barSec && op.x == pl.x && op.z == pl.z)
                same = &shared[static_cast<std::size_t> (i)];
        }
        if (same == nullptr)
        {
            same = &shared[static_cast<std::size_t> (pathCount++)];
            same->first = which;
        }
        const juce::Colour c = colourOf (which);
        ++same->count;
        same->r += c.getFloatRed();
        same->g += c.getFloatGreen();
        same->b += c.getFloatBlue();
        same->hot = same->hot || hover == which || selected == which;
    }
    for (int s = 0; s < pathCount; ++s)
    {
        const Path& path = shared[static_cast<std::size_t> (s)];
        const auto m = motionOf (path.first);
        const auto pl = placeOf (path.first);
        const double period = periodOf (m);
        const float n1 = static_cast<float> (std::max (1, path.count));
        const juce::Colour c = juce::Colour::fromFloatRGBA (path.r / n1, path.g / n1, path.b / n1, 1.0f).interpolatedWith (ink, 0.5f);
        constexpr int n = 120;
        for (int i = 0; i < n; ++i)
        {
            float x = 0.0f, z = 0.0f, darken = 0.0f;
            gss::placement::moveAt (pl, m, period * i / n, 0.0, 0.0, 0.0f, 0.0f, 0.5f, 0.5f, x, z, darken);
            const auto p = floorAt (x, z);
            const float k = 0.6f + 0.8f * std::abs (std::sin (static_cast<float> (i) * 12.9898f + static_cast<float> (path.first)));
            const auto bead = c.withAlpha (std::clamp ((path.hot ? 0.42f : 0.13f) * k * (1.0f - 0.35f * z), 0.0f, 1.0f));
            const float d = path.hot ? 1.5f : 1.2f;
            const juce::Rectangle<float> r (p.x - d * 0.5f, p.y - d * 0.5f, d, d);
            if (gpuOut != nullptr)
                emitRect (r, bead);
            else if (! overlayOnly)
            {
                g.setColour (bead);
                g.fillRect (r);
            }
        }
    }
}

void SpaceView::emitRect (juce::Rectangle<float> r, juce::Colour c)
{
    // (exportRoom) A small rectangle as the GPU draws it: a long thin one a line, else a bead.
    if (gpuOut == nullptr || c.getFloatAlpha() * emitScale < 0.004f)
        return;
    const gssvis::RoomLight::Colour3 rgb { c.getFloatRed(), c.getFloatGreen(), c.getFloatBlue() };
    const float alpha = c.getFloatAlpha() * emitScale;
    const auto mid = r.getCentre() + gpuAt;
    if (r.getWidth() > 2.5f * r.getHeight())
        gpuOut->lines.push_back ({ { r.getX() + gpuAt.x, mid.y }, { r.getRight() + gpuAt.x, mid.y }, r.getHeight(), rgb, rgb, alpha, alpha, false });
    else if (r.getHeight() > 2.5f * r.getWidth())
        gpuOut->lines.push_back ({ { mid.x, r.getY() + gpuAt.y }, { mid.x, r.getBottom() + gpuAt.y }, r.getWidth(), rgb, rgb, alpha, alpha, false });
    else
        gpuOut->dots.push_back ({ mid.x, mid.y, std::max (r.getWidth(), r.getHeight()), rgb, alpha });
}

void SpaceView::emitRects (const juce::RectangleList<float>& list, juce::Colour c)
{
    for (const auto& r : list)
        emitRect (r, c);
}

void SpaceView::emitLine (juce::Point<float> a, juce::Point<float> b, float width, juce::Colour ca, juce::Colour cb, bool soft)
{
    // (exportRoom) A line, its colour from ca at a to cb at b; soft: in the resin, diffused.
    if (gpuOut == nullptr || std::max (ca.getFloatAlpha(), cb.getFloatAlpha()) * emitScale < 0.004f)
        return;
    gpuOut->lines.push_back ({ a + gpuAt, b + gpuAt, width, { ca.getFloatRed(), ca.getFloatGreen(), ca.getFloatBlue() },
                               { cb.getFloatRed(), cb.getFloatGreen(), cb.getFloatBlue() }, ca.getFloatAlpha() * emitScale, cb.getFloatAlpha() * emitScale, soft });
}

void SpaceView::emitGlow (juce::Point<float> c, float rx, float ry, juce::Colour colour, float level)
{
    // (exportRoom) Soft light round a point, in the resin.
    if (gpuOut == nullptr || level * emitScale < 0.002f)
        return;
    gpuOut->glows.push_back ({ c + gpuAt, std::max (0.5f, rx), std::max (0.5f, ry), { colour.getFloatRed(), colour.getFloatGreen(), colour.getFloatBlue() }, level * emitScale });
}

void SpaceView::drawTrails (juce::Graphics& g)
{
    // Where the moving clouds' light has just been: beads on the floor, cooling.
    for (int c = 0; c < clouds; ++c)
    {
        const int count = trailCount[static_cast<std::size_t> (c)];
        if (count == 0)
            continue;
        const juce::Colour colour = colourOf (c);
        for (int i = 0; i < count; ++i)
        {
            const Trail& t = trails[static_cast<std::size_t> (c)][static_cast<std::size_t> ((trailStart[static_cast<std::size_t> (c)] + i) % maxTrail)];
            if (t.heat < 0.02f)
                continue;
            const auto p = floorAt (t.x, t.z);
            const auto bead = colour.withAlpha (std::clamp (t.heat * 0.55f, 0.0f, 1.0f));
            const juce::Rectangle<float> r (p.x - 0.75f, p.y - 0.75f, 1.5f, 1.5f);
            if (gpuOut != nullptr)
                emitRect (r, bead);
            else if (! overlayOnly)
            {
                g.setColour (bead);
                g.fillRect (r);
            }
        }
    }
}

void SpaceView::drawLight (juce::Graphics& g, float x, float z, float spread, juce::Colour colour, float v, bool sharp)
{
    if (v < 0.01f)
        return;
    const float s = std::max (spread, 0.018f);
    // Its edge on the floor and the light above it.
    constexpr int n = 72;
    std::array<juce::Point<float>, n> ring;
    for (int i = 0; i < n; ++i)
    {
        const float th = static_cast<float> (i) / n * twoPi;
        ring[static_cast<std::size_t> (i)] = floorAt (x + s * std::cos (th), std::max (-0.28f, z + 0.5f * s * std::sin (th)));
    }
    const auto apex = lampAt (x, z);
    const float rx = std::abs (ring[0].x - ring[n / 2].x) * 0.5f, ry = std::abs (ring[n / 4].y - ring[3 * n / 4].y) * 0.5f;
    const juce::Point<float> centre { 0.5f * (ring[0].x + ring[n / 2].x), 0.5f * (ring[n / 4].y + ring[3 * n / 4].y) };  // (its pool's middle on the screen)
    // the haze it lights round itself
    {
        juce::ColourGradient around (colour.withAlpha ((sharp ? 0.05f : 0.085f) * v), centre.x, centre.y - ry, colour.withAlpha (0.0f), centre.x + rx * 1.9f + 30.0f,
                                     centre.y - ry, true);
        g.setGradientFill (around);
        // (bounded: a wide cloud's haze need not cover the whole room again)
        g.fillEllipse (juce::Rectangle<float> (std::min (rx * 3.8f + 60.0f, 640.0f), std::min (ry * 4.4f + (centre.y - apex.y) * 0.6f, 420.0f))
                           .withCentre ({ centre.x, centre.y - ry }));
    }
    // its body: brighter low down
    std::vector<juce::Point<float>> pts;
    pts.reserve (n / 3 + 1);
    for (int i = 0; i < n; i += 3)
        pts.push_back (ring[static_cast<std::size_t> (i)]);
    pts.push_back (apex);
    const auto h = hull (pts);
    juce::Path body;
    for (std::size_t i = 0; i < h.size(); ++i)
        i == 0 ? body.startNewSubPath (h[i]) : body.lineTo (h[i]);
    body.closeSubPath();
    juce::ColourGradient fall (colour.withAlpha (0.0f), 0.0f, std::max (apex.y, -400.0f), colour.withAlpha ((sharp ? 0.03f : 0.055f) * v), 0.0f, centre.y + ry, false);
    fall.addColour (0.55, colour.withAlpha ((sharp ? 0.012f : 0.022f) * v));
    g.setGradientFill (fall);
    g.fillPath (body);
    // its membrane: rays from the source to its edge; its two sides, edge-on, brightest
    juce::ColourGradient rays (colour.withAlpha ((sharp ? 0.03f : 0.012f) * v), 0.0f, std::max (apex.y, -400.0f), colour.withAlpha ((sharp ? 0.16f : 0.08f) * v), 0.0f,
                               centre.y + ry, false);
    g.setGradientFill (rays);
    juce::Path lines;
    for (int i = 0; i < n; i += 4)
    {
        lines.startNewSubPath (apex);
        lines.lineTo (ring[static_cast<std::size_t> (i)]);
    }
    g.strokePath (lines, juce::PathStrokeType (sharp ? 0.6f : 0.8f));
    for (std::size_t i = 0; i < h.size(); ++i)
        if (h[i] == apex)
        {
            const auto a = h[(i + 1) % h.size()], b = h[(i + h.size() - 1) % h.size()];
            juce::ColourGradient side (colour.withAlpha ((sharp ? 0.1f : 0.05f) * v), 0.0f, std::max (apex.y, -400.0f), colour.withAlpha ((sharp ? 0.6f : 0.34f) * v), 0.0f,
                                       centre.y, false);
            g.setGradientFill (side);
            g.drawLine (apex.x, apex.y, a.x, a.y, 1.0f);
            g.drawLine (apex.x, apex.y, b.x, b.y, 1.0f);
        }
    // its pool
    {
        juce::ColourGradient pool (colour.withAlpha ((sharp ? 0.07f : 0.12f) * v), centre.x, centre.y, colour.withAlpha (0.0f), centre.x + std::max (rx, 1.0f) * 1.12f,
                                   centre.y, true);
        pool.addColour (0.7, colour.withAlpha ((sharp ? 0.045f : 0.07f) * v));
        g.saveState();
        g.addTransform (juce::AffineTransform::scale (1.0f, std::max (ry, 0.7f) / std::max (rx, 1.0f), centre.x, centre.y));
        g.setGradientFill (pool);
        g.fillEllipse (juce::Rectangle<float> (std::max (rx, 1.0f) * 2.24f, std::max (rx, 1.0f) * 2.24f).withCentre (centre));
        g.restoreState();
    }
}

void SpaceView::drawRing (juce::Graphics& g, float x, float z, float spread, juce::Colour colour, float alpha, float size)
{
    if (alpha < 0.01f)
        return;
    const float s = std::max (spread, 0.018f);
    if (! cpuDraws() && gpuOut == nullptr)
        return;  // (the GPU's)
    // (beads a pixel or two across: squares, a tenth of an ellipse's cost each in the software view)
    constexpr int n = 24;
    juce::RectangleList<float> beads;
    beads.ensureStorageAllocated (n);
    for (int i = 0; i < n; ++i)
    {
        const float th = static_cast<float> (i) / n * twoPi;
        const auto p = floorAt (x + s * std::cos (th), std::max (-0.28f, z + 0.5f * s * std::sin (th)));
        beads.addWithoutMerging ({ p.x - size * 0.5f, p.y - size * 0.5f, size, size });
    }
    if (gpuOut != nullptr)
    {
        emitRects (beads, colour.withAlpha (std::clamp (alpha, 0.0f, 1.0f)));
        return;
    }
    g.setColour (colour.withAlpha (std::clamp (alpha, 0.0f, 1.0f)));
    g.fillRectList (beads);
}

void SpaceView::drawAnchor (juce::Graphics& g, int which)
{
    if (bare)
        return;  // (the simple mode's picture: nothing to grab, no names)
    // Its ring of beads and its spot where it is placed (always, faint at rest: it is grabbed
    // there), a tungsten one when soloed, grey when silent; lit as much as its light is still
    // there (a light moved away leaves the handle as material).
    const auto pl = placeOf (which);
    const bool silent = silentOf (which), hot = hover == which || dragging == which || selected == which;
    float here = 0.0f;
    for (const auto& q : lights)
        if (q.which == which && std::hypot (q.x - pl.x, q.z - pl.z) < 0.015f)
            here += q.v;
    const bool solo = which < maxLayers && model.solo[static_cast<std::size_t> (which)];
    const juce::Colour colour = silent ? ash : colourOf (which);
    const juce::Colour beadColour = solo ? tungsten : silent ? ash : colour.interpolatedWith (colours::core, 0.2f);
    const float beadAlpha = silent ? 0.35f : ((hot ? 0.85f : 0.28f) + 0.5f * here) * std::min (1.0f, selK (which));
    drawRing (g, pl.x, pl.z, pl.spread, beadColour, beadAlpha, (hot && hoverRing) ? 1.8f : 1.3f);
    const auto spot = floorAt (pl.x, pl.z);
    const auto spotColour = beadColour.withAlpha (silent ? 0.4f : std::clamp (0.5f + 0.5f * std::max (here, hot ? 0.6f : 0.0f), 0.0f, 1.0f));
    if (gpuOut != nullptr)
    {
        emitRect ({ spot.x - 2.0f, spot.y - 2.0f, 4.0f, 4.0f }, spotColour);
        return;  // (its name: the component's)
    }
    if (! overlayOnly)
    {
        g.setColour (spotColour);
        g.fillEllipse (spot.x - 2.0f, spot.y - 2.0f, 4.0f, 4.0f);
    }
    // its name, by its ring
    const float s = std::max (pl.spread, 0.018f);
    const auto right = floorAt (pl.x + s, pl.z);
    g.setFont (uiFont (type::least));
    g.setColour ((silent ? ash : smoke).withAlpha (hot ? 1.0f : 0.8f));
    const juce::String name = which == attacks ? juce::String ("Attacks") : which == whole ? juce::String ("Sound") : juce::String (which + 1);
    g.drawText (name, juce::Rectangle<float> (right.x + 4.0f, right.y - 7.0f, 80.0f, 14.0f), juce::Justification::centredLeft, false);
}

void SpaceView::findMotes()
{
    // Each grain's mote where its motion has it now, up its light's cone; as bright as its cloud
    // sounds and its note's share, through its life (its flow: warmer and dimmer as it darkens
    // it). (drawMotes draws them; exportRoom hands them to the GPU.)
    spots.clear();
    std::array<float, clouds> crowd {}, bestLight {};
    crowd.fill (1.0f);
    float strongest = 0.0f;
    for (const auto& n : notes)
        if (n.used)
            strongest = std::max (strongest, n.level);
    for (const auto& q : lights)
        if (q.v > bestLight[static_cast<std::size_t> (q.which)])
        {
            bestLight[static_cast<std::size_t> (q.which)] = q.v;
            crowd[static_cast<std::size_t> (q.which)] = q.crowd;
        }
    for (int i = 0; i < moteCount; ++i)
    {
        const Mote& m = motes[static_cast<std::size_t> (i)];
        if (m.note >= 0 && (! notes[static_cast<std::size_t> (m.note)].used || notes[static_cast<std::size_t> (m.note)].m.serial != m.serial))
            continue;  // (its slot another note's since the step)
        const auto pl = placeOf (m.which);
        const gss::GrainMotion& mo = noteMotion (m.note, m.which);
        const double t = m.note >= 0 ? notes[static_cast<std::size_t> (m.note)].at : 0.0;
        const float share = m.note >= 0 ? notes[static_cast<std::size_t> (m.note)].level / std::max (strongest, 1.0e-6f) : 1.0f;
        float x = 0.0f, z = 0.0f, dk = 0.0f;
        gss::placement::moveAt (pl, mo, t, m.age, m.life, m.u, m.w, m.band, m.seed, x, z, dk);
        // The well (stage 5e): a grain near it slides towards it over its life (turning a little
        // round it), slower (lower: warmer) and darker (Placement.h's wellPoint and wellFade).
        const float lived = std::clamp (m.age / m.life, 0.0f, 1.0f);
        float pulled = 0.0f;
        if (m.which != attacks)
            if (const float q = wellPull (x, z); q > 0.0f)
            {
                const auto& w = model.well;
                const float k = q * lived, th = 1.2f * k, dx = x - w.x, dz = 2.0f * (z - w.z);
                const float rx = dx * std::cos (th) - dz * std::sin (th), rz = dx * std::sin (th) + dz * std::cos (th);
                x = w.x + rx * (1.0f - k);
                z = w.z + 0.5f * rz * (1.0f - k);
                pulled = q;
            }
        float ccx = pl.x, ccz = pl.z;
        centreOf (m.which, mo, t, ccx, ccz);
        const float bx = x * roomWidth, bz = z0 + z * depth, tx = ccx * roomWidth, tz = z0 + ccz * depth;
        const float wz = bz + (tz - bz) * m.h;
        const auto p = worldAt (bx + (tx - bx) * m.h, lightHeight * m.h, wz);
        const float life = std::sin (pi * std::clamp (m.age / m.life, 0.0f, 1.0f));
        const float v = lightOf (m.which) * std::min (share, 1.0f) * (1.0f - 0.45f * z) * life * life * m.k * (1.0f - 0.75f * dk) * crowd[static_cast<std::size_t> (m.which)]
                      * (m.which == attacks ? 1.0f : 0.9f) * (1.0f - 0.6f * pulled * lived * lived) * selK (m.which);
        if (v < 0.01f)
            continue;
        juce::Colour c = m.which == attacks ? daylight : mo.kind == gss::Motion::spectral ? lightColour (m.band) : colourOf (m.which);
        if (dk > 0.01f)
            c = c.interpolatedWith (ember, 0.6f * dk);
        if (pulled > 0.0f)
            c = c.interpolatedWith (candle, 0.7f * pulled * lived);
        if (m.which != attacks)
            c = tinted (c, x, z);  // (through a pane: its colour)
        const float d = z * (2.0f - z), scale = std::pow (z0 / std::max (wz, 0.5f), 0.8f);
        spots.push_back ({ p, v, d, scale, life, m.k, c });
    }
}

void SpaceView::drawMotes (juce::Graphics& g)
{
    // The motes (findMotes) as glowing points: far ones softer, a few near ones glinting.
    findMotes();
    int stars = 0;
    for (const auto& s : spots)
    {
        const juce::Point<float> p = s.p;
        const float v = s.v, d = s.d, scale = s.scale, r = (2.3f + 2.8f * d) * scale + 1.0f;
        const juce::Colour c = s.c;
        g.setOpacity (std::min (1.0f, v * 0.55f));
        g.drawImage (glowOf (c), juce::Rectangle<float> (p.x - r, p.y - r, 2.0f * r, 2.0f * r));
        const juce::Colour core = c.interpolatedWith (colours::core, 0.45f);
        g.setColour (core.withAlpha (std::clamp (v * (1.0f - 0.62f * d), 0.0f, 1.0f)));
        g.fillRect (p.x - 0.6f, p.y - 0.6f, 1.2f, 1.2f);
        if (stars < 24 && d < 0.55f && s.k > 1.22f && s.life > 0.93f)
        {
            ++stars;
            const float a = std::clamp (v * (1.0f - d) * 0.6f, 0.0f, 1.0f), len = 2.5f + 4.0f * v * scale;
            g.setColour (core.withAlpha (a * 0.5f));
            g.fillRect (p.x - len, p.y - 0.35f, 2.0f * len, 0.7f);
            g.fillRect (p.x - 0.35f, p.y - len, 0.7f, 2.0f * len);
            g.setColour (core.withAlpha (a));
            g.fillRect (p.x - len * 0.4f, p.y - 0.35f, 0.8f * len, 0.7f);
            g.fillRect (p.x - 0.35f, p.y - len * 0.4f, 0.7f, 0.8f * len);
        }
    }
}

void SpaceView::collectDraws()
{
    // The lights as drawn, far to near (the near ones over the far), where the motions have them:
    // lights on one point with one spread as one (Draw).
    draws.clear();
    for (const auto& q : lights)
    {
        const auto pl = placeOf (q.which);
        const float spread = std::max (pl.spread, 0.018f);
        const bool sharp = q.which == attacks;
        Draw* same = nullptr;
        for (auto& o : draws)
            if (o.sharp == sharp && std::abs (o.x - q.x) < 0.01f && std::abs (o.z - q.z) < 0.01f && std::abs (o.spread - spread) < 0.005f)
            {
                same = &o;
                break;
            }
        if (same == nullptr)
        {
            draws.push_back ({});
            same = &draws.back();
            same->x = q.x;
            same->z = q.z;
            same->spread = spread;
            same->sharp = sharp;
        }
        const juce::Colour c = colourOf (q.which);
        const float v = q.v * selK (q.which);
        same->v += v;
        same->r += v * c.getFloatRed();
        same->g += v * c.getFloatGreen();
        same->b += v * c.getFloatBlue();
        same->moved = same->moved || std::hypot (q.x - pl.x, q.z - pl.z) >= 0.015f;
    }
}

gssvis::RoomLight::Cone SpaceView::coneOf (float x, float z, float spread, juce::Colour colour, float v, bool sharp) const
{
    // A light's cone on the screen (as drawLight lays it): its foot round on the floor, its
    // source, the silhouette's sides where they meet the floor.
    gssvis::RoomLight::Cone c;
    const float s = std::max (spread, 0.018f);
    constexpr int n = gssvis::RoomLight::footPoints;
    for (int i = 0; i < n; ++i)
    {
        const float th = static_cast<float> (i) / n * twoPi;
        c.foot[static_cast<std::size_t> (i)] = floorAt (x + s * std::cos (th), std::max (-0.28f, z + 0.5f * s * std::sin (th)));
    }
    c.apex = lampAt (x, z);
    c.rx = std::max (1.0f, std::abs (c.foot[0].x - c.foot[n / 2].x) * 0.5f);
    c.ry = std::max (0.7f, std::abs (c.foot[n / 4].y - c.foot[3 * n / 4].y) * 0.5f);
    c.centre = { 0.5f * (c.foot[0].x + c.foot[n / 2].x), 0.5f * (c.foot[n / 4].y + c.foot[3 * n / 4].y) };
    std::vector<juce::Point<float>> pts (c.foot.begin(), c.foot.end());
    pts.push_back (c.apex);
    const auto h = hull (pts);
    c.sideA = c.sideB = c.centre;
    for (std::size_t i = 0; i < h.size(); ++i)
        if (h[i] == c.apex)
        {
            c.sideA = h[(i + 1) % h.size()];
            c.sideB = h[(i + h.size() - 1) % h.size()];
        }
    c.colour = { colour.getFloatRed(), colour.getFloatGreen(), colour.getFloatBlue() };
    c.level = v;
    c.sharp = sharp;
    return c;
}

void SpaceView::layFloorBeads()
{
    // The floor's beads for the GPU (as makeStill lays them for the software room): rows across
    // the room, closer together further back, at least 7 px apart; the front and back rows
    // brighter; past its sides fading. Positions as shares of the room.
    const int w = std::max (1, getWidth()), h = std::max (1, getHeight());
    auto beads = std::make_shared<std::vector<gssvis::RoomLight::FloorBead>>();
    beads->reserve (6000);
    std::vector<float> rows;
    for (float z = 0.0f; z < 1.0f;)
    {
        rows.push_back (z);
        const float wz = z0 + z * depth, perZ = f * eye * depth / (wz * wz);
        z += std::max (0.04f, 7.0f / std::max (perZ, 1.0f));
    }
    rows.push_back (1.0f);
    std::uint32_t seed = 0x2545f491u;
    const auto rnd = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float> (seed >> 8) / 16777216.0f;
    };
    int r = 0;
    for (const float zr : rows)
    {
        ++r;
        const float xl = floorAt (-1.4f, zr).x, xr = floorAt (1.4f, zr).x;
        const int n = std::max (8, juce::roundToInt ((xr - xl) / 3.6f));
        const bool edge = zr == 0.0f || zr == 1.0f;
        for (int i = 0; i <= n; ++i)
        {
            const float x = -1.4f + 2.8f * static_cast<float> (i) / static_cast<float> (n);
            const auto p = floorAt (x, zr);
            if (p.x < 3.0f || p.x > static_cast<float> (w) - 3.0f || p.y < 3.0f || p.y > static_cast<float> (h) - 3.0f)
                continue;
            const float out = std::clamp ((std::abs (x) - 1.0f) / 0.4f, 0.0f, 1.0f);
            const float k = 0.7f + 0.6f * std::abs (std::sin (static_cast<float> (i) * 12.9898f + static_cast<float> (r) * 78.233f));
            const float amb = (edge ? 1.5f : 1.0f) * (1.0f - 0.55f * zr) * (1.0f - 0.8f * out);
            beads->push_back ({ p.x / static_cast<float> (w), p.y / static_cast<float> (h), k, rnd() * 6.2831853f, std::clamp (amb, 0.0f, 1.5f) });
        }
    }
    floorBeads = beads;
    floorW = w;
    floorH = h;
}

void SpaceView::exportRoom (gssvis::RoomLight& out, juce::Point<float> at)
{
    // (message thread, each of the editor's GPU frames) The room for the GPU renderer: its lights
    // as cones, its motes, its floor's beads, `at` its place in the editor's content.
    out.look = gpuRoom() ? look : 0;
    out.cones.clear();
    out.motes.clear();
    if (out.look == 0)
        return;
    out.area = getLocalBounds().toFloat() + at;
    collectDraws();
    for (const auto& d : draws)
    {
        // (as paint has them: through a pane its colour; in the fog brighter, half as much: on the
        // GPU the light adds up, several cones in the fog would burn out)
        auto c = coneOf (d.x, d.z, d.spread, d.sharp ? d.colour() : tinted (d.colour(), d.x, d.z), std::min (d.v * (d.sharp ? 1.0f : 1.0f + 0.6f * fogSend (d.z)), 2.0f),
                         d.sharp);
        c.apex += at;
        c.centre += at;
        c.sideA += at;
        c.sideB += at;
        for (auto& p : c.foot)
            p += at;
        out.cones.push_back (c);
    }
    const int hot = dragging >= 0 ? dragging : hover;
    if (hot >= 0 && hot < clouds && shownCloud (hot) && ! silentOf (hot))
    {
        // (a cloud under the mouse and dark: a trace of its light where it is placed)
        float x = 0.0f, z = 0.0f;
        if (! lightPlace (hot, x, z))
        {
            const auto pl = placeOf (hot);
            auto c = coneOf (pl.x, pl.z, pl.spread, colourOf (hot), 0.18f * (1.0f - 0.45f * pl.z), hot == attacks);
            c.apex += at;
            c.centre += at;
            c.sideA += at;
            c.sideB += at;
                for (auto& p : c.foot)
                p += at;
            out.cones.push_back (c);
        }
    }
    findMotes();
    out.motes.reserve (spots.size());
    for (const auto& s : spots)
    {
        const float r = (2.3f + 2.8f * s.d) * s.scale + 1.0f;
        out.motes.push_back ({ s.p.x + at.x, s.p.y + at.y, r, s.d, { s.c.getFloatRed(), s.c.getFloatGreen(), s.c.getFloatBlue() }, s.v });
    }
    // The attacks following the clouds: a white flash in each sounding light (as paint draws it).
    if (! model.attackOwn && lightOf (attacks) > 0.01f)
        for (const auto& d : draws)
            if (! d.sharp && d.v > 0.01f)
            {
                const auto c = worldAt (d.x * roomWidth, lightHeight * 0.25f, z0 + d.z * depth);
                out.motes.push_back ({ c.x + at.x, c.y + at.y, 2.0f, 0.0f, { daylight.getFloatRed(), daylight.getFloatGreen(), daylight.getFloatBlue() },
                                       0.7f * lightOf (attacks) * std::min (1.0f, d.v * 2.0f) });
            }
    if (floorBeads == nullptr || floorW != getWidth() || floorH != getHeight())
        layFloorBeads();
    out.floor = floorBeads;
    // (step 2) What lies on the light and the objects, drawn by the same code as the software
    // room's, each element handed over (a 1 x 1 image to draw into: nothing is drawn).
    out.dots.clear();
    out.lines.clear();
    out.glows.clear();
    // (a new scene each frame: room enough at once, not grown bead by bead; FX with every object about 4000)
    out.dots.reserve (4096);
    out.lines.reserve (1024);
    out.glows.reserve (256);
    gpuOut = &out;
    gpuAt = at;
    juce::Image none (juce::Image::ARGB, 1, 1, true, juce::SoftwareImageType());
    {
        juce::Graphics g (none);
        drawPaths (g);
        drawTrails (g);
        if (objectsShownNow() && objV > 0.01f)
        {
            emitScale = std::clamp (objV, 0.0f, 1.0f);
            drawObjectsFloor (g);
            drawFogScatter (g);
            drawObjectsLit (g);
            emitScale = 1.0f;
        }
        for (const auto& d : draws)
            if (d.moved)
                drawRing (g, d.x, d.z, d.spread, d.colour().interpolatedWith (colours::core, 0.2f), std::min (0.85f * d.v, 1.0f), 1.4f);
        for (int which = 0; which < clouds; ++which)
            if (shownCloud (which))
                drawAnchor (g, which);
    }
    gpuOut = nullptr;
}

bool SpaceView::objectsShownNow() const
{
    bool any = model.well.on() || model.room.fog.on() || model.room.strings.on() || hotObject >= 0;
    for (const auto& pane : model.room.panes)
        any = any || pane.on();
    return any;
}

void SpaceView::setRoomLook (int next)
{
    look = next == 0 ? 0 : 1;
    wake();
    repaint();
}

void SpaceView::drawHover (juce::Graphics& g)
{
    const int which = dragging >= 0 ? dragging : hover;
    if (which < 0)
        return;
    if (isObject (which))
    {
        drawObjectHover (g, which);
        return;
    }
    const auto pl = placeOf (which);
    const auto own = which == whole ? model.all : which == attacks ? model.attack : model.layer[static_cast<std::size_t> (which)];
    const juce::String name = which == whole ? "Whole sound" : which == attacks ? "Attacks" : "Layer " + juce::String (which + 1);
    const juce::String dot (juce::CharPointer_UTF8 ("  \xc2\xb7  "));
    const juce::String first = name + dot + "pan " + percent (own.x, true) + dot + "distance " + percent (own.z, which == whole) + dot + "spread " + percent (own.spread, false);
    // (what the place does: Placement.h, at its centre)
    const float level = gss::placement::farDb * pl.z, dark = pl.z * (2.0f - pl.z);
    const double later = gss::placement::delaySeconds (pl.z) * 1000.0;
    const float image = 1.0f - static_cast<float> (1.0 - gss::placement::farWidth) * pl.z;
    const juce::String second = "Level " + juce::String (level, 1) + " dB" + dot + "darker " + juce::String (juce::roundToInt (dark * 100.0f)) + " %" + dot + "later "
                              + juce::String (later, 0) + " ms" + dot + "image " + juce::String (juce::roundToInt (image * 100.0f)) + " %";
    // (how it moves, when it does: its clock as Auto settles it)
    const auto m = motionOf (which);
    juce::String third;
    if (m.on())
    {
        third = "Motion " + juce::String (motionName (m.kind)) + dot + "flow "
              + (m.flow == gss::Flow::fall ? juce::String ("fall") : m.flow == gss::Flow::rise ? juce::String ("rise") : juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x94")))
              + dot + "amount " + percent (m.amount, false);
        if (m.movesCloud())
            third += dot + "clock " + (m.runsFree() ? "free" : "retrig");
    }
    // (what the room's objects take of it where it is placed)
    const juce::String fourth = which == attacks ? juce::String() : objectsOnCloud (pl.x, pl.z);
    const float tall = 32.0f + (third.isEmpty() ? 0.0f : 14.0f) + (fourth.isEmpty() ? 0.0f : 14.0f);
    const auto spot = floorAt (pl.x, pl.z);
    // (as wide as its longest line needs, 2026-11-14: the words larger; no wider than the room)
    const auto font = uiFont (type::least);
    float widest = 0.0f;
    for (const juce::String* said : std::initializer_list<const juce::String*> { &first, &second, &third, &fourth })
        widest = std::max (widest, juce::GlyphArrangement::getStringWidth (font, *said));
    auto box = juce::Rectangle<float> (spot.x + 14.0f, spot.y - 40.0f, std::min (std::max (330.0f, widest + 20.0f), static_cast<float> (getWidth()) - 16.0f), tall);
    if (box.getRight() > static_cast<float> (getWidth()) - 8.0f)
        box.setX (std::max (8.0f, spot.x - 14.0f - box.getWidth()));  // (left of it; in a narrow room, as far left as there is)
    box.setX (std::max (8.0f, std::min (box.getX(), static_cast<float> (getWidth()) - 8.0f - box.getWidth())));
    box.setY (std::clamp (box.getY(), 30.0f, std::max (30.0f, static_cast<float> (getHeight()) - tall - 8.0f)));
    hoverDrawn = { box.getWidth(), widest, box.getRight() };
    g.setColour (colours::scrim.withAlpha (static_cast<juce::uint8> (0xd8)));
    g.fillRoundedRectangle (box, 4.0f);
    g.setFont (font);
    const auto words = box.withTrimmedLeft (8.0f).withTrimmedRight (6.0f);  // (inside the box)
    g.setColour (ink);
    g.drawText (first, words.withHeight (16.0f).translated (0.0f, 1.0f), juce::Justification::centredLeft, true);
    g.setColour (smoke);
    g.drawText (second, words.withTrimmedTop (16.0f).withHeight (14.0f), juce::Justification::centredLeft, true);
    if (third.isNotEmpty())
        g.drawText (third, words.withTrimmedTop (30.0f).withHeight (14.0f), juce::Justification::centredLeft, true);
    if (fourth.isNotEmpty())
        g.drawText (fourth, words.withTrimmedTop (third.isEmpty() ? 30.0f : 44.0f).withHeight (14.0f), juce::Justification::centredLeft, true);
}

void SpaceView::paint (juce::Graphics& g)
{
    if (bare && gpuRoom())
        return;  // (the simple mode's picture, drawn by the GPU: nothing of the software's over it)
    const double began = juce::Time::getMillisecondCounterHiRes();
    // (the images of the kind the renderer draws best: made again when that changes)
    const auto preferred = g.getInternalContext().getPreferredImageTypeForTemporaryImages();
    const bool software = dynamic_cast<const juce::SoftwareImageType*> (preferred.get()) != nullptr;
    if (software != softwareImages || ! imagesChosen)
    {
        softwareImages = software;
        imagesChosen = true;
        still = {};
        backdrop = {};
        glows.clear();
    }
    // (the still part laid again only once its size is far from the room's: stretched meanwhile,
    // the paths drawn on it as they are; at its own size, the two one image)
    if (! still.isValid() || still.getWidth() != getWidth() || std::abs (still.getHeight() - getHeight()) > getHeight() / 8)
    {
        makeStill();
        backdrop = {};
    }
    const auto bounds = getLocalBounds().toFloat();
    const bool ownSize = still.getWidth() == getWidth() && still.getHeight() == getHeight();
    // (2026-11-10) The GPU room: the renderer draws its floor, its lights and its motes (exportRoom);
    // here only what lies on them (the paths, the afterglow, the handles, the words).
    const bool onGpu = gpuRoom();
    overlayOnly = onGpu;  // (the GPU room: only what the GPU does not draw, here)
    if (onGpu)
    {
        g.saveState();
        g.reduceClipRegion (getLocalBounds().reduced (1));
    }
    else
    {
        if (ownSize && (! backdrop.isValid() || ! (pathsFor == pathsOf (model)) || pathsHover != (hover < clouds ? hover : -1) || pathsSelected != selected))
            makeBackdrop();
        if (ownSize)
            g.drawImageAt (backdrop, 0, 0);
        else
            g.drawImage (still, bounds);
        g.saveState();
        g.reduceClipRegion (getLocalBounds().reduced (1));
    }
    // Where the moving clouds go, and where their light has just been.
    if (! ownSize && ! onGpu)
        drawPaths (g);
    drawTrails (g);
    // The room's objects on the floor (the well's dark and spiral, the panes' feet, the strings'
    // line, the fog's depths), the deep lights' haze in the fog; faint on SPACE (2026-11-09: their
    // page is FX).
    const bool anyObject = objectsShownNow();
    const bool layered = anyObject && objV < 0.99f, objectsDrawn = anyObject && objV > 0.01f;
    const auto objectsBegin = [&g, layered, this] {
        if (layered)
            g.beginTransparencyLayer (std::clamp (objV, 0.0f, 1.0f));
    };
    const auto objectsEnd = [&g, layered] {
        if (layered)
            g.endTransparencyLayer();
    };
    // (their floor and the fog's haze drawn together, under the lights: the lights as drawn first)
    // The lights, far to near (the near ones over the far), where the motions have them (lights
    // on one point with one spread as one: Draw); a cloud under the mouse and dark: a trace of its
    // light where it is placed.
    collectDraws();
    if (objectsDrawn)
    {
        objectsBegin();
        drawObjectsFloor (g);
        drawFogScatter (g);  // (the deep lights' haze in the fog, under them)
        objectsEnd();
    }
    for (const auto& d : draws)  // (through a pane: its colour; in the fog: brighter)
        if (! onGpu)
            drawLight (g, d.x, d.z, d.spread, d.sharp ? d.colour() : tinted (d.colour(), d.x, d.z), std::min (d.v * (d.sharp ? 1.0f : 1.0f + 1.2f * fogSend (d.z)), 3.0f),
                   d.sharp);
    const int hot = dragging >= 0 ? dragging : hover;
    if (hot >= 0 && shownCloud (hot) && ! silentOf (hot) && ! onGpu)
    {
        float x = 0.0f, z = 0.0f;
        if (! lightPlace (hot, x, z))
        {
            const auto pl = placeOf (hot);
            drawLight (g, pl.x, pl.z, pl.spread, colourOf (hot), 0.18f * (1.0f - 0.45f * pl.z), hot == attacks);
        }
    }
    // A light gone from its place draws its edge where it has gone (the handle stays).
    for (const auto& d : draws)
        if (d.moved)
            drawRing (g, d.x, d.z, d.spread, d.colour().interpolatedWith (colours::core, 0.2f), std::min (0.85f * d.v, 1.0f), 1.4f);
    // The panes, the strings, the fog's afterglows, lit by the light they have.
    if (objectsDrawn)
    {
        objectsBegin();
        drawObjectsLit (g);
        drawObjectMarks (g);  // (their names: with them, under the handles)
        objectsEnd();
    }
    // The handles, far to near.
    std::vector<int> order;
    for (int which = 0; which < clouds; ++which)
        if (shownCloud (which))
            order.push_back (which);
    std::stable_sort (order.begin(), order.end(), [this] (int a, int b) { return placeOf (a).z > placeOf (b).z; });
    for (int which : order)
        drawAnchor (g, which);
    if (! onGpu)
        drawMotes (g);
    // The attacks following the clouds: a white flash in each sounding light.
    if (! model.attackOwn && lightOf (attacks) > 0.01f && ! onGpu)
        for (const auto& d : draws)
            if (! d.sharp && d.v > 0.01f)
            {
                const auto c = worldAt (d.x * roomWidth, lightHeight * 0.25f, z0 + d.z * depth);
                g.setColour (daylight.withAlpha (0.7f * lightOf (attacks) * std::min (1.0f, d.v * 2.0f)));
                g.fillEllipse (c.x - 1.5f, c.y - 1.5f, 3.0f, 3.0f);
            }
    g.restoreState();
    if (bare)
    {
        // (no words; the software's picture fades into the window at its edges: the GPU's does so itself)
        if (! onGpu)
        {
            const auto b = getLocalBounds().toFloat();
            const juce::Colour ground = colours::background;
            const float side = 0.2f * b.getWidth(), over = 0.25f * b.getHeight(), under = 0.12f * b.getHeight();
            g.setGradientFill (juce::ColourGradient (ground, 0.0f, 0.0f, ground.withAlpha (0.0f), side, 0.0f, false));
            g.fillRect (b.withWidth (side));
            g.setGradientFill (juce::ColourGradient (ground.withAlpha (0.0f), b.getRight() - side, 0.0f, ground, b.getRight(), 0.0f, false));
            g.fillRect (b.withLeft (b.getRight() - side));
            g.setGradientFill (juce::ColourGradient (ground, 0.0f, 0.0f, ground.withAlpha (0.0f), 0.0f, over, false));
            g.fillRect (b.withHeight (over));
            g.setGradientFill (juce::ColourGradient (ground.withAlpha (0.0f), 0.0f, b.getBottom() - under, ground, 0.0f, b.getBottom(), false));
            g.fillRect (b.withTop (b.getBottom() - under));
        }
        return;
    }
    // The frame's words: its title and what it says, the listener and the sides.
    g.setFont (LookAndFeel::capsFont (type::head, true));
    g.setColour (ink);
    g.drawText ("ROOM", juce::Rectangle<float> (16.0f, 8.0f, 60.0f, 16.0f), juce::Justification::centredLeft, false);
    const bool narrow = bounds.getWidth() < 1.5f * bounds.getHeight();
    g.setFont (uiFont (type::least));
    g.setColour (smoke);
    const juce::String dot (juce::CharPointer_UTF8 ("  \xc2\xb7  "));
    const juce::String objectsNow = objectsSaid();
    juce::String title;
    if (onFx)
        title = objectsNow.isEmpty() ? juce::String ("the room empty") : objectsNow;
    else
        title = (model.layers <= 0 ? juce::String ("no sample loaded")
                 : model.classic   ? juce::String ("Classic") + dot + "the whole sound in one cloud"
                                   : juce::String (model.layers) + " layers")
              + (model.layers <= 0 ? juce::String() : dot + (model.attackOwn ? "attacks in their own place" : "attacks with the layers"));
    g.drawText (title, juce::Rectangle<float> (74.0f, 8.0f, std::min (560.0f, bounds.getWidth() - 86.0f), 16.0f), juce::Justification::centredLeft, true);
    g.setFont (uiFont (type::least));
    g.setColour (ash);
    g.drawText (onFx ? juce::String ("Drag an object to move it") + dot + "its ring to size it" + dot + "click a light to select its layer"
                     : juce::String ("Drag a light to move it") + dot + "its ring to spread it" + dot + "click to select" + dot + "Alt-click to solo",
                // (a wide room: at the right of its title's row; beside its controls: along the bottom)
                narrow ? bounds.withTop (bounds.getBottom() - 20.0f).reduced (12.0f, 0.0f) : bounds.withHeight (24.0f).withTrimmedRight (16.0f),
                narrow ? juce::Justification::centred : juce::Justification::centredRight, true);
    const float bottom = bounds.getBottom() - (narrow ? 34.0f : 16.0f);
    g.drawText ("L", juce::Rectangle<float> (60.0f, bottom - 6.0f, 20.0f, 12.0f), juce::Justification::centred, false);
    g.drawText ("R", juce::Rectangle<float> (bounds.getRight() - 80.0f, bottom - 6.0f, 20.0f, 12.0f), juce::Justification::centred, false);
    g.drawText ("Listener", juce::Rectangle<float> (cx - 50.0f, bottom - 6.0f, 100.0f, 12.0f), juce::Justification::centred, false);
    drawHover (g);
    overlayOnly = false;
    // (what a frame costs, eased: the timer's rate follows it)
    const double ms = juce::Time::getMillisecondCounterHiRes() - began;
    if (std::isfinite (ms) && ms >= 0.0)
        paintMs += (std::min (ms, 100.0) - paintMs) * 0.1;
}

void SpaceView::mouseMove (const juce::MouseEvent& e)
{
    bool ring = false;
    const int which = thingAt (e.position, ring);
    if (which != hover || ring != hoverRing)
    {
        hover = which;
        hoverRing = ring;
        setMouseCursor (which < 0                       ? juce::MouseCursor::NormalCursor
                        : onFx && ! isObject (which)    ? juce::MouseCursor::PointingHandCursor
                        : ring                          ? juce::MouseCursor::UpDownLeftRightResizeCursor
                                                        : juce::MouseCursor::DraggingHandCursor);
        wake();  // (an object brightening under the mouse)
        repaint();
    }
}

void SpaceView::mouseExit (const juce::MouseEvent&)
{
    if (hover >= 0 && dragging < 0)
    {
        hover = -1;
        wake();  // (an object's brightness easing back)
        repaint();
    }
}

void SpaceView::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown())
        return;
    cancelDrag();  // (one whose mouse-up never came)
    bool ring = false;
    const int which = thingAt (e.position, ring);
    if (which < 0)
        return;
    // (Alt: a layer's solo; else selected, and grabbed: on FX only an object)
    if (e.mods.isAltDown() && which < maxLayers && ! model.classic)
    {
        if (onSolo)
            onSolo (which);
        return;
    }
    if (onSelect)
        onSelect (which);
    if (onFx && ! isObject (which))
        return;
    dragging = which;
    dragRing = ring;
    dragStart = e.position;
    if (isObject (which))
    {
        objectPlace (which, dragX, dragZ, dragSize);
        grabSpot = objectSpot (which);
    }
    else
    {
        grabSpot = spotOf (which);
        dragFrom = which == whole ? model.all : which == attacks ? model.attack : model.layer[static_cast<std::size_t> (which)];
    }
    if (onBegin)
        onBegin (which);
    wake();
}

void SpaceView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging < 0)
        return;
    if (isObject (dragging))
    {
        // An object: its size as far as the floor point under the mouse is from its centre (x,
        // and z twice); moved, its centre (the strings: their line) where the mouse takes it.
        float x = dragX, z = dragZ, size = dragSize, fx = 0.0f, fz = 0.0f;
        if (dragRing)
        {
            if (floorOf (e.position, fx, fz))
                size = std::clamp (std::sqrt ((fx - dragX) * (fx - dragX) + 4.0f * (fz - dragZ) * (fz - dragZ)), 0.05f, 1.0f);
        }
        else if (floorOf (grabSpot + (e.position - dragStart), fx, fz))
        {
            z = std::clamp (fz, 0.0f, 1.0f);
            if (dragging != stringsObject)
            {
                x = std::clamp (fx, -1.0f, 1.0f);
                if (std::abs (x) < 0.02f)
                    x = 0.0f;  // (the centre line holds it)
            }
        }
        if (onObject)
            onObject (dragging, x, z, size);
        repaint();
        return;
    }
    gss::GrainPlace next = dragFrom;
    const auto acting = placeOf (dragging);
    if (dragRing)
    {
        // Spread: as far as the floor point under the mouse is from its centre (x, and z twice).
        float x = 0.0f, z = 0.0f;
        if (floorOf (e.position, x, z))
        {
            const float r = std::sqrt ((x - acting.x) * (x - acting.x) + 4.0f * (z - acting.z) * (z - acting.z));
            next.spread = std::clamp (r, 0.0f, 1.0f);
        }
    }
    else
    {
        // Moved: its spot where the mouse has taken it on the screen (it stays under the cursor).
        float x = 0.0f, z = 0.0f;
        if (floorOf (grabSpot + (e.position - dragStart), x, z))
        {
            next.x = std::clamp (x, -1.0f, 1.0f);
            next.z = std::clamp (z, 0.0f, 1.0f);
            if (std::abs (next.x) < 0.02f)
                next.x = 0.0f;  // (the centre line holds it)
        }
    }
    if (onPlace)
        onPlace (dragging, next);
    repaint();
}

void SpaceView::mouseUp (const juce::MouseEvent& e)
{
    if (dragging < 0)
        return;
    const int which = dragging;
    dragging = -1;
    if (onEnd)
        onEnd (which);
    mouseMove (e);
}

void SpaceView::mouseDoubleClick (const juce::MouseEvent& e)
{
    bool ring = false;
    const int which = thingAt (e.position, ring);
    if (which < 0)
        return;
    if (isObject (which))
    {
        // An object back where it starts (the parameters' defaults).
        if (! onObject || which == fogObject)
            return;
        float x = 0.0f, z = 0.0f, size = 0.0f;
        if (which == wellObject)
            x = 0.5f, z = 0.5f, size = 0.4f;
        else if (which == stringsObject)
            z = 0.7f;
        else
            x = -0.5f + 0.5f * static_cast<float> (which - paneObject), z = 0.4f, size = 0.3f;
        if (onBegin)
            onBegin (which);
        onObject (which, x, z, size);
        if (onEnd)
            onEnd (which);
        return;
    }
    if (! onPlace || onFx)
        return;  // (on FX a light is only selected)
    if (onBegin)
        onBegin (which);
    onPlace (which, gss::GrainPlace {});
    if (onEnd)
        onEnd (which);
}

} // namespace gssui
