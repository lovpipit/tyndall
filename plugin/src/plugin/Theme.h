#pragma once

// The interface's colours, in one table (2026-11-13; docs/UI_PLAN.md, decision 16: the colours in
// one place before the light look is made). Every colour the software look draws with is a role
// here: its name, and its colour in the dark look. What draws names the role (colours::text,
// mat::tungsten), and the role is read from the theme in use each time it is used, so a change of
// theme shows in the next paint with nothing else to tell. (The GPU's pictures have their own
// colours, in their shaders and in VisualModel's light: not here yet.)

#include <juce_graphics/juce_graphics.h>

#include <array>

namespace gssui
{

// X (name, the dark look's ARGB, the light look's). ART_DIRECTION §4: the dark of the space, the
// smoke and paper of the text, light the only colour. The light look (2026-11-14,
// docs/art/main_compact.html, the user's: "black, dark particles"): warm plaster, what is cut in
// darker, what is cast out milk resin; what is light in the dark look is ink.
#define GSS_THEME_ROLES(X) \
    /* the space, and the panels in it */ \
    X (background, 0xff09090b, 0xffe6e3dd) \
    X (panel, 0xff0e0e11, 0xffdedbd5) \
    X (panelEdge, 0xff19191d, 0xffc9c5be) \
    /* what is written, from the paper down to what is off (2026-11-14, docs/art/main_compact.html: \
       the greys lifted to be read on a laptop: a name was 8e8a84, what is not chosen 4a4845) */ \
    X (text, 0xffe9e6e1, 0xff1d1b19) \
    X (value, 0xffc9c5be, 0xff34312d) \
    X (sect, 0xffb9b5ae, 0xff45413c) \
    X (dim, 0xffa9a59e, 0xff514c46) \
    X (faint, 0xff8e8a84, 0xff6a655e) \
    X (hint, 0xff7d7973, 0xff7a756e) \
    X (ash, 0xff6e6a64, 0xff8e8982) \
    X (quiet, 0xff55524e, 0xffa5a099) \
    X (off, 0xff3e3c3a, 0xffbdb8b1) \
    /* light: tungsten for every control's lit part, and its neighbours */ \
    X (accent, 0xffffd8b7, 0xff1d1b19) \
    X (pointer, 0xffffebda, 0xff1d1b19) \
    X (warm, 0xffffecda, 0xff2a2622) \
    X (menuLit, 0xffffe9d6, 0xff1d1b19) \
    X (spark, 0xfffffaf0, 0xff141210) \
    X (attack, 0xfffff3c4, 0xff3a2a10) \
    X (attackHalo, 0xfff3eedd, 0xff5a4a30) \
    X (daylight, 0xfff4f7ff, 0xff22304f) \
    X (candle, 0xffffc894, 0xff6b3a14) \
    X (mist, 0xffe0e9ff, 0xff27395c) \
    X (ember, 0xffff965a, 0xff8a3a10) \
    /* the two tracks */ \
    X (trackA, 0xffffc48c, 0xff6b3a14) \
    X (trackB, 0xffc4d6ff, 0xff22407f) \
    /* the stained glass, by its vowel; plain: none chosen */ \
    X (glassI, 0xffcbdcff, 0xff27395c) \
    X (glassE, 0xffe0e9ff, 0xff33466b) \
    X (glassA, 0xfffffefa, 0xff33363b) \
    X (glassO, 0xffffd8b7, 0xff5e4322) \
    X (glassU, 0xffffc894, 0xff5a2e12) \
    X (glassPlain, 0xffffebda, 0xff4a4334) \
    /* the material: the light on it and the shadow in it */ \
    X (sheen, 0xffffffff, 0xffffffff) \
    X (shade, 0xff000000, 0xffa6a099) \
    /* a faint mark on the material (a dot, a tick, a bead not lit), and the core of a light: white in the dark, ink in the light look */ \
    X (dust, 0xffffffff, 0xff28231e) \
    X (core, 0xffffffff, 0xff0c0b0a) \
    /* menus, tooltips, a text box being typed in */ \
    X (menu, 0xff111114, 0xfff4f2ee) \
    X (menuHighlight, 0xff2a2622, 0xffddd9d2) \
    /* MAIN's controls: a knob's disc, a button's pill, the hairline under a box */ \
    X (discHi, 0xff1d1d22, 0xffffffff) \
    X (discLo, 0xff0b0b0d, 0xffd9d5ce) \
    X (pillHi, 0xff1b1b20, 0xfffcfbf9) \
    X (pillHot, 0xff212127, 0xffffffff) \
    X (pillLo, 0xff0c0c0f, 0xffe3dfd8) \
    X (rule, 0xff1e1e23, 0xffc4c0b9) \
    X (ruleHot, 0xff34343a, 0xffa9a59e) \
    /* SPACE's and FX's material: what is cut in (well, bay, aperture), what is cast out (a key, lit or not; a bar's cap; a knob), a bead */ \
    X (keyHi, 0xff202025, 0xfffcfbf9) \
    X (keyMid, 0xff151518, 0xfff1eee9) \
    X (keyLo, 0xff0e0e10, 0xffe3dfd8) \
    X (keyLitHi, 0xff222228, 0xffffffff) \
    X (keyLitMid, 0xff17171a, 0xfff6f4f0) \
    X (keyLitLo, 0xff0f0f12, 0xffe9e6e0) \
    X (wellHi, 0xff050506, 0xffccc8c1) \
    X (wellLo, 0xff08080a, 0xffd5d2cb) \
    X (bayHi, 0xff070708, 0xffd3cfc8) \
    X (bayLo, 0xff0a0a0c, 0xffdad7d0) \
    X (apertureHi, 0xff0b0b0e, 0xffc6c2bb) \
    X (apertureLo, 0xff030304, 0xffbdb9b2) \
    X (capHi, 0xff2b2b31, 0xffffffff) \
    X (capMid, 0xff18181c, 0xffedeae5) \
    X (capLo, 0xff0e0e11, 0xffd9d5ce) \
    X (castHi, 0xff26262c, 0xffffffff) \
    X (castMid, 0xff17171b, 0xffeeebe6) \
    X (castLo, 0xff0c0c0e, 0xffd9d5ce) \
    X (beadHi, 0xff2c2c31, 0xffc9c5be) \
    X (beadLo, 0xff0c0c0e, 0xffb5b1aa) \
    X (beadDeep, 0xff281e14, 0xffa39e96) \
    /* the room, and what is laid over a view */ \
    X (roomFloor, 0xff0d0d10, 0xffdad7d1) \
    X (haze, 0xffb8b4ae, 0xff5a554e) \
    X (scrim, 0xff0b0b0d, 0xfff2f0ec)

struct Theme
{
#define GSS_THEME_FIELD(name, darkArgb, lightArgb) juce::Colour name;
    GSS_THEME_ROLES (GSS_THEME_FIELD)
#undef GSS_THEME_FIELD

