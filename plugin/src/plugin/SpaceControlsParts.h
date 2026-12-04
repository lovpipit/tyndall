#pragma once
// SpaceControls' private parts, shared by its source files (SpaceControls.cpp: state, selecting, presets,
// tests; SpaceBuildSpace.cpp: the SPACE pages; SpaceBuildFx.cpp: the FX pages; SpacePanelStrip.cpp: the
// panel and the strip): the presets' and diagrams' helpers, the panel, the strip and its chips.

#include "plugin/SpaceControls.h"
#include "core/engine/SpaceScenes.h"
#include "plugin/Ui.h"
#include "plugin/VisualModel.h"
#include <algorithm>
#include <cmath>

#include <algorithm>
#include <cmath>

namespace gssui
{
namespace spacedetail
{
using Kind = SpaceSelection::Kind;
inline constexpr float twoPi = 6.28318530718f, pi = 3.14159265359f;
// The column beside the room (2026-11-14): its width and height, the rail of chips at its top, the
// title row, where the view's sub-sections begin.
inline constexpr float colW = 576.0f, colH = 606.0f, railH = 62.0f, titleY = 72.0f, bodyTop = 110.0f;
inline constexpr float groupHead = 24.0f, groupGap = 8.0f, groupPad = 4.0f;  // a sub-section's heading, the gap to the next, the gap under a heading
inline const juce::String dotSep (juce::CharPointer_UTF8 (" \xc2\xb7 "));
inline const juce::String minus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));

// The effects (each layer's bays), then the glitches (2026-11-09: on ALL LAYERS' grid only).
inline constexpr int numEffects = 5, numRows = 9;
inline const char* const effectKeys[] { "Stretch", "Strip", "Excite", "Disperse", "Prism", "Ratchet", "Crush", "Zip", "Jump" };
inline const char* const effectNames[] { "Stretch", "Strip", "Excite", "Disperse", "Prism", "Ratchet", "Crush", "Zip", "Jump" };
inline const char* const effectAbout[] { "Its partials pulled apart (bell, metal) or pressed together about its fundamental",
                                  "Skeleton: only its loudest partials left. Shadow: its loudest taken away",
                                  "Harmonics of its strong partials added, only those that land on notes of the key",
                                  "Its frequencies arriving one after another, a strum, from each note",
                                  "Copies of it a chord's steps away in the key, beside it",
                                  "Some grains played again and again, on 1/32 or 1/64 notes",
                                  "Some grains held and kept to few bits: digital grit (in key: folding onto the note's harmonics)",
                                  "Some grains sweeping quickly up or down (in key: running up or down the scale)",
                                  "Some grains taken from up to 1.5 s back in what was just played, anywhere left to right" };
inline const char* const motionNamesUpper[] { "NONE", "ORBIT", "SWING", "DRIFT", "BREATHE", "BLOOM", "RECEDE", "APPROACH", "SWARM", "SPECTRAL" };
inline const char* const motionAbout[] { "Still where it is placed",
                                  "Circles round behind its place",
                                  "Swings left and right",
                                  "Drifts slowly across and back",
                                  "Goes back into the room and comes forward, once a bar",
                                  "Each grain opens outwards from where it is born",
                                  "Each grain goes back into the room as it sounds",
                                  "Each grain comes forward out of the dark at the back",
                                  "Wanders about the room, like a flock",
                                  "Spread by pitch: the lows on the left, the highs on the right" };

inline juce::Colour colourOf (gssvis::Rgb c)
{
    return juce::Colour::fromFloatRGBA (c.r, c.g, c.b, 1.0f);
}

inline juce::String titleCase (juce::String s)
{
    s = s.toLowerCase();
    return s.substring (0, 1).toUpperCase() + s.substring (1);
}

// One turn of a moving cloud's path (seconds; 0: none), as the room's.
inline double periodOf (const gss::GrainMotion& m)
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

