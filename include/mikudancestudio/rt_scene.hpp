#pragma once
#include <atomic>
// Portable (CPU) Monte-Carlo path tracer.
//
// The shading model and sampling strategy mirror the reference implementation in
// D:/RayTracing-unity (Timroo/RayTracing-unity):
//   * one jittered primary ray per pixel, progressive accumulation over samples,
//   * opaque surfaces probabilistically choose diffuse vs. specular according to
//     `lerp(metallic, 1, fresnel * smoothness)`, with throughput weighted by the
//     selection probability (payload.k in the Unity shader),
//   * glass surfaces choose reflection/refraction by the Fresnel term, refract on
//     the back face and attenuate by Beer-Lambert absorption,
//   * emissive surfaces add their radiance directly,
//   * environment sky radiance terminates escaping paths,
//   * Russian roulette terminates low-throughput paths.
//
// RenderRtScene is portable CPU code. The editor GPU entry point consumes the same scene.
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mikudancestudio::rhi {
struct BackendOptions;
}
namespace mikudancestudio::rt {

using Float3 = std::array<float, 3>;
using Float2 = std::array<float, 2>;

// Per-triangle shading parameters. `texture` indexes RtScene::textures; -1 means
// flat albedo. When `transmission` is 0 the surface is opaque, otherwise it is
// treated as a refractive dielectric.
struct RtMaterial {
    Float3 albedo{1.0f, 1.0f, 1.0f};
    Float3 emission{0.0f, 0.0f, 0.0f};
    float smoothness = 0.0f;   // 0..1; drives the specular probability
    float metallic = 0.0f;     // 0..1; biases the specular probability
    float ior = 1.5f;          // index of refraction for transmission
    float transmission = 0.0f; // 0 = opaque, 1 = glass
    float roughness = 0.0f;    // glass micro-surface perturbation (Unity _Roughness)
    // Beer-Lambert absorption strength per channel. RGB albedo is used as the
    // transmitted color: transmittance = exp(-(1 - albedo) * distance * extinction).
    Float3 extinction{0.0f, 0.0f, 0.0f};
    float emissionScale = 1.0f;
    int texture = -1;
    // Optional checkerboard applied in UV space on top of albedo.
    bool checker = false;
    float checkerScale = 1.0f;
    Float3 checkerColor{0.08f, 0.08f, 0.08f};
    float opacity = 1.f;    // Fractional surface coverage before BSDF evaluation.
    float abbeNumber = 0.f; // Positive Vd enables dispersion around the authored d-line IOR.
};

struct RtTexture {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> rgba; // width * height * 4, sRGB bytes
};

// Equirectangular HDR environment (linear RGB, no alpha). Used for IBL and for
// the background of scenes that ship a skybox texture.
struct RtEnvMap {
    std::uint32_t width = 0, height = 0;
    std::vector<float> rgb; // width * height * 3
};

struct RtTriangle {
    std::array<Float3, 3> position{};
    std::array<Float3, 3> normal{};
    std::array<Float2, 3> uv{};
    std::uint32_t material = 0;
};

struct RtCamera {
    Float3 eye{0.0f, 10.0f, -45.0f};
    Float3 target{0.0f, 10.0f, 0.0f};
    Float3 up{0.0f, 1.0f, 0.0f};
    float fovYRadians = 0.5235987756f; // 30 degrees, MMD default
    float orthographicHalfHeight = 0.0f;
};

// Procedural sky used when no environment texture is supplied. The sun disc is
// optional; when `sunIntensity` is zero only the gradient contributes.
struct RtSky {
    Float3 zenith{0.55f, 0.62f, 0.72f};
    Float3 horizon{0.86f, 0.88f, 0.92f};
    Float3 ground{0.42f, 0.44f, 0.46f};
    float intensity = 1.0f;
    Float3 sunDirection{0.35f, 0.82f, -0.45f};
    Float3 sunColor{1.0f, 0.98f, 0.94f};
    float sunIntensity = 0.0f;
    float sunAngularRadius = 0.0085f; // radians (~0.5 degrees)
    int environmentTexture = -1;      // reserved for equirect HDR environments
};

struct RtScene {
    std::vector<RtTriangle> triangles;
    std::vector<RtMaterial> materials;
    std::vector<RtTexture> textures;
    std::vector<RtEnvMap> environments;
    RtCamera camera;
    RtSky sky;
    // Optional analytic lights sampled by next-event estimation. Empty keeps the
    // pure path-tracing behavior of the Unity reference (emissive geometry only).
    struct AreaLight {
        Float3 corner{};   // one corner of the rectangle
        Float3 edgeU{};    // full edge vector
        Float3 edgeV{};    // full edge vector
        Float3 emission{}; // radiance emitted from the front face
        Float3 normal{};   // unit normal of the emitting side
        bool doubleSided = false;
    };
    std::vector<AreaLight> areaLights;
    Float3 backgroundColor{0.0f, 0.0f, 0.0f}; // used when the ray escapes and sky is disabled
    bool useSky = true;
};

struct RtRenderOptions {
    std::uint32_t width = 640;
    std::uint32_t height = 480;
    std::uint32_t samples = 16;
    std::uint32_t maxOpaqueBounces = 5;
    std::uint32_t maxTransparentBounces = 8;
    std::uint32_t seed = 1;
    float exposure = 1.0f;
    bool tonemap = true;
    bool transparentBackground = false;
    // CPU reference A/B switch: use the original straight-segment glass shadow
    // without Fresnel or refracted optical thickness. The GPU reference uses
    // the refracted approximation unconditionally.
    bool legacyGlassShadows = false;
    std::uint32_t threads = 0; // 0 = hardware concurrency
};

// Renders the scene into RGBA8 (sRGB). `progress` receives 0..1 sample progress.
bool RenderRtScene(const RtScene& scene, const RtRenderOptions& options,
                   std::vector<std::uint8_t>& outRgba, std::string& reason,
                   const std::function<void(double)>& progress = {},
                   const std::atomic_bool* cancelled = nullptr);

bool RenderRtSceneGpu(const RtScene&, const RtRenderOptions&, const rhi::BackendOptions&,
                      std::vector<std::uint8_t>& rgba, std::string& engine, std::string& reason,
                      const std::atomic_bool* cancelled = nullptr);

// Owned by a single viewport. Each advance runs after the previous one completes.
struct ReferencePreview {
    struct CpuState;
    struct GpuState;
    std::shared_ptr<CpuState> cpu;
    std::shared_ptr<GpuState> gpu;
    unsigned samples = 0;
    // FP32 can represent every integer weight through 2^24.
    static constexpr unsigned MaxSamples = 1u << 24;
};
using GpuPreview = ReferencePreview;
// A new posed scene is moved into the CPU preview. Null continues the same film.
bool AdvanceCpuPreview(ReferencePreview&, RtScene* newScene, const RtRenderOptions&,
                       std::vector<std::uint8_t>&, std::string& reason,
                       const std::atomic_bool* cancelled);
bool AdvanceGpuPreview(GpuPreview&, const RtScene* newScene, const RtRenderOptions&,
                       const rhi::BackendOptions&, std::vector<std::uint8_t>&, std::string& engine,
                       std::string& reason, const std::atomic_bool* cancelled);

// Minimal PPM (P6, binary) writer for visual inspection without an image library.
bool WriteRtPpm(const std::string& path, std::uint32_t width, std::uint32_t height,
                const std::vector<std::uint8_t>& rgba, std::string& reason);

// Minimal self-contained PNG writer (RGBA8, uncompressed deflate blocks), used by
// the offline renderer so example stills need no external image dependencies.
bool WriteRtPng(const std::string& path, std::uint32_t width, std::uint32_t height,
                const std::vector<std::uint8_t>& rgba, std::string& reason);

} // namespace mikudancestudio::rt