    bool isLight = false;  // (the light look: what shines in the dark one is ink here)

    // The two looks.
    static const Theme& dark() noexcept;
    static const Theme& light() noexcept;

    // Every role: its name and where it is in a theme.
    struct RoleInfo
    {
        const char* name;
        juce::Colour Theme::* colour;
    };
#define GSS_THEME_COUNT(name, darkArgb, lightArgb) +1
    static constexpr int numRoles = 0 GSS_THEME_ROLES (GSS_THEME_COUNT);
#undef GSS_THEME_COUNT
    static const std::array<RoleInfo, numRoles>& roles() noexcept;
};

// The theme in use (the dark look until another is asked for), for every editor in the process.
const Theme& theme() noexcept;
// From now on (`next` must stay alive while it is in use: the built-in ones always are). Whatever
// paints after this paints in it. What does not follow by itself, and the switch has to see to:
// nothing on the screen is repainted by this; a view that keeps its picture (the sample view's
// buffered part) keeps the old one until it is drawn again; and a colour handed over when the
// interface was built (a label's text colour, a control's light, the look's colour ids) stays as
// it was until it is handed over again.
void useTheme (const Theme& next) noexcept;

// A colour by its role: read from the theme in use each time it is used.
class Role
{
public:
    constexpr explicit Role (juce::Colour Theme::* which) noexcept : field (which) {}

    juce::Colour get() const noexcept { return theme().*field; }
    operator juce::Colour() const noexcept { return get(); }

    juce::Colour withAlpha (float alpha) const noexcept { return get().withAlpha (alpha); }
    juce::Colour withAlpha (juce::uint8 alpha) const noexcept { return get().withAlpha (alpha); }
    juce::Colour withMultipliedAlpha (float alpha) const noexcept { return get().withMultipliedAlpha (alpha); }
    juce::Colour interpolatedWith (juce::Colour other, float amount) const noexcept { return get().interpolatedWith (other, amount); }
    juce::Colour brighter (float amount = 0.4f) const noexcept { return get().brighter (amount); }
    juce::Colour darker (float amount = 0.4f) const noexcept { return get().darker (amount); }
    juce::uint8 getRed() const noexcept { return get().getRed(); }
    juce::uint8 getGreen() const noexcept { return get().getGreen(); }
    juce::uint8 getBlue() const noexcept { return get().getBlue(); }
    float getFloatRed() const noexcept { return get().getFloatRed(); }
    float getFloatGreen() const noexcept { return get().getFloatGreen(); }
    float getFloatBlue() const noexcept { return get().getFloatBlue(); }

private:
    juce::Colour Theme::* field;
};

namespace colours
{
#define GSS_THEME_ROLE(name, darkArgb, lightArgb) inline constexpr Role name { &Theme::name };
GSS_THEME_ROLES (GSS_THEME_ROLE)
#undef GSS_THEME_ROLE
} // namespace colours

} // namespace gssui