// A motion seen from above, small (an aperture's picture): its faint ring, each cloud's path and
// light (one cloud, or every layer's fanned across), or its grains' motes through their lives.
inline void glyph (juce::Graphics& g, float cx, float cy, float rx, float ry, gss::Motion kind, float amount, const std::vector<juce::Colour>& colours, float a,
            float fan, float stagger, float x0c, double t)
{
    {
        juce::RectangleList<float> ring;
        for (int i = 0; i < 44; ++i)
        {
            const float th = static_cast<float> (i) / 44.0f * twoPi;
            ring.addWithoutMerging ({ cx + rx * std::cos (th) - 0.5f, cy + ry * std::sin (th) - 0.5f, 1.0f, 1.0f });
        }
        g.setColour (gssui::colours::dust.withAlpha (0.07f * a));
        g.fillRectList (ring);
    }
    const auto at = [cx, cy, rx, ry] (float x, float z) { return juce::Point<float> (cx + x * rx * 0.9f, cy + ry * 0.85f - z * ry * 1.7f); };
    gss::GrainMotion m;
    m.kind = kind;
    m.amount = std::clamp (amount, 0.0f, 1.0f);
    const int n = static_cast<int> (colours.size());
    for (int k = 0; k < n; ++k)
    {
        const juce::Colour col = colours[static_cast<std::size_t> (k)];
        const float x0 = x0c + (n > 1 ? -fan + 2.0f * fan * static_cast<float> (k) / static_cast<float> (n - 1) : 0.0f);
        const float R = n > 1 ? 2.1f : 3.0f;
        m.phase = gss::layerPhase (k, stagger);
        float x = 0.0f, z = 0.0f, dk = 0.0f;
        if (m.movesCloud())
        {
            const double period = periodOf (m) > 0.0 ? periodOf (m) : 4.0;
            juce::RectangleList<float> path;
            for (int i = 0; i < 40; ++i)
            {
                gss::placement::moveAt ({ x0, 0.28f, 0.0f }, m, period * i / 40.0, 0.0, 0.0, 0.0f, 0.0f, 0.5f, 0.5f, x, z, dk);
                const auto p = at (x, z);
                path.addWithoutMerging ({ p.x - 0.5f, p.y - 0.5f, 1.0f, 1.0f });
            }
            g.setColour (col.withAlpha ((n > 1 ? 0.1f : 0.22f) * a));
            g.fillRectList (path);
            gss::placement::moveAt ({ x0, 0.28f, 0.0f }, m, t, 0.0, 0.0, 0.0f, 0.0f, 0.5f, 0.5f, x, z, dk);
            mat::glow (g, at (x, z), col, a, R + 0.6f);
        }
        else if (kind == gss::Motion::none)
            mat::glow (g, at (x0, 0.3f), col, a * (0.75f + 0.25f * std::sin (static_cast<float> (t) * 2.0f + static_cast<float> (k))), R);
        else
        {
            const int motes = n > 1 ? 3 : 7;
            for (int j = 0; j < motes; ++j)
            {
                constexpr double life = 1.5;
                const double ph = std::fmod (t / life + static_cast<double> (j) / motes + k * 0.17, 1.0);
                const float seed = std::fmod (static_cast<float> (j) * 0.618f + static_cast<float> (k) * 0.37f, 1.0f);
                const float u = 0.1f * std::cos (seed * twoPi), w = 0.05f * std::sin (seed * twoPi);
                const float band = n > 1 ? (static_cast<float> (k) + 0.5f) / static_cast<float> (n) : (static_cast<float> (j) + 0.5f) / motes;
                gss::placement::moveAt ({ x0, kind == gss::Motion::approach ? 0.2f : 0.32f, 0.0f }, m, t, ph * life, life, u, w, band, seed, x, z, dk);
                const juce::Colour c = kind == gss::Motion::spectral ? colourOf (gssvis::lightAt (band)) : col;
                mat::glow (g, at (x, z), c, a * std::sin (pi * static_cast<float> (ph)) * (n > 1 ? 0.8f : 0.95f), n > 1 ? 1.8f : 2.2f);
            }
        }
    }
}

// A preset's card: its name and what it is at its foot (its picture above them).
inline void cardWords (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& name, const juce::String& about, bool on, bool hot)
{
    g.setFont (uiFont (type::name));
    g.setColour (on || hot ? mat::paper : mat::value);
    g.drawText (name, juce::Rectangle<float> (r.getX() + 14.0f, r.getBottom() - 52.0f, r.getWidth() - 28.0f, 14.0f), juce::Justification::centredLeft, false);
    g.setFont (uiFont (type::least));
    g.setColour (on ? mat::smoke : mat::ash);
    g.drawFittedText (about, juce::Rectangle<float> (r.getX() + 14.0f, r.getBottom() - 35.0f, r.getWidth() - 28.0f, 28.0f).toNearestInt(), juce::Justification::topLeft, 2, 0.9f);
}

