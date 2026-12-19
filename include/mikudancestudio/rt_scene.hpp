#pragma once
#include <atomic>
// Portable (CPU) Monte-Carlo path tracer.
//
// RGB colors at this API boundary and in the optional linear output are linear
// sRGB (Rec.709 primaries, D65). The reference integrator performs its light
// transport in ACEScg (ACES AP1 primaries, D60) and converts the display and
// linear outputs back. ACEScc is a logarithmic grading encoding, not a
// transport space, and is not used for path tracing.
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
struct SharedRgbaBuffer;
}
namespace mikudancestudio::rt {

using Float3 = std::array<float, 3>;
using Float2 = std::array<float, 2>;

// Per-triangle shading parameters. `texture` indexes RtScene::textures; -1 means
// flat albedo. Albedo, emission, checkerColor and extinction are linear sRGB at
// this boundary; the renderer converts them to ACEScg for transport. When
// `transmission` is 0 the surface is opaque, otherwise it is treated as a
// refractive dielectric.
struct RtMaterial {
    Float3 albedo{1.0f, 1.0f, 1.0f};
    Float3 emission{0.0f, 0.0f, 0.0f};
    float smoothness = 0.0f;   // 0..1; dielectric glossy fraction and inverse perceptual roughness
    float metallic = 0.0f;     // 0..1; conductor fraction
    float ior = 1.5f;          // index of refraction for transmission
    float transmission = 0.0f; // 0 = opaque, 1 = glass
    float roughness = 0.0f;    // perceptual GGX roughness for glass
    // Beer-Lambert absorption strength per channel. RGB albedo is used as the
    // transmitted color: transmittance = exp(-(1 - albedo) * distance * extinction).
    Float3 extinction{0.0f, 0.0f, 0.0f};
    float emissionScale = 1.0f;
    int texture = -1;
    // Optional checkerboard applied in UV space on top of albedo.
    bool checker = false;
    float checkerScale = 1.0f;
    Float3 checkerColor{0.08f, 0.08f, 0.08f};
    float opacity = 1.f;           // Fractional surface coverage before BSDF evaluation.
    float abbeNumber = 0.f;        // Positive Vd enables dispersion around the authored d-line IOR.
    bool oneSidedEmission = false; // Emit on the outward geometric side only.
};

struct RtTexture {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> rgba; // width * height * 4, sRGB bytes
};

// Equirectangular HDR environment (linear sRGB, no alpha). Used for IBL and for
// the background of scenes that ship a skybox texture. Converted to ACEScg by
// the renderer.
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
// optional; when `sunIntensity` is zero only the gradient contributes. Colors
// are linear sRGB and are converted to ACEScg by the renderer.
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
    // Linear sRGB; used when the ray escapes and sky is disabled.
    Float3 backgroundColor{0.0f, 0.0f, 0.0f};
    bool useSky = true;

    // World-space point emitter with a smooth angular profile. Intensity is
    // radiant intensity on the axis, in linear sRGB. Zero range is unlimited.
    struct SpotLight {
        Float3 position{}, direction{0.f, -1.f, 0.f}, intensity{};
        float innerConeCos = .9f, outerConeCos = .7f, range = 0.f;
        bool castShadow = true;
    };
    std::vector<SpotLight> spotLights;
};

struct RtRenderOptions {
    std::uint32_t width = 640;
    std::uint32_t height = 480;
    std::uint32_t samples = 16;
    // Finite limits select a depth-truncated diagnostic. Normal renders use roulette.
    std::uint32_t maxOpaqueBounces = UINT32_MAX;
    std::uint32_t maxTransparentBounces = UINT32_MAX;
    std::uint32_t seed = 1;
    float exposure = 1.0f;
    bool tonemap = true;
    bool transparentBackground = false;
    // Opt-in direct-light diagnostics. The default follows BSDF paths through glass.
    bool legacyGlassShadows = false;
    bool refractedGlassShadows = false;
    std::uint32_t threads = 0; // 0 = hardware concurrency
    // Progressive RGBA8 display only. Offline and linear outputs use the sample mean.
    bool suppressPreviewFireflies = false;
    // Interactive preview quality: scheme 3 clamps fireflies and runs its
    // bilateral denoise before returning bytes (the legacy worker relied on SVG).
    bool previewDenoise = false;
    // Interactive GPU display history only; never contributes to the film's spp.
    // Zero disables temporal reconstruction.
    std::uint32_t previewHistoryMax = 0;
    float previewDepthRel = .05f;
    float previewNormalDot = .9f;
    float previewAlphaMin = .05f;
    // Optional Vulkan radiance cache for interactive scheme-3 preview only.
    bool previewSharc = false;
};

// Evaluate only opaque primary misses in a procedural sky, without allocating
// traversal or film history. The caller chooses the sampling grid and aspect.
void RenderProceduralSky(const RtCamera&, const RtSky&, unsigned width, unsigned height,
                         float aspect, float exposure, std::vector<std::uint8_t>& rgba);

