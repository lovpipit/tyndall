#pragma once

// Where the grains and tiles sit in the room (stage 5a; PRODUCT_SPEC §18.3, ARCHITECTURE §12.3,
// §12.4). Each layer's grains form a cloud: its centre left .. right (x) and near .. far (z),
// and how far its grains scatter around it (spread). Every grain (and tile) is born at a point of
// its cloud, drawn uniformly over a disc of radius `spread` (in x; half that in z: the room is
// twice as wide as it is deep), reflected back into the room at its walls. Its point sets:
// - left / right: each of its two channels panned at equal power, the pair as wide as the
//   original image near by and narrower further away (farWidth at the back), moved as a whole
//   towards the side (the image narrows against a wall, so a hard-side grain is all on that
//   side). Collapsing correlated channels onto one point adds up to 3 dB, equal-power panning
//   keeps uncorrelated ones; the matrix is scaled by the fourth root of its gain for correlated
//   channels, so the two cases sit within 1.5 dB of the original either way.
// - level: down to farDb at the back;
// - brightness: a share z (2 - z) of it goes through the dark path's low-pass (darkHz, two
//   poles), the rest unfiltered: from the full band near by to the low-pass at the back;
// - lateness (grains only, not the tiles): up to maxDelaySec at the back, by the cloud's centre
//   (GrainEngine: the grains of one cloud arrive together).
// A centred cloud (all three 0) is not placed at all: the engines then render exactly as before
// stage 5a, and draw no random numbers for it (renders with the defaults stay the same).

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>