inline void star (juce::Graphics& g, juce::Point<float> at, float a, juce::Colour c, float len)
{
    juce::ColourGradient h (c.withAlpha (0.0f), at.x - len, at.y, c.withAlpha (0.0f), at.x + len, at.y, false);
    h.addColour (0.5, c.withAlpha (a));
    g.setGradientFill (h);
    g.fillRect (at.x - len, at.y - 0.4f, 2.0f * len, 0.8f);
    juce::ColourGradient v (c.withAlpha (0.0f), at.x, at.y - len, c.withAlpha (0.0f), at.x, at.y + len, false);
    v.addColour (0.5, c.withAlpha (a));
    g.setGradientFill (v);
    g.fillRect (at.x - 0.4f, at.y - len, 0.8f, 2.0f * len);
    g.setColour (c.withAlpha (a));
    g.fillRect (at.x - 1.0f, at.y - 1.0f, 2.0f, 2.0f);
}

// ---- the FX bays' little diagrams (a strip of the partials over the key, the bands' strum, the
// prism's copies)
inline constexpr float partialsOf[] { 1.0f, 0.55f, 0.72f, 0.34f, 0.44f, 0.22f, 0.3f, 0.15f, 0.21f, 0.12f, 0.1f, 0.08f };
inline constexpr int keySteps[] { 0, 2, 4, 5, 7, 9, 11 };
inline constexpr float span = 44.0f;  // semitones across

inline bool inKey (int st)
{
    const int pc = ((st % 12) + 12) % 12;
    return std::find (std::begin (keySteps), std::end (keySteps), pc) != std::end (keySteps);
}
inline float fx2x (float st, float x, float w)
{
    return x + 8.0f + (w - 16.0f) * std::clamp (st / span, 0.0f, 1.0f);
}
inline float snapKey (float st)
{
    float best = st, bd = 99.0f;
    for (int o = -1; o <= 5; ++o)
        for (int k : keySteps)
        {
            const float c = static_cast<float> (o * 12 + k), d = std::abs (c - st);
            if (d < bd)
            {
                bd = d;
                best = c;
            }
        }
    return best;
}
inline void keyTicks (juce::Graphics& g, float x, float y, float w, float h, float a)
{
    for (int st = 0; st <= static_cast<int> (span); ++st)
    {
        if (! inKey (st))
            continue;
        const float X = fx2x (static_cast<float> (st), x, w);
        juce::RectangleList<float> dots;
        for (float yy = y + 6.0f; yy < y + h - 6.0f; yy += 3.0f)
            dots.addWithoutMerging ({ X - 0.5f, yy, 1.0f, 1.0f });
        g.setColour (gssui::colours::dust.withAlpha ((st % 12 == 0 ? 0.1f : 0.045f) * a));
        g.fillRectList (dots);
    }
}
inline void partial (juce::Graphics& g, float X, float y, float h, float amp, juce::Colour col, float a)
{
    if (a < 0.01f)
        return;
    const float base = y + h - 8.0f, tip = base - amp * (h - 18.0f);
    g.setGradientFill (juce::ColourGradient (col.withAlpha (0.95f * a), 0.0f, tip, col.withAlpha (0.18f * a), 0.0f, base, false));
    g.fillRect (X - 0.7f, tip, 1.4f, base - tip);
    mat::glow (g, { X, tip }, col, 0.85f * a, 2.6f);
}
inline void ghost (juce::Graphics& g, float X, float y, float h, float amp, float a)
{
    const float base = y + h - 8.0f, tip = base - amp * (h - 18.0f);
    juce::RectangleList<float> dots;
    for (float yy = tip; yy < base; yy += 3.0f)
        dots.addWithoutMerging ({ X - 0.5f, yy, 1.0f, 1.2f });
    g.setColour (gssui::colours::dust.withAlpha (0.13f * a));
    g.fillRectList (dots);
}
inline float shimmer (int n, double t)
{
    return 0.92f + 0.08f * std::sin (static_cast<float> (t) * 3.1f + static_cast<float> (n) * 1.7f);
}

