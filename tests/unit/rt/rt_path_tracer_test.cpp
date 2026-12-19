// Unit tests for the portable CPU path tracer (rt::RenderRtScene).
//
// The scene mirrors the three reference behaviors: opaque diffuse, mirror and
// glass surfaces, an emissive area light and progressive accumulation.
#include "mikudancestudio/rt_scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace mikudancestudio::rt;

namespace {

using SpectralVector = Float3;
#include "../../../src/render/shaders/acescg.hlsli"

int Fail(int line, const char* what) {
    std::printf("rt_path_tracer_test FAILED at line %d: %s\n", line, what);
    return 1;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

void AddQuad(RtScene& scene, Float3 a, Float3 b, Float3 c, Float3 d, Float3 normal,
             std::uint32_t material) {
    RtTriangle t0, t1;
    t0.position = {a, b, c};
    t0.normal = {normal, normal, normal};
    t0.uv[0] = {0, 0};
    t0.uv[1] = {1, 0};
    t0.uv[2] = {1, 1};
    t0.material = material;
    t1.position = {a, c, d};
    t1.normal = {normal, normal, normal};
    t1.uv[0] = {0, 0};
    t1.uv[1] = {1, 1};
    t1.uv[2] = {0, 1};
    t1.material = material;
    scene.triangles.push_back(t0);
    scene.triangles.push_back(t1);
}

void AddSphere(RtScene& scene, Float3 center, float radius, std::uint32_t material) {
    constexpr int kRings = 16, kSegments = 32;
    for (int r = 0; r < kRings; ++r) {
        const float phi0 = float(r) / kRings * 3.14159265f;
        const float phi1 = float(r + 1) / kRings * 3.14159265f;
        for (int s = 0; s < kSegments; ++s) {
            const float th0 = float(s) / kSegments * 6.2831853f;
            const float th1 = float(s + 1) / kSegments * 6.2831853f;
            auto point = [&](float phi, float theta) {
                return Float3{center[0] + radius * std::sin(phi) * std::cos(theta),
                              center[1] + radius * std::cos(phi),
                              center[2] + radius * std::sin(phi) * std::sin(theta)};
            };
            auto normal = [&](float phi, float theta) {
                return Float3{std::sin(phi) * std::cos(theta), std::cos(phi),
                              std::sin(phi) * std::sin(theta)};
            };
            RtTriangle a, b;
            a.position = {point(phi0, th0), point(phi0, th1), point(phi1, th0)};
            a.normal = {normal(phi0, th0), normal(phi0, th1), normal(phi1, th0)};
            a.material = material;
            b.position = {point(phi0, th1), point(phi1, th1), point(phi1, th0)};
            b.normal = {normal(phi0, th1), normal(phi1, th1), normal(phi1, th0)};
            b.material = material;
            scene.triangles.push_back(a);
            scene.triangles.push_back(b);
        }
    }
}

RtScene BuildScene() {
    RtScene scene;
    RtMaterial floor;
    floor.albedo = {0.72f, 0.72f, 0.72f};
    floor.checker = true;
    floor.checkerScale = 4.0f;
    scene.materials.push_back(floor);
    RtMaterial diffuse;
    diffuse.albedo = {0.85f, 0.25f, 0.2f};
    scene.materials.push_back(diffuse);
    RtMaterial mirror;
    mirror.albedo = {0.9f, 0.9f, 0.92f};
    mirror.metallic = 1.0f;
    mirror.smoothness = 1.0f;
    scene.materials.push_back(mirror);
    RtMaterial glass;
    glass.albedo = {0.2f, 0.85f, 0.9f};
    glass.transmission = 1.0f;
    glass.ior = 1.5f;
    glass.extinction = {3.0f, 0.4f, 0.6f};
    scene.materials.push_back(glass);
    RtMaterial light;
    light.albedo = {0.0f, 0.0f, 0.0f};
    light.emission = {1.0f, 1.0f, 1.0f};
    light.emissionScale = 8.0f;
    scene.materials.push_back(light);

    AddQuad(scene, {-6, 0, -6}, {6, 0, -6}, {6, 0, 6}, {-6, 0, 6}, {0, 1, 0}, 0);
    AddSphere(scene, {-2.2f, 1.2f, 0.0f}, 1.2f, 1);
    AddSphere(scene, {0.0f, 1.2f, 0.0f}, 1.2f, 2);
    AddSphere(scene, {2.2f, 1.2f, 0.0f}, 1.2f, 3);
    // Ceiling light panel.
    AddQuad(scene, {-1.5f, 5.0f, -1.5f}, {1.5f, 5.0f, -1.5f}, {1.5f, 5.0f, 1.5f},
            {-1.5f, 5.0f, 1.5f}, {0, -1, 0}, 4);
    scene.areaLights.push_back({{-1.5f, 5.0f, -1.5f},
                                {3.0f, 0.0f, 0.0f},
                                {0.0f, 0.0f, 3.0f},
                                {8, 8, 8},
                                {0, -1, 0},
                                false});
    scene.sky.intensity = 0.35f;
    scene.camera.eye = {0.0f, 2.2f, -7.0f};
    scene.camera.target = {0.0f, 1.2f, 0.0f};
    scene.camera.fovYRadians = 40.0f * 3.14159265f / 180.0f;
    return scene;
}

double Luma(const std::vector<std::uint8_t>& rgba, std::uint32_t width, std::uint32_t x,
            std::uint32_t y) {
    const std::size_t i = (std::size_t(y) * width + x) * 4;
    return 0.2126 * rgba[i] + 0.7152 * rgba[i + 1] + 0.0722 * rgba[i + 2];
}

int Run() {
    // The ACEScg boundary must preserve neutral RGB and round-trip authored
    // linear-sRGB colors before the spectral basis is evaluated.
    {
        const Float3 white = SrgbLinearToAcescg({1.0f, 1.0f, 1.0f});
        const Float3 authored{0.85f, 0.25f, 0.2f};
        const Float3 round = AcescgToSrgbLinear(SrgbLinearToAcescg(authored));
        for (int c = 0; c < 3; ++c) {
            CHECK(std::abs(white[c] - 1.0f) < 1e-5f);
            CHECK(std::abs(round[c] - authored[c]) < 1e-5f);
        }
    }
    RtScene scene = BuildScene();
    RtRenderOptions options;
    options.width = 160;
    options.height = 96;
    options.samples = 24;
    options.seed = 3;
    options.exposure = 1.0f;

    std::vector<std::uint8_t> first, second;
    std::string reason;
    double progress = 0.0;
    CHECK(RenderRtScene(scene, options, first, reason, [&](double value) { progress = value; }));
    CHECK(progress >= 0.999);
    CHECK(first.size() == std::size_t(options.width) * options.height * 4);

    // Deterministic for a fixed seed.
    CHECK(RenderRtScene(scene, options, second, reason));
    CHECK(first == second);

    // The image must not be a flat clear.
    std::uint8_t lo = 255, hi = 0;
    for (std::size_t i = 0; i < first.size(); i += 4)
        if (first[i + 3] == 255) {
            lo = (std::min)(lo, first[i]);
            hi = (std::max)(hi, first[i]);
        }
    CHECK(hi > lo + 40);

    // Glass sphere should be visibly cyan/green while the diffuse sphere is warm.
    const double glassLuma = Luma(first, options.width, 118, 62);
    const double diffuseLuma = Luma(first, options.width, 48, 62);
    CHECK(glassLuma > 5.0);
    CHECK(diffuseLuma > 5.0);
    const std::size_t glassIndex = (std::size_t(62) * options.width + 118) * 4;
    CHECK(first[glassIndex + 1] >= first[glassIndex + 0]); // green >= red
    const std::size_t diffuseIndex = (std::size_t(62) * options.width + 48) * 4;
    CHECK(first[diffuseIndex + 0] >= first[diffuseIndex + 2]); // red >= blue

    // Empty scenes render the environment or transparent black for a matte.
    RtRenderOptions invalid;
    invalid.width = 0;
    CHECK(!RenderRtScene(scene, invalid, second, reason));
    {
        auto opts = options;
        opts.width = 41;
        opts.height = 29;
        opts.samples = 68;
        opts.transparentBackground = true;
        auto posed = scene;
        ReferencePreview preview;
        CHECK(AdvanceCpuPreview(preview, &posed, opts, second, reason, nullptr));
        while (preview.samples < opts.samples)
            CHECK(AdvanceCpuPreview(preview, nullptr, opts, second, reason, nullptr));
        std::vector<std::uint8_t> offline;
        CHECK(RenderRtScene(scene, opts, offline, reason));
        CHECK(preview.samples == opts.samples && second == offline);
    }
    RtScene empty;
    CHECK(RenderRtScene(empty, options, second, reason));
    CHECK(second[3] == 255);
    options.transparentBackground = true;
    CHECK(RenderRtScene(empty, options, second, reason));
    CHECK(std::all_of(second.begin(), second.end(), [](auto x) { return x == 0; }));
    std::atomic_bool cancelled{true};
    CHECK(!RenderRtScene(scene, options, second, reason, {}, &cancelled));

    // PNG writer produces a valid signature.
    const auto path = std::filesystem::temp_directory_path() / "mds_rt_path_tracer_test.png";
    CHECK(WriteRtPng(path.string(), options.width, options.height, first, reason));
    std::FILE* file = std::fopen(path.string().c_str(), "rb");
    CHECK(file != nullptr);
    unsigned char signature[8]{};
    CHECK(std::fread(signature, 1, 8, file) == 8);
    std::fclose(file);
    std::remove(path.string().c_str());
    CHECK(signature[0] == 0x89 && signature[1] == 'P' && signature[2] == 'N' &&
          signature[3] == 'G');

    std::printf("rt_path_tracer_test passed (glass=%.1f diffuse=%.1f)\n", glassLuma, diffuseLuma);
    return 0;
}

} // namespace

int main() {
    return Run();
}
