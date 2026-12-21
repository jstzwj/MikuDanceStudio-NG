#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace mikudancestudio {

// Viewport-only display backdrop for the Velvet stage (W-28, W-327/W-335).
// Final target: neutral gray B #565056. This is display state only: default
// disabled, never stored in the scene document, SceneDisplayOptions,
// SceneRenderSettings, snapshots, exported frames, classic shell or RT.
struct ViewportDisplayBackground {
    bool enabled = false;
    // sRGB 0-255. The renderer converts into each path's input convention:
    // Legacy/CPU clear uses rgb/255 directly; RayDefault visible sky uses
    // ViewportDisplayRaySkyLinear().
    std::array<std::uint8_t, 3> rgb{0x56, 0x50, 0x56};
};

// W-327/W-335 Velvet default: B neutral gray #565056, enabled.
inline ViewportDisplayBackground DefaultVelvetStageBackground() {
    return ViewportDisplayBackground{true, {0x56, 0x50, 0x56}};
}

inline bool operator==(const ViewportDisplayBackground& a, const ViewportDisplayBackground& b) {
    return a.enabled == b.enabled && a.rgb == b.rgb;
}
inline bool operator!=(const ViewportDisplayBackground& a, const ViewportDisplayBackground& b) {
    return !(a == b);
}

// True when the display backdrop may replace the Legacy clear colour and the
// ground plane colour. Explicit project backgrounds always win.
inline bool ViewportDisplayLegacyAllowed(const ViewportDisplayBackground* background,
                                         bool blackBackground, bool picture, bool video) {
    return background && background->enabled && !blackBackground && !picture && !video;
}

// True when RayDefault may replace the visible procedural sky. A skybox,
// explicit sky_* colours and the software RT path keep the project rendering.
inline bool ViewportDisplayRaySkyAllowed(const ViewportDisplayBackground* background, bool skybox,
                                         bool explicitSkyColor, bool softwareRT) {
    return background && background->enabled && !skybox && !explicitSkyColor && !softwareRT;
}

// sRGB 0-255 -> linear 0-1 (IEC 61966-2-1). Fallback for colours that have no
// measured calibration entry.
inline float ViewportDisplaySrgbToLinear(std::uint8_t channel) {
    const float c = static_cast<float>(channel) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// Linear RGB handed to the three ForwardSkyPS band parameters (sky zenith,
// horizon, ground) to show the requested sRGB backdrop on screen. Values for
// the W-28 candidates are calibrated against the default Ray-MMD post stack;
// other colours fall back to plain sRGB -> linear. Fog and RayConfig are not
// modified by the display backdrop.
inline std::array<float, 3>
ViewportDisplayRaySkyLinear(const ViewportDisplayBackground& background) {
    constexpr std::array<std::uint8_t, 3> kB{0x56, 0x50, 0x56}; // final default B
    constexpr std::array<std::uint8_t, 3> kC{0x26, 0x21, 0x27}; // comparison C
    constexpr std::array<std::uint8_t, 3> kD{0x15, 0x0B, 0x11}; // comparison D
    if (background.rgb == kB)
        return {0.0738f, 0.0636f, 0.0714f};
    if (background.rgb == kC)
        return {0.0233f, 0.0201f, 0.0238f};
    if (background.rgb == kD)
        return {0.01157f, 0.00702f, 0.00947f};
    return {ViewportDisplaySrgbToLinear(background.rgb[0]),
            ViewportDisplaySrgbToLinear(background.rgb[1]),
            ViewportDisplaySrgbToLinear(background.rgb[2])};
}

} // namespace mikudancestudio