struct Prism
{
    const char* shortName;
    std::array<int, 3> steps;
    int count;
};
inline constexpr Prism prisms[] { { "", { 0, 0, 0 }, 0 },          { "3 \xc2\xb7 5", { 4, 7, 0 }, 2 },  { "5 \xc2\xb7 8", { 7, 12, 0 }, 2 },
                           { "3 \xc2\xb7 8", { 4, 12, 0 }, 2 }, { "8\xe2\x86\x93 \xc2\xb7 5", { -12, 7, 0 }, 2 }, { "3 \xc2\xb7 5 \xc2\xb7 8", { 4, 7, 12 }, 3 },
                           { "Chord", { 4, 7, 12 }, 3 } };  // (2026-11-23: the chord input's; drawn as its fallback, the triad and octave)

// The sound presets (the effects of every layer or one): name, what, and their settings over the
// defaults (all off).
struct SoundPreset
{
    const char* name;
    const char* about;
    std::vector<std::pair<const char*, float>> set;  // (suffix, value)
};
inline const std::vector<SoundPreset>& soundPresets()
{
    static const std::vector<SoundPreset> list {
        { "Clear", "All off", {} },
        { "Bell", "Stretch \xc2\xb7 Excite", { { "StretchOn", 1.0f }, { "Stretch", 45.0f }, { "StretchMode", 0.0f }, { "ExciteOn", 1.0f }, { "Excite", 30.0f } } },
        { "Glass", "Skeleton \xc2\xb7 Excite", { { "StripOn", 1.0f }, { "Strip", 1.0f }, { "StripAmount", 60.0f }, { "ExciteOn", 1.0f }, { "Excite", 55.0f } } },
        { "Ghost", "Shadow \xc2\xb7 Disperse",
          { { "StripOn", 1.0f }, { "Strip", 2.0f }, { "StripAmount", 70.0f }, { "DisperseOn", 1.0f }, { "Disperse", 120.0f }, { "DisperseOrder", 0.0f } } },
        { "Metal", "Stretch free \xc2\xb7 Skeleton",
          { { "StretchOn", 1.0f }, { "Stretch", 70.0f }, { "StretchMode", 1.0f }, { "StripOn", 1.0f }, { "Strip", 1.0f }, { "StripAmount", 30.0f } } },
        { "Harp", "Strummed upwards", { { "DisperseOn", 1.0f }, { "Disperse", 180.0f }, { "DisperseOrder", 1.0f } } },
        { "Cascade", "Falling strum \xc2\xb7 5th + 8ve",
          { { "DisperseOn", 1.0f }, { "Disperse", 260.0f }, { "DisperseOrder", 2.0f }, { "PrismOn", 1.0f }, { "Prism", 2.0f }, { "PrismWidth", 60.0f }, { "PrismAmount", 40.0f } } },
        { "Choir", "A chord round it",
          { { "PrismOn", 1.0f }, { "Prism", 5.0f }, { "PrismWidth", 70.0f }, { "PrismAmount", 55.0f }, { "StretchOn", 1.0f }, { "Stretch", -12.0f }, { "StretchMode", 0.0f } } },
    };
    return list;
}
// The effects' parameters (their suffixes) and their defaults (a sound preset starts from them).
inline const std::vector<std::pair<const char*, float>>& effectDefaults()
{
    static const std::vector<std::pair<const char*, float>> list {
        { "StretchOn", 0.0f }, { "Stretch", 40.0f },      { "StretchMode", 0.0f },   { "StripOn", 0.0f },    { "Strip", 1.0f },
        { "StripAmount", 50.0f }, { "ExciteOn", 0.0f },   { "Excite", 40.0f }, { "ExciteMode", 0.0f },       { "DisperseOn", 0.0f }, { "Disperse", 120.0f },
        { "DisperseOrder", 0.0f }, { "PrismOn", 0.0f },   { "Prism", 1.0f },         { "PrismWidth", 50.0f }, { "PrismAmount", 50.0f },
        // (2026-11-09) the glitches
        { "RatchetOn", 0.0f }, { "Ratchet", 30.0f }, { "CrushOn", 0.0f }, { "Crush", 40.0f }, { "CrushMode", 0.0f },
        { "ZipOn", 0.0f },     { "Zip", 45.0f },     { "ZipMode", 0.0f }, { "JumpOn", 0.0f }, { "Jump", 35.0f },
    };
    return list;
}
// The room presets: name, what, their objects (every object off first).
struct RoomPreset
{
    const char* name;
    const char* about;
    std::vector<std::pair<const char*, float>> set;  // (id, value)
};
inline const std::vector<RoomPreset>& roomPresets()
{
    static const std::vector<RoomPreset> list {
        { "Empty", "No objects", {} },
        { "Mist", "Fog, long, in key", { { "fogOn", 1.0f }, { "fogAmount", 70.0f }, { "fogTail", 75.0f }, { "fogInKey", 60.0f } } },
        { "Chapel", "Fog \xc2\xb7 strings on the chord",
          { { "fogOn", 1.0f }, { "fogAmount", 50.0f }, { "fogTail", 80.0f }, { "stringsOn", 1.0f }, { "stringsAmount", 60.0f }, { "stringsTuning", 1.0f },
            { "stringsDistance", 60.0f }, { "stringsDecay", 60.0f } } },
        { "Harp room", "Strings in the key",
          { { "stringsOn", 1.0f }, { "stringsAmount", 85.0f }, { "stringsTuning", 0.0f }, { "stringsDistance", 42.0f }, { "stringsDecay", 70.0f } } },
        { "Stained glass", "Three vowels across",
          { { "glass1On", 1.0f }, { "glass1Amount", 85.0f }, { "glass1Type", 0.0f }, { "glass1Colour", 3.0f }, { "glass1X", -60.0f }, { "glass1Distance", 35.0f }, { "glass1Size", 32.0f },
            { "glass2On", 1.0f }, { "glass2Amount", 85.0f }, { "glass2Type", 0.0f }, { "glass2Colour", 0.0f }, { "glass2X", 0.0f }, { "glass2Distance", 35.0f }, { "glass2Size", 32.0f },
            { "glass3On", 1.0f }, { "glass3Amount", 85.0f }, { "glass3Type", 0.0f }, { "glass3Colour", 2.0f }, { "glass3X", 60.0f }, { "glass3Distance", 35.0f }, { "glass3Size", 32.0f } } },
        { "Black hole", "A deep well in fog",
          { { "wellOn", 1.0f }, { "wellAmount", 90.0f }, { "wellMode", 1.0f }, { "wellX", 0.0f }, { "wellDistance", 50.0f }, { "wellSize", 50.0f }, { "fogOn", 1.0f },
            { "fogAmount", 40.0f } } },
        // (2026-11-09) the other kinds of glass, the fall
        { "Glitch room", "Shattered and shifted glass",
          { { "glass1On", 1.0f }, { "glass1Amount", 90.0f }, { "glass1Type", 3.0f }, { "glass1Tone", 60.0f }, { "glass1X", -55.0f }, { "glass1Distance", 30.0f },
            { "glass1Size", 40.0f }, { "glass2On", 1.0f }, { "glass2Amount", 90.0f }, { "glass2Type", 4.0f }, { "glass2Shift", 170.0f }, { "glass2ShiftMode", 1.0f }, { "glass2Tuning", 0.0f },
            { "glass2X", 55.0f }, { "glass2Distance", 30.0f }, { "glass2Size", 40.0f } } },
        { "Falling", "The well's fall in key",
          { { "wellOn", 1.0f }, { "wellAmount", 85.0f }, { "wellMode", 2.0f }, { "wellX", 0.0f }, { "wellDistance", 30.0f }, { "wellSize", 60.0f } } },
    };
    return list;
}
inline const char* const objectSwitches[] { "wellOn", "fogOn", "stringsOn", "glass1On", "glass2On", "glass3On" };
inline const char* const roomIds[] { "wellOn", "wellAmount", "wellMode", "wellX", "wellDistance", "wellSize", "fogOn", "fogAmount", "fogTail", "fogInKey", "fogTuning", "stringsOn", "stringsAmount",
                              "stringsDistance", "stringsTuning", "stringsDecay" };
} // namespace spacedetail
using namespace spacedetail;

