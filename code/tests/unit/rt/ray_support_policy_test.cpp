// Ray-default support policy: which MMD material state keeps a scene on the
// Ray-MMD path, and how a scene's optional `.ray.txt` sidecar is located.
//
// Regression for PMM scenes that silently flipped to the fixed-function path:
// an additive ("Add"/加算) accessory is now shaded as an additive forward layer,
// so it no longer forces the whole scene back to Legacy. Additive model
// materials (native normal + add two-pass) and tint morphs still fall back.

#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/scene_render_list.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace mikudancestudio;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_support_policy_test FAILED at line %d: %s\n", line, what);
    return line;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

render::SceneDrawItem Draw(std::uint32_t sceneObject, bool additive = false,
                           bool tintMorphs = false) {
    render::SceneDrawItem item;
    item.sceneObject = sceneObject;
    item.material.additive = additive;
    item.material.materialTintMorphs = tintMorphs;
    return item;
}

int Run() {
#if defined(_WIN32)
    _putenv_s("MDS_RAY_CONFIG", "");
#else
    unsetenv("MDS_RAY_CONFIG");
#endif
    // A scene without unsupported material state stays on the Ray path.
    render::SceneRenderList list;
    CHECK(ray::SupportsRayDefault(list));

    // Accessories are 257 + slot; their additive blend is expressed by the
    // forward transparent pass, so it must not trigger a scene-wide fallback.
    list.draws = {Draw(257u, true)};
    CHECK(ray::SupportsRayDefault(list));

    // An additive model material needs MMD's extra pass; the Ray path keeps a
    // single draw per subset, so those scenes still use the legacy pixels.
    list.draws = {Draw(1u, true)};
    CHECK(!ray::SupportsRayDefault(list));

    // Material tint morphs are still not consumed by the Ray path.
    list.draws = {Draw(257u, false, true)};
    CHECK(!ray::SupportsRayDefault(list));

    // A plain model draw is supported.
    list.draws = {Draw(1u)};
    CHECK(ray::SupportsRayDefault(list));

    // The scene hint resolves `<scene>.ray.txt`, including accessory-only PMMs
    // that carry no model path for the legacy hint. Both the replaced-extension
    // spelling used by res/examples/RayTracing and the appended spelling work.
    const auto directory = std::filesystem::temp_directory_path() / "mds-ray-support-policy-test";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory, ec);
    CHECK(!ec);
    const auto project = directory / "03_scene.pmm";
    {
        std::ofstream pmm(project, std::ios::binary);
        CHECK(bool(pmm));
    }
    {
        std::ofstream sidecar(directory / "03_scene.ray.txt");
        CHECK(bool(sidecar));
        sidecar << "sun_intensity = 0.25\n"
                << "exposure = 0.5\n"
                << "rt_env_map = env/forest.hdr\n";
    }
    SceneDisplayOptions display;
    const auto config = ray::ResolveRayConfig(display, project);
    CHECK(std::abs(config.sunIntensity - 0.25f) < 1e-4f);
    CHECK(std::abs(config.exposure - 0.5f) < 1e-4f);
    CHECK(!config.enableSoftwareRT);

    const auto appended = directory / "append.pmm";
    {
        std::ofstream pmm(appended, std::ios::binary);
        CHECK(bool(pmm));
        std::ofstream sidecar(appended.u8string() + ".ray.txt");
        CHECK(bool(sidecar));
        sidecar << "sun_intensity = 0.75\n";
    }
    CHECK(std::abs(ray::ResolveRayConfig(display, appended).sunIntensity - 0.75f) < 1e-4f);

    // Without any sidecar the built-in defaults stay in effect.
    const auto plain = ray::ResolveRayConfig(display, directory / "missing.pmm");
    CHECK(std::abs(plain.sunIntensity - 3.2f) < 1e-4f);

    std::filesystem::remove_all(directory, ec);
    std::printf("ray_support_policy_test ALL PASSED\n");
    return 0;
}

} // namespace

int main() {
    return Run();
}
