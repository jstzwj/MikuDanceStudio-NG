// W-28/W-327 viewport display backdrop: pure-CPU boundary tests.
// Covers the default-off display parameter, the B #565056 Velvet default,
// Legacy/Ray applicability rules (explicit backgrounds win), Ray sky colour
// calibration and the RayConfig parse-time explicit-sky provenance flag.
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/ray_render_passes.hpp"
#include "mikudancestudio/viewport_display_background.hpp"

#include <cmath>
#include <cstdio>
#include <string>

using namespace mikudancestudio;

namespace {

int Fail(int line, const char* what) {
    std::printf("viewport_display_background_test FAILED at line %d: %s\n", line, what);
    return line;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

bool Near(float a, float b, float eps = 1e-5f) {
    return std::fabs(a - b) <= eps;
}

} // namespace

int main() {
    // 1. Default disabled; Velvet default is the W-327/W-335 final B #565056.
    ViewportDisplayBackground disabled;
    CHECK(!disabled.enabled);
    const ViewportDisplayBackground velvet = DefaultVelvetStageBackground();
    CHECK(velvet.enabled);
    CHECK((velvet.rgb == std::array<std::uint8_t, 3>{0x56, 0x50, 0x56}));
    CHECK(velvet != disabled);

    // 2. Legacy clear/ground override only without an explicit background.
    CHECK(ViewportDisplayLegacyAllowed(&velvet, false, false, false));
    CHECK(!ViewportDisplayLegacyAllowed(nullptr, false, false, false));
    CHECK(!ViewportDisplayLegacyAllowed(&disabled, false, false, false));
    CHECK(!ViewportDisplayLegacyAllowed(&velvet, true, false, false)); // black background
    CHECK(!ViewportDisplayLegacyAllowed(&velvet, false, true, false)); // picture
    CHECK(!ViewportDisplayLegacyAllowed(&velvet, false, false, true)); // background video

    // 3. Ray visible sky override only without skybox / explicit sky / software RT.
    CHECK(ViewportDisplayRaySkyAllowed(&velvet, false, false, false));
    CHECK(!ViewportDisplayRaySkyAllowed(&velvet, true, false, false)); // skybox
    CHECK(!ViewportDisplayRaySkyAllowed(&velvet, false, true, false)); // explicit sky_*
    CHECK(!ViewportDisplayRaySkyAllowed(&velvet, false, false, true)); // software RT
    CHECK(!ViewportDisplayRaySkyAllowed(&disabled, false, false, false));

    // 4. Calibrated Ray sky inputs for the W-28 candidate colours + fallback.
    const auto linearB = ViewportDisplayRaySkyLinear(velvet);
    CHECK(Near(linearB[0], 0.0738f));
    CHECK(Near(linearB[1], 0.0636f));
    CHECK(Near(linearB[2], 0.0714f));
    const ViewportDisplayBackground c{true, {0x26, 0x21, 0x27}};
    const auto linearC = ViewportDisplayRaySkyLinear(c);
    CHECK(Near(linearC[0], 0.0233f));
    CHECK(Near(linearC[1], 0.0201f));
    CHECK(Near(linearC[2], 0.0238f));
    const ViewportDisplayBackground d{true, {0x15, 0x0B, 0x11}};
    const auto linearD = ViewportDisplayRaySkyLinear(d);
    CHECK(Near(linearD[0], 0.01157f));
    CHECK(Near(linearD[1], 0.00702f));
    CHECK(Near(linearD[2], 0.00947f));
    const ViewportDisplayBackground white{true, {255, 255, 255}};
    const auto linearWhite = ViewportDisplayRaySkyLinear(white);
    CHECK(Near(linearWhite[0], 1.0f));
    CHECK(Near(linearWhite[1], 1.0f));
    CHECK(Near(linearWhite[2], 1.0f));
    const ViewportDisplayBackground black{true, {0, 0, 0}};
    const auto linearBlack = ViewportDisplayRaySkyLinear(black);
    CHECK(Near(linearBlack[0], 0.0f));

    // 5. RayConfig parse-time provenance: not set by defaults or unrelated keys.
    std::string warning;
    ray::RayConfig config;
    CHECK(!config.skyColorExplicit);
    CHECK(ray::ParseRayConfigText("sun_intensity = 2.0\n", config, &warning));
    CHECK(!config.skyColorExplicit);
    CHECK(ray::ParseRayConfigText("sky_zenith_color = 0.1, 0.2, 0.3\n", config, &warning));
    CHECK(config.skyColorExplicit);
    CHECK(Near(config.skyZenithColor[0], 0.1f));
    CHECK(Near(config.skyZenithColor[2], 0.3f));
    ray::RayConfig badSky;
    CHECK(ray::ParseRayConfigText("sky_horizon_color = oops\n", badSky, &warning));
    CHECK(!badSky.skyColorExplicit);
    ray::RayConfig skyboxConfig;
    CHECK(ray::ParseRayConfigText("skybox_texture = env.hdr\n", skyboxConfig, &warning));
    CHECK(!skyboxConfig.skyColorExplicit);
    CHECK(skyboxConfig.skyboxTexturePath == "env.hdr");
    CHECK(ray::SerializeRayConfigText(skyboxConfig).find("skyColorExplicit") == std::string::npos);

    // 6. ForwardSkyPS band selection: configured sky by default; display colour
    // only when no skybox is bound; skybox always wins.
    ray::RaySceneInputs scene;
    scene.config.skyZenithColor = {0.2f, 0.3f, 0.4f};
    scene.config.skyHorizonColor = {0.5f, 0.6f, 0.7f};
    scene.config.skyGroundColor = {0.8f, 0.9f, 1.0f};
    auto bands = ray::RayForwardSkyColors(scene);
    CHECK(bands[0] == scene.config.skyZenithColor);
    CHECK(bands[1] == scene.config.skyHorizonColor);
    CHECK(bands[2] == scene.config.skyGroundColor);
    scene.displaySkyLinear = linearB;
    bands = ray::RayForwardSkyColors(scene);
    CHECK(bands[0] == linearB);
    CHECK(bands[1] == linearB);
    CHECK(bands[2] == linearB);
    scene.skyboxTexture = graphics::TextureHandle{1};
    bands = ray::RayForwardSkyColors(scene);
    CHECK(bands[0] == scene.config.skyZenithColor);
    CHECK(bands[1] == scene.config.skyHorizonColor);
    CHECK(bands[2] == scene.config.skyGroundColor);

    std::printf("viewport_display_background_test OK\n");
    return 0;
}