// ---------------------------------------------------------------------------------------------- the panel
class SpaceControls::Panel final : public juce::Component
{
public:
    Panel();
    ~Panel() override;
    struct Mat
    {
        enum class Is
        {
            well,
            bay,
            aperture
        } is = Is::well;
        juce::Rectangle<float> r;
        float radius = 10.0f;
        std::function<float()> lit;
        std::function<juce::Colour()> colour;
    };
    struct Sect
    {
        juce::Rectangle<float> row;
        juce::String label, right;
    };
    struct Painter
    {
        juce::Rectangle<float> area;
        std::function<void (juce::Graphics&)> paint;
        bool animated = false;
        std::function<juce::String()> state;
        juce::String said;
    };
    std::vector<Mat> mats;
    std::vector<Sect> sects;
    std::vector<Words> words;
    std::vector<Painter> painters;
    std::vector<std::unique_ptr<Widget>> widgets;
    std::vector<std::pair<juce::String, Widget*>> named;
    // A sub-section (the column's): a panel of its own, built in its own numbers, set under its
    // heading and cut to its height by its holder; folded: not shown.
    struct Group
    {
        juce::String id, label, note;
        std::function<juce::String()> summary;
        juce::Rectangle<float> from;
        bool wanted = true;
        std::unique_ptr<juce::Component> holder;
        std::unique_ptr<Panel> body;
    };
    std::vector<Group> groups;
    // A control by its name, here or in a sub-section (null: none); the names of those shown.
    Widget* find (const juce::String& name) const;
    void names (juce::StringArray& out) const;

