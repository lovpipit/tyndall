#include "plugin/Theme.h"

#include <atomic>

namespace gssui
{

const Theme& Theme::dark() noexcept
{
#define GSS_THEME_DARK(name, darkArgb, lightArgb) juce::Colour (static_cast<juce::uint32> (darkArgb)),
    static const Theme look { GSS_THEME_ROLES (GSS_THEME_DARK) false };
#undef GSS_THEME_DARK
    return look;
}

const Theme& Theme::light() noexcept
{
#define GSS_THEME_LIGHT(name, darkArgb, lightArgb) juce::Colour (static_cast<juce::uint32> (lightArgb)),
    static const Theme look { GSS_THEME_ROLES (GSS_THEME_LIGHT) true };
#undef GSS_THEME_LIGHT
    return look;
}

const std::array<Theme::RoleInfo, Theme::numRoles>& Theme::roles() noexcept
{
#define GSS_THEME_INFO(name, darkArgb, lightArgb) RoleInfo { #name, &Theme::name },
    static const std::array<RoleInfo, numRoles> all { { GSS_THEME_ROLES (GSS_THEME_INFO) } };
#undef GSS_THEME_INFO
    return all;
}

namespace
{
// (Read by whatever paints: the message thread, and the GL thread once its pictures use it.)
std::atomic<const Theme*> inUse { nullptr };
} // namespace

const Theme& theme() noexcept
{
    const Theme* now = inUse.load (std::memory_order_acquire);
    return now != nullptr ? *now : Theme::dark();
}

void useTheme (const Theme& next) noexcept
{
    inUse.store (&next, std::memory_order_release);
}

} // namespace gssui