namespace gss
{

// How a cloud's grains move while they sound (stage 5b, 2026-11-07; PRODUCT_SPEC §18.3, the
// motions of docs/art/space_page.html the user kept). One motion, one flow, an amount 0..1.
// The cloud moving (heard as movement: its grains all go together):
// - orbit: the cloud circles from its place round a point behind it, left-right and near-far
//   (0.25 .. 0.85 across, a turn in 4 .. 1.5 s);
// - swing: the cloud swings left and right (+-0.35 .. +-1, a 4.8 s period);
// - drift: the cloud drifts slowly to the right and back (0.3 .. 1 across, over 10 s), its grains
//   a little turbulent;
// - breathe: the cloud goes back into the room and comes forward again, once a bar (0.2 .. 0.8
//   deep);
// - swarm: the cloud wanders about, each grain following a little late;
// (their `phase` sets one cloud's apart from another's: layers in turn)
// The grains' own (heard as texture: dozens sound at once, each at another point of its life):
// - bloom: each grain born at the centre, its offset growing over its life (needs a spread);
// - recede: each grain going back into the room over its life (its tail far and dark);
// - approach: each grain coming forward out of the back over its life (its onset far and dark);
//   (2026-11-25, the user: Fade and Rewind heard alike; each grain's own going is the idea, not
//   the cloud's) their grains' envelopes lean with them (envelopePeak): a receding grain loud as
//   it starts, near and bright, its long tail going back and darkening (a reverb's tail); an
//   approaching one swelling out of the dark to its loudest as it arrives (one played backwards),
//   so what each does is heard where it is loud, not under its quiet ends;
// - spectral: each grain to the left or right by its band (low left, high right; the bands placed
//   by the sample's own range, spectralPlace, 2026-11-25);
// and the flow: fall (each grain darker over its life) or rise (darker at first, then brighter).
// (2026-11-07, measured through the plug-in: the first versions moved each grain on its own and
// were hardly heard; the cloud's motions now carry it.)
enum class Motion : std::uint8_t
{
    none,
    orbit,
    swing,
    drift,
    breathe,
    bloom,
    recede,
    approach,
    swarm,
    spectral
};
enum class Flow : std::uint8_t
{
    none,
    fall,
    rise
};
// When a cloud's movement runs (2026-11-08; the user: some with each note, some all the time,
// as it suits): retrig, from the start with each note (every note the same gesture from its
// place); free, running on (the room moving, each note landing where it has got to: the song's
// time while the host plays, so a bounce or playing from a bar repeats it, else its own). Auto,
// by the motion: drift with each note (each note carried off and back), orbit, swing, breathe
// (on the bars) and swarm running on. A sounding note keeps the clock it began with.
enum class MotionClock : std::uint8_t
{
    automatic,
    retrig,
    free
};
struct GrainMotion
{
    Motion kind = Motion::none;
    Flow flow = Flow::none;
    float amount = 0.5f;
    float barSec = 2.4f;  // a bar at the host's tempo (breathe)
    float phase = 0.0f;   // the cloud's own (its movement: clouds apart)
    MotionClock clock = MotionClock::automatic;
    // Where its movement's time was when the voice began: seconds into the note (a restart's
    // voice goes on from where the old one's cloud was), the song's time at the note's start
    // added running free. Set per voice, not a control.
    double clockSec = 0.0;
    // (stage 5d) Its grains heard at the pitch their movement in depth gives them: nearer
    // higher, further lower (Doppler: the room's depth is 25 ms of sound). Every motion that
    // moves in depth; not the spectral one, nor a flow alone.
    bool doppler = false;
    bool on() const noexcept { return kind != Motion::none || flow != Flow::none; }
    bool changesDepth() const noexcept { return kind != Motion::none && kind != Motion::spectral; }
    // The cloud moves (orbit, swing, drift, breathe, swarm), not only its grains.
    bool movesCloud() const noexcept
    {
        return kind == Motion::orbit || kind == Motion::swing || kind == Motion::drift || kind == Motion::breathe || kind == Motion::swarm;
    }
    // (2026-11-25) Where a grain of it is loudest, 0 .. 1 of its life (its envelope leaning with
    // its going: recede early, approach late, by the amount); -1: as the grains' own setting.
    float envelopePeak() const noexcept
    {
        const float a = std::isfinite (amount) ? std::clamp (amount, 0.0f, 1.0f) : 0.5f;
        return kind == Motion::recede ? 0.3f - 0.2f * a : kind == Motion::approach ? 0.7f + 0.2f * a : -1.0f;
    }
    // Its movement running on (free, or auto and not drift), not from each note.
    bool runsFree() const noexcept
    {
        return movesCloud() && (clock == MotionClock::free || (clock == MotionClock::automatic && kind != Motion::drift));
    }
    bool operator== (const GrainMotion&) const = default;
    // Only what it uses: off, the default exactly; the bar only for breathe, the phase and the
    // clocks only for the cloud's movements, auto as it falls (clouds that do not move stay
    // alike, a tempo change touches only breathing ones).
    GrainMotion used() const noexcept
    {
        if (! on())
            return {};
        GrainMotion m = *this;
        m.amount = std::isfinite (amount) ? std::clamp (amount, 0.0f, 1.0f) : 0.5f;
        if (kind != Motion::breathe)
            m.barSec = GrainMotion {}.barSec;
        m.doppler = doppler && changesDepth();
        if (! movesCloud())
        {
            m.phase = 0.0f;
            m.clock = MotionClock::automatic;
            m.clockSec = 0.0;
            return m;
        }
        m.clock = runsFree() ? MotionClock::free : MotionClock::retrig;
        if (! std::isfinite (m.clockSec))
            m.clockSec = 0.0;
        return m;
    }
};

// For display (the SPACE page, 2026-11-08): a sounding note's clouds as its engines move them.
// Each layer's motion as layerMotions gives it to them (its clock as the note settled it, the
// song's time it began at in clockSec), the note's time on their clock (moveAt's t) and its
// level; the places are the controls' (live, as the engines'). Classic: one cloud, motions[0].
struct NoteMotion
{
    static constexpr int maxLayers = 16;
    std::uint64_t serial = 0;  // the note's (each note its own; a restart's voice another)
    double seconds = 0.0;      // into the note on its engines' clock
    float level = 0.0f;        // its envelope (with a restart's crossfade), 0..1
    bool whole = false;
    std::array<GrainMotion, maxLayers> motions {};
    // Its chord (the triad on its degree, pitch classes; -1: none known): the strings and the
    // chord glass light with it (stage 5e's room objects, 2026-11-08).
    std::array<std::int8_t, 8> chord { -1, -1, -1, -1, -1, -1, -1, -1 };  // (2026-11-23: the chord input's, up to maxChordNotes)
};

// Layer k's phase along its cloud's movement by the stagger (0 the layers together .. 1 each a
// golden angle further on: spread round however many there are).
inline float layerPhase (int k, float stagger) noexcept
{
    const float s = std::isfinite (stagger) ? std::clamp (stagger, 0.0f, 1.0f) : 0.0f;
    return s * 2.3999632f * static_cast<float> (std::max (0, k));
}

// The gravity well (stage 5e, 2026-11-08; PRODUCT_SPEC §18.4: one in the room; the user's favourite
// of the third demos): grains born near it slow down over their life (their pitch falling, by the
// end up to 0.45 of their speed, some 14 semitones), slide towards it and fade, as if pulled in;
// grains far from it play on. `amount` how strongly (0: none), its place (x, z as a cloud's) and
// how far it reaches (size, in x units; the room twice as wide as deep).
// Its mode (2026-11-09, ARCHITECTURE §12.15): sink (as above: the old projects'), black hole (a
// pulled grain lives longer, dives up to two octaves, near the centre sticks and flutters) or the
// fall in key (it falls by scale steps). The tiles keep to the sink's sliding and fading.
enum class WellMode : std::uint8_t
{
    sink,
    blackHole,
    fall
};

struct GravityWell
{
    float amount = 0.0f;
    float x = 0.5f, z = 0.5f;
    float size = 0.4f;
    WellMode mode = WellMode::sink;
    bool operator== (const GravityWell&) const = default;
    bool on() const noexcept { return std::isfinite (amount) && amount > 0.0f; }
    GravityWell used() const noexcept
    {
        if (! on())
            return {};
        const auto fit = [] (float v, float lo, float hi, float d) { return std::isfinite (v) ? std::clamp (v, lo, hi) : d; };
        return { fit (amount, 0.0f, 1.0f, 0.0f), fit (x, -1.0f, 1.0f, 0.5f), fit (z, 0.0f, 1.0f, 0.5f), fit (size, 0.05f, 1.0f, 0.4f),
                 mode <= WellMode::fall ? mode : WellMode::sink };
    }
};

struct GrainPlace
{
    float x = 0.0f;       // -1 left .. 1 right
    float z = 0.0f;       // 0 near .. 1 far
    float spread = 0.0f;  // 0 .. 1
    bool operator== (const GrainPlace&) const = default;
    bool centred() const noexcept { return x == 0.0f && z == 0.0f && spread == 0.0f; }
    // In range (anything not finite: centred).
    GrainPlace clean() const noexcept
    {
        const auto fit = [] (float v, float lo, float hi) { return std::isfinite (v) ? std::clamp (v, lo, hi) : 0.0f; };
        return { fit (x, -1.0f, 1.0f), fit (z, 0.0f, 1.0f), fit (spread, 0.0f, 1.0f) };
    }
};

namespace placement
{
constexpr float farDb = -9.0f;
constexpr double maxDelaySec = 0.025;
constexpr double darkHz = 2400.0;
constexpr double farWidth = 0.3;
constexpr double pi = 3.14159265358979323846;

// A point of the cloud from two uniform draws u, v in [0, 1).
inline void point (const GrainPlace& p, double u, double v, float& x, float& z) noexcept
{
    const auto reflect = [] (double a, double lo, double hi) {
        if (a < lo)
            a = 2.0 * lo - a;
        if (a > hi)
            a = 2.0 * hi - a;
        return std::clamp (a, lo, hi);
    };
    const double r = static_cast<double> (p.spread) * std::sqrt (u), angle = 2.0 * pi * v;
    x = static_cast<float> (reflect (p.x + r * std::cos (angle), -1.0, 1.0));
    z = static_cast<float> (reflect (p.z + 0.5 * r * std::sin (angle), 0.0, 1.0));
}

// The amplitude matrix for a point (level included): left out = ll x left in + lr x right in,
// right out = rl x left in + rr x right in; and the dark path's share.
struct Mix
{
    float ll = 1.0f, lr = 0.0f, rl = 0.0f, rr = 1.0f;
    float dark = 0.0f;
};

inline Mix mixAt (float x, float z) noexcept
{
    const double w = 1.0 - (1.0 - farWidth) * z;
    const double s = w * (1.0 - std::abs (static_cast<double> (x)));
    const double tl = (x - s + 1.0) * pi / 4.0, tr = (x + s + 1.0) * pi / 4.0;  // each channel's pan angle
    const double ll = std::cos (tl), rl = std::sin (tl), lr = std::cos (tr), rr = std::sin (tr);
    const double correlated = ((ll + lr) * (ll + lr) + (rl + rr) * (rl + rr)) / 2.0;  // its gain for left = right
    const double scale = std::pow (10.0, farDb * z / 20.0) / std::sqrt (std::sqrt (std::max (correlated, 1e-12)));
    Mix m;
    m.ll = static_cast<float> (ll * scale);
    m.lr = static_cast<float> (lr * scale);
    m.rl = static_cast<float> (rl * scale);
    m.rr = static_cast<float> (rr * scale);
    m.dark = z * (2.0f - z);
    return m;
}

inline double delaySeconds (float z) noexcept { return maxDelaySec * z; }

// The well's pull on a grain born at (x, z): amount x a bell over its distance (z counted double:
// the room is twice as wide as deep), none below 1 % (those play on as they are).
inline float wellPull (const GravityWell& w, float x, float z) noexcept
{
    if (! w.on())
        return 0.0f;
    const float dx = x - w.x, dz = 2.0f * (z - w.z), s = std::max (0.05f, w.size);
    const float q = w.amount * std::exp (-(dx * dx + dz * dz) / (s * s));
    return q >= 0.01f ? std::min (q, 1.0f) : 0.0f;
}
// How far behind its course a pulled grain reads (output samples, at a share f of its life of
// `length`): its rate 1 - 0.55 q f^1.3, integrated.
inline double wellLag (float q, double f, double length) noexcept
{
    f = std::clamp (f, 0.0, 1.0);
    return 0.55 * q * length * std::pow (f, 2.3) / 2.3;
}
// Its point slid towards the well, and its fade.
inline void wellPoint (const GravityWell& w, float q, double f, float& x, float& z) noexcept
{
    const auto k = static_cast<float> (q * std::clamp (f, 0.0, 1.0));
    x += (w.x - x) * k;
    z += (w.z - z) * k;
}
inline float wellFade (float q, double f) noexcept
{
    f = std::clamp (f, 0.0, 1.0);
    return static_cast<float> (1.0 - 0.6 * q * f * f);
}

// The black hole (2026-11-09; prototype proto/run_wild_demo.py black_hole): a pulled grain lives
// 1 + 3q times longer (0.6 s at most), its read slowing to 1 - 0.75 q by its end (f^0.8: early),
// fading 1 - 0.35 q f^2; near the centre (q > 0.5) it sticks for its last quarter: 30 ms of it
// again and again, still slowing, fluttering (sin^2 over each loop: silent where it jumps back).
constexpr double holeLongestSec = 0.6, holeStickFrom = 0.75, holeStickPull = 0.5, holeLoopSec = 0.03;
inline double holeRate (float q, double f) noexcept { return 1.0 - 0.75 * q * std::pow (std::clamp (f, 0.0, 1.0), 0.8); }
// Where (output samples along its own course) it reads at sample k of its life of `length`.
inline double holeRead (float q, double k, double length, double loop) noexcept
{
    const double f = std::clamp (k / std::max (1.0, length), 0.0, 1.0);
    const auto before = [q, length] (double g) { return g * length - 0.75 * q * length * std::pow (g, 1.8) / 1.8; };
    if (q <= holeStickPull || f < holeStickFrom)
        return before (f);
    return before (holeStickFrom) + std::fmod (k - holeStickFrom * length, loop) * holeRate (q, f);
}
// The furthest it reads (for its span).
inline double holeReach (float q, double length, double loop) noexcept
{
    if (q <= holeStickPull)
        return holeRead (q, length, length, loop);
    return holeRead (q, holeStickFrom * length, length, loop) + loop;
}
inline float holeFade (float q, double f) noexcept
{
    f = std::clamp (f, 0.0, 1.0);
    return static_cast<float> (1.0 - 0.35 * q * f * f);
}
inline float holeFlutter (float q, double k, double length, double loop) noexcept
{
    if (q <= holeStickPull || k < holeStickFrom * length)
        return 1.0f;
    const double s = std::sin (pi * std::fmod (k - holeStickFrom * length, loop) / loop);
    return static_cast<float> (s * s);
}
// ... its mean power over its life (window aside), for its energy: the fade's, and a quarter at sin^4's.
inline double holePower (float q) noexcept
{
    const double a = 0.35 * q;
    const double fade = 1.0 - 2.0 * a / 3.0 + a * a / 5.0;
    return fade * (q > holeStickPull ? holeStickFrom + (1.0 - holeStickFrom) * 0.375 : 1.0);
}

// The fall in key (2026-11-09; prototype fall_in_key, by read rate here: no stream per step): a
// pulled grain lives 1 + 3.5q times longer (0.7 s at most) and falls 1 + 6q scale steps (an octave at
// the centre), each sooner than the last, all within 80 % of its life, the lowest held for the
// rest: read at each step's rate (2^(semitones / 12), the note's scale steps down); fading
// 1 - 0.3 q f^2.
constexpr double fallLongestSec = 0.7;
constexpr int fallMostSteps = 7;
inline int fallSteps (float q) noexcept { return std::clamp (static_cast<int> (std::lround (1.0 + 6.0 * q)), 1, fallMostSteps); }
inline double fallEdge (int j, int steps) noexcept { return 0.8 * std::pow (static_cast<double> (j) / (steps + 1), 0.6); }  // (step j's start, share of life)
// Where (output samples along its course) it reads at sample k of its life; rates[j]: step j's read
// rate (1 for j = 0, then 2^(semitones / 12) down), fallMostSteps + 1 of them.
inline double fallRead (float q, double k, double length, const double* rates) noexcept
{
    const int steps = fallSteps (q);
    const double f = std::clamp (k / std::max (1.0, length), 0.0, 1.0);
    double read = 0.0, from = 0.0;
    for (int j = 0; j <= steps; ++j)
    {
        const double to = j < steps ? fallEdge (j + 1, steps) : 2.0;
        const double end = std::min (f, to);
        if (end > from)
            read += (end - from) * rates[j];
        if (f <= to)
            break;
        from = to;
    }
    return read * length;
}
inline float fallFade (float q, double f) noexcept
{
    f = std::clamp (f, 0.0, 1.0);
    return static_cast<float> (1.0 - 0.3 * q * f * f);
}
inline double fallPower (float q) noexcept
{
    const double a = 0.3 * q;
    return 1.0 - 2.0 * a / 3.0 + a * a / 5.0;
}

// The Doppler shift (stage 5d): a moving grain reads where its source was `delaySeconds` of its
// depth ago, against what it read at its birth (depth delay d0 then): its read moves by
// -(d - d0), at most dopplerCap x its age either way (a grain's own motion over a short life
// would bend it by many semitones; this keeps it within about a semitone).
constexpr double dopplerCap = 0.06;
inline double dopplerLag (double d, double d0, double ageSec) noexcept
{
    const double most = dopplerCap * std::max (0.0, ageSec);
    return std::clamp (d - d0, -most, most);
}

// Where a moving grain is: its cloud `centre`, `t` seconds into the note, `age` seconds into its
// own life of `life`, born `u`, `w` from the centre (x and z units), its band's place along
// frequency (0 low .. 1 high: spectral), its own random draw `seed` (0..1). Its point (x, z) and
// how much darker its flow makes it (0..1, on top of its distance's).
inline void moveAt (const GrainPlace& centre, const GrainMotion& m, double t, double age, double life, float u, float w, float band, float seed,
                    float& x, float& z, float& darken) noexcept
{
    const double a = std::clamp (static_cast<double> (std::isfinite (m.amount) ? m.amount : 0.0f), 0.0, 1.0);
    const double f = life > 0.0 ? std::clamp (age / life, 0.0, 1.0) : 0.0;
    double cx = centre.x, cz = centre.z, du = u, dw = w;
    const double twoPi = 2.0 * pi;
    t += m.clockSec;
    switch (m.kind)
    {
        case Motion::orbit:
        {
            // (from its place round a point behind it: the note begins where the cloud was put)
            const double r = 0.25 + 0.6 * a, th = twoPi * t / (4.0 - 2.5 * a) + m.phase;
            cx += r * std::sin (th);
            cz += 0.5 * r * (1.0 - std::cos (th));
            break;
        }
        case Motion::swing:
        {
            const double reach = 0.35 + 0.65 * a, th = twoPi * t / 4.8 + m.phase, s = std::sin (th);
            cx += reach * s;
            cz += 0.15 * reach * s * s;  // (a little further at the sides: round the listener)
            break;
        }
        case Motion::drift:
        {
            const double across = 0.3 + 0.7 * a;
            cx += across * (0.5 - 0.5 * std::cos (twoPi * t / 10.0 + m.phase));
            du += 0.05 * std::sin (f * 9.0 + twoPi * seed);
            dw += 0.035 * std::sin (f * 7.0 + 2.0 * twoPi * seed);
            break;
        }
        case Motion::breathe:
            cz += (0.2 + 0.6 * a) * (0.5 - 0.5 * std::cos (twoPi * t / std::max (0.25, static_cast<double> (m.barSec)) + m.phase));
            break;
        case Motion::bloom:
        {
            const double k = 0.2 + (1.0 + 3.0 * a) * f;
            du *= k;
            dw *= k;
            break;
        }
        case Motion::recede:
            dw += f * (0.5 + 0.5 * a);  // (2026-11-25: as far as the back at its end)
            break;
        case Motion::approach:
            dw += (1.0 - f) * (0.5 + 0.5 * a);
            break;
        case Motion::swarm:
        {
            const double s = t - 0.6 * seed, i = m.phase, wide = 0.2 + 0.6 * a, deep = 0.15 + 0.45 * a;
            cx += wide * (0.7 * std::sin (0.7 * s + i) + 0.3 * std::sin (1.9 * s + 2.0 * i));
            cz += deep * (0.75 * std::sin (0.53 * s + 2.0 * i) + 0.25 * std::sin (1.3 * s + i));
            break;
        }
        case Motion::spectral:
            du = (std::clamp (static_cast<double> (band), 0.0, 1.0) - 0.5) * (0.8 + 1.2 * a) + 0.3 * du;
            break;
        case Motion::none:
            break;
    }
    // (into the room, reflected at its walls as a cloud's points are)
    const auto reflect = [] (double v, double lo, double hi) {
        for (int i = 0; i < 4 && (v < lo || v > hi); ++i)
            v = v < lo ? 2.0 * lo - v : 2.0 * hi - v;
        return std::clamp (v, lo, hi);
    };
    x = static_cast<float> (reflect (cx + du, -1.0, 1.0));
    z = static_cast<float> (reflect (cz + dw, 0.0, 1.0));
    const double flowDark = m.flow == Flow::fall ? f * (0.6 + 0.4 * a) : m.flow == Flow::rise ? (1.0 - f) * (0.6 + 0.4 * a) : 0.0;
    darken = static_cast<float> (std::clamp (flowDark, 0.0, 1.0));
}

// (2026-11-25) A band's place along frequency for the spectral motion: in the sample's own range
// (where 10 % .. 90 % of its power lies, log), so its lows go hard left and its highs hard right;
// no range known: 40 Hz .. 16 kHz as before.
inline float spectralPlace (double hz, float lowHz, float highHz) noexcept
{
    hz = std::max (1.0, hz);
    if (lowHz > 0.0f && highHz >= lowHz)
    {
        // (two octaves at the least, about its middle: a narrow sample not stretched across the room)
        double lo = lowHz, hi = highHz;
        if (hi < 4.0 * lo)
        {
            const double centre = std::sqrt (lo * hi);
            lo = centre / 2.0;
            hi = centre * 2.0;
        }
        return static_cast<float> (std::clamp (std::log (hz / lo) / std::log (hi / lo), 0.0, 1.0));
    }
    return static_cast<float> (std::clamp (std::log (hz / 40.0) / std::log (400.0), 0.0, 1.0));
}

// Its matrix with the flow's darkening added to its distance's (the dark share of what is left).
inline Mix movedMix (float x, float z, float darken) noexcept;

// The dark path's low-pass: two poles, Butterworth (Cytomic's trapezoidal state-variable filter,
// as the voice's), one per channel.
struct DarkFilter
{
    float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    float ic1[2] {}, ic2[2] {};
    void prepare (double sampleRate) noexcept
    {
        const double g = std::tan (pi * std::min (darkHz, 0.45 * sampleRate) / sampleRate), k = std::sqrt (2.0);
        a1 = static_cast<float> (1.0 / (1.0 + g * (g + k)));
        a2 = static_cast<float> (g / (1.0 + g * (g + k)));
        a3 = static_cast<float> (g * g / (1.0 + g * (g + k)));
        reset();
    }
    void reset() noexcept
    {
        ic1[0] = ic1[1] = ic2[0] = ic2[1] = 0.0f;
    }
    float process (int channel, float x) noexcept
    {
        const float v3 = x - ic2[channel];
        const float v1 = a1 * ic1[channel] + a2 * v3;
        const float v2 = ic2[channel] + a2 * ic1[channel] + a3 * v3;
        ic1[channel] = 2.0f * v1 - ic1[channel];
        ic2[channel] = 2.0f * v2 - ic2[channel];
        return v2;
    }
};

// Its response at `hz` (the bilinear transform the filter is, warped at its cutoff): what the
// spectral tiles apply in its place.
inline std::complex<double> darkResponse (double hz, double sampleRate) noexcept
{
    const double g = std::tan (pi * std::min (darkHz, 0.45 * sampleRate) / sampleRate);
    const double t = std::tan (pi * std::clamp (hz, 0.0, 0.4999 * sampleRate) / sampleRate) / g;
    return 1.0 / std::complex<double> (1.0 - t * t, std::sqrt (2.0) * t);
}

inline Mix movedMix (float x, float z, float darken) noexcept
{
    Mix m = mixAt (x, z);
    m.dark = 1.0f - (1.0f - m.dark) * (1.0f - std::clamp (darken, 0.0f, 1.0f));
    return m;
}

// A grain's own random draw from what it is (no draw from its stream's sequence: the grains
// stay as they were, only moving).
inline float seedOf (std::uint64_t a, std::uint64_t b) noexcept
{
    std::uint64_t h = a * 0x9e3779b97f4a7c15ull ^ (b + 0x632be59bd9b4e019ull + (a << 6) + (a >> 2));
    h ^= h >> 31;
    h *= 0xbf58476d1ce4e5b9ull;
    h ^= h >> 29;
    return static_cast<float> (h >> 40) / 16777216.0f;
}

} // namespace placement
} // namespace gss