    template <typename W, typename... A>
    W& add (const juce::String& name, A&&... args)
    {
        auto w = std::make_unique<W> (std::forward<A> (args)...);
        auto& r = *w;
        addAndMakeVisible (r);
        if (name.isNotEmpty())
            named.emplace_back (name, &r);
        widgets.push_back (std::move (w));
        return r;
    }
    Words& text (juce::Rectangle<float> area, juce::Font font, juce::Colour colour, std::function<juce::String()> what,
                 juce::Justification j = juce::Justification::topLeft, bool wrap = false);
    void clear();
    void paint (juce::Graphics& g) override;
    void tick (double now, bool animate, bool states);

private:
    juce::String matsSaid;
};

// ---------------------------------------------------------------------------------------------- the strip
struct SpaceControls::Chip
{
    Kind kind = Kind::all;
    int layer = 0;
    juce::Rectangle<float> r;  // (the strip's own px)
};
class SpaceControls::Strip final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit Strip (SpaceControls& o) : owner (o) { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    std::vector<Chip> chips;
    std::vector<float> seps;
    int hover = -1, hoverPart = 0;  // (0 the chip, 1 its M, 2 its S, 3 its switch)

    void layout();

    juce::String nameOf (const Chip& c) const;
    bool selected (const Chip& c) const;
    bool off (const Chip& c) const;
    // A layer's chip with room on it (six layers or fewer) has its M and S at its right: a stroke
    // across them mutes or solos several. Narrower (2026-11-14, the column: up to 16 in one row):
    // its light and number only; its Mute and Solo are in its title row.
    static bool compact (const Chip& c) { return c.kind == Kind::layer && c.r.getWidth() < 70.0f; }
    juce::Rectangle<float> muteArea (const Chip& c) const
    {
        return compact (c) ? juce::Rectangle<float>() : juce::Rectangle<float> (c.r.getRight() - 38.0f, c.r.getY() + 4.0f, 17.0f, 18.0f);
    }
    juce::Rectangle<float> soloArea (const Chip& c) const
    {
        return compact (c) ? juce::Rectangle<float>() : juce::Rectangle<float> (c.r.getRight() - 20.0f, c.r.getY() + 4.0f, 17.0f, 18.0f);
    }
    juce::Rectangle<float> powerArea (const Chip& c) const { return { c.r.getX() + 1.0f, c.r.getY() + 1.0f, 22.0f, 24.0f }; }
    static bool isObject (Kind k) { return k == Kind::well || k == Kind::fog || k == Kind::strings || k == Kind::glass; }

    float lampOf (const Chip& c) const;

    juce::String state() const;
    void tick();

    void paint (juce::Graphics& g) override;

    int chipAt (juce::Point<float> p, int& part) const;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override;
    // A stroke (2026-11-10): pressed on a layer's M or S it switches; dragged on across the other
    // layers' they take the state it took. (A release without a press, the tests': a click.)
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;

private:
    SpaceControls& owner;
    juce::String said;
    int strokePart = 0;  // (0 none, 1 the mutes, 2 the solos)
    bool strokeTarget = false;
    float strokeLast = 0.0f;
};
} // namespace gssui
