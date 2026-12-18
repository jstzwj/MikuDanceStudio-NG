#pragma once
#include "editor_style.hpp"
#include "mikudancestudio/mmd_editor_chrome.hpp"
#include <QColor>

namespace mikudancestudio::qt {
// Keep the original panel hues and track layout. The MMD helpers interpolate
// COLORREFs, so convert the RGB swatches once, not in the paint loop.
constexpr std::uint32_t SwapRedBlue(std::uint32_t rgb) {
    return ((rgb & 255) << 16) | (rgb & 0xff00) | (rgb >> 16);
}
inline QColor ChromeColor(std::uint32_t value) {
    return QColor::fromRgb(SwapRedBlue(value));
}
inline constexpr auto kDarkThemeColors = [] {
    std::array<std::uint32_t, 35> colors = {
        0x252930, 0x181b20, // canvas
        0x303640, 0x20242b, // sidebar
        0x51333b, 0x2c2027, 0x303640, 0x20242b, 0x51333b, 0x2c2027, 0x303955, 0x1e2336,
        0x30433e, 0x1d2b28, 0x514332, 0x30271e, 0x303955, 0x1e2336, 0x303640, 0x20242b,
        0x303640, 0x20242b, 0x171a1f, 0x21252c, 0x383e48, // alternating tracks and grid
        0x203f5b, 0x294d6b,                               // selected tracks
        0x303640, 0x383f49, 0x20242b,                     // headers and separators
        0xffca73, 0x708093, 0x424b57,                     // playhead and ticks
        0xedf0f5, 0x88d4ff,                               // labels and selected labels
    };
    for (auto& value : colors)
        value = SwapRedBlue(value);
    return colors;
}();
inline const auto& EditorThemeColors(bool dark) {
    return dark ? kDarkThemeColors : ui::kDefaultThemeColors;
}
}