// Optional linear output contains signed, unexposed linear sRGB radiance per
// camera sample (premultiplied by coverage for a transparent background). The
// integrator converts its ACEScg film back to this API space. RGBA8 is
// display-referred.
// `progress` receives 0..1 sample progress.
bool RenderRtScene(const RtScene& scene, const RtRenderOptions& options,
                   std::vector<std::uint8_t>& outRgba, std::string& reason,
                   const std::function<void(double)>& progress = {},
                   const std::atomic_bool* cancelled = nullptr,
                   std::vector<Float3>* linear = nullptr);

bool DispatchHiZ(const rhi::BackendOptions&, const std::vector<std::array<float, 4>>& rows,
                 unsigned triangles, std::vector<std::uint32_t>& hidden);
bool RenderRtSceneGpu(const RtScene&, const RtRenderOptions&, const rhi::BackendOptions&,
                      std::vector<std::uint8_t>& rgba, std::string& engine, std::string& reason,
                      const std::atomic_bool* cancelled = nullptr,
                      std::vector<Float3>* linear = nullptr);

// Progressive scheme-3 preview state. Owns its graphics host, uploaded scene
// and film. Film samples accumulate until the scene or camera changes; an
// enabled world-space radiance cache can survive camera-only moves.
struct Scheme3Preview {
    struct State;
    std::shared_ptr<State> state;
    // Samples accumulated for the current view.
    unsigned samples = 0;
};

// True when the scheme-3 pass can render the scene (features it does not
// implement yet are reported in reason).
bool CanRenderWithScheme3(const RtScene&, std::string* reason = nullptr);

// Renders one preview advance. `newScene` may be null to continue accumulating
// the previous scene with its existing film options. `restart` forces a
// resources rebuild (scene edits or mode changes).
bool AdvanceScheme3Preview(Scheme3Preview&, const RtScene* newScene, const RtRenderOptions&,
                           const rhi::BackendOptions&, std::vector<std::uint8_t>& rgba,
                           std::string& engine, std::string& reason,
                           const std::atomic_bool* cancelled = nullptr, bool restart = false);

// Starts a new film using the cached scene. The caller must verify that scene
// geometry, materials and lighting (apart from orbit rounding) are unchanged.
// False means the caller needs a full scene, unless rendering was cancelled.
bool AdvanceScheme3PreviewCamera(Scheme3Preview&, const RtCamera&, const Float3& sunDirection,
                                 const RtRenderOptions&, const rhi::BackendOptions&,
                                 std::vector<std::uint8_t>& rgba, std::string& engine,
                                 std::string& reason, const std::atomic_bool* cancelled = nullptr);

// Scheme-3 backend with the same contract. Scenes that need features the pass
// does not implement yet are rejected with a scheme3_unsupported_* reason so
// callers can fall back to the legacy worker during migration.
bool RenderRtSceneScheme3(const RtScene&, const RtRenderOptions&, const rhi::BackendOptions&,
                          std::vector<std::uint8_t>& rgba, std::string& engine, std::string& reason,
                          const std::atomic_bool* cancelled = nullptr,
                          std::vector<Float3>* linear = nullptr);

// Owned by a single viewport. Each advance runs after the previous one completes.
struct ReferencePreview {
    struct CpuState;
    struct GpuState;
    std::shared_ptr<CpuState> cpu;
    std::shared_ptr<GpuState> gpu;
    bool requestSharedFrame = false;
    bool allowTemporalDenoise = true; // Off for synchronous capture or export.
    std::shared_ptr<const rhi::SharedRgbaBuffer> sharedFrame;
    unsigned samples = 0;
    // Scheme-3 preview state; populated when the bridge renders this preview.
    Scheme3Preview scheme3;
    // TraceSceneFrame keeps the initial film settings across refinements.
    RtRenderOptions frameOptions;
    bool frameLegacyTemporal = false;
    std::string settingsKey;   // Empty when sidecar dependencies cannot be verified.
    bool rebuiltScene = false; // The last TraceSceneFrame advance used a full scene.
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
                       std::string& reason, const std::atomic_bool* cancelled,
                       bool cameraOnly = false);
// True when a previous full preview exists and AdvanceGpuPreview can update
// only the camera rows without repacking the scene or rebuilding its BVH.
bool CanAdvanceGpuPreviewCamera(const GpuPreview&);

// Minimal PPM (P6, binary) writer for visual inspection without an image library.
bool WriteRtPpm(const std::string& path, std::uint32_t width, std::uint32_t height,
                const std::vector<std::uint8_t>& rgba, std::string& reason);

// Minimal self-contained PNG writer (RGBA8, uncompressed deflate blocks), used by
// the offline renderer so example stills need no external image dependencies.
bool WriteRtPng(const std::string& path, std::uint32_t width, std::uint32_t height,
                const std::vector<std::uint8_t>& rgba, std::string& reason);

} // namespace mikudancestudio::rt
