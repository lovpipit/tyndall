#include "plugin/Layout.h"

#include <algorithm>
#include <cmath>

namespace gsslayout
{
float ease (float t) noexcept
{
    t = std::clamp (std::isfinite (t) ? t : 1.0f, 0.0f, 1.0f);
    return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow (-2.0f * t + 2.0f, 3.0f) / 2.0f;
}

float Section::at (float openness) const noexcept
{
    if (folded <= 0.0f)
        return open;
    return folded + (open - folded) * ease (openness);
}

int routeRowsMax() noexcept
{
    // (what the tracks' two strips leave the page; less its first section, the gap, the routes' own
    // head; 2026-11-26: pitch bend and the chord input gone to MAIN's HARMONY)
    const float page = height - windowsTop - windowsGap - bottomMargin - (2.0f * trackStrip + trackGap);
    const float room = page - 178.0f - sectionGap - 56.0f;
    return std::max (1, static_cast<int> (std::floor (room / 28.0f)));
}

Routes routesLayout (int routesShown) noexcept
{
    // (2026-11-18: a row a route and no row to add another: they are made with the sources' plus keys;
    // none: one row, which says so)
    const int used = std::clamp (routesShown, 0, routeSlots), items = std::max (1, used);
    const int most = routeRowsMax();
    if (items <= most)
        return { std::max (1, items), 1 };
    return { most, std::min (4, (items + most - 1) / most) };
}

std::vector<Section> pageSections (int page, int routesShown)
{
    // (2026-11-26, docs/art/harmony_main.html: VOICE's snap and MOD's pitch bend and chord input
    // gone to MAIN's HARMONY)
    if (page == 1)
        return {};  // (2026-11-30: VOICE taken apart, its parts on MAIN)
    if (page == 2)
    {
        const int rows = routesLayout (routesShown).rows;
        return { { 178.0f, 0.0f }, { 56.0f + static_cast<float> (rows) * 28.0f, foldedHeight } };
    }
    if (page == 3 || page == 4)  // SPACE, FX (2026-11-09, docs/art/space_ui.html): the strip, the header, the controls under the room
        return { { 496.0f, 0.0f } };
    // (MAIN: the main row, harmony (2026-11-26), the layers, each grain; 2026-11-25: its macros'
    // row gone to the bar under every page, the tracks given its height)
    // (2026-11-30: VOICE (its tone, its tempo sync), from the VOICE page, after harmony)
    return { { 150.0f, 0.0f }, { 118.0f, foldedHeight }, { 150.0f, foldedHeight }, { 206.0f, foldedHeight }, { 118.0f, foldedHeight } };
}

float stackHeight (const std::vector<Section>& sections, const std::vector<float>& openness)
{
    float h = 0.0f;
    for (std::size_t i = 0; i < sections.size(); ++i)
        h += sections[i].at (i < openness.size() ? openness[i] : 1.0f);
    return h + sectionGap * static_cast<float> (sections.empty() ? 0 : sections.size() - 1);
}

std::vector<float> sectionTops (const std::vector<Section>& sections, const std::vector<float>& openness)
{
    std::vector<float> tops (sections.size(), 0.0f);
    float y = height - bottomMargin;
    for (std::size_t j = sections.size(); j-- > 0;)
    {
        y -= sections[j].at (j < openness.size() ? openness[j] : 1.0f);
        tops[j] = y;
        y -= sectionGap;
    }
    return tops;
}

float windowsHeight (float stack) noexcept
{
    return std::max (0.0f, height - windowsTop - windowsGap - stack - bottomMargin);
}

bool spectrumFits (float area) noexcept
{
    return area - 2.0f * trackStrip - 2.0f * trackGap >= spectrumMin;
}

Tracks tracks (float top, float area, float spectrum) noexcept
{
    const float in = ease (spectrum);
    const float alone = std::clamp ((area - trackGap) * 0.5f, 0.0f, trackStripMax);  // (no spectrum: the strips share the height)
    const float strip = alone + (std::min (alone, trackStrip) - alone) * in;
    const float both = 2.0f * strip + trackGap;
    Tracks t;
    t.a = { stripLeft, top, stripRight - stripLeft, strip };
    t.b = t.a.withY (top + strip + trackGap);
    t.mix = { left, top, mixRight - left, both };
    t.gainA = { gainLeft, top, gainRight - gainLeft, strip };
    t.gainB = t.gainA.withY (t.b.getY());
    t.match = { matchLeft, top, right - matchLeft, both };
    const float under = top + both + trackGap;
    if (in > 0.0f && top + area > under)
        t.spectrum = { left, under, right - left, top + area - under };
    return t;
}

Sides spaceSides() noexcept
{
    const float tall = height - bottomMargin - windowsTop;
    return { { left, windowsTop, roomRight - left, tall }, { controlsLeft, windowsTop, right - controlsLeft, tall } };
}

juce::Rectangle<float> plotOf (juce::Rectangle<float> window) noexcept
{
    return window.withTrimmedLeft (46.0f + railWidth).withTrimmedTop (30.0f).withTrimmedRight (14.0f).withTrimmedBottom (12.0f);
}

float railX (int k, int layers) noexcept
{
    const int n = std::max (1, layers);
    const float span = railWidth - 12.0f;  // (6 px clear on either side)
    const float gap = n > 1 ? std::min (5.0f, span / static_cast<float> (n - 1)) : 0.0f;
    const float used = gap * static_cast<float> (n - 1);
    return -railWidth + 6.0f + 0.5f * (span - used) + gap * static_cast<float> (std::clamp (k, 0, n - 1));
}
} // namespace gsslayout
