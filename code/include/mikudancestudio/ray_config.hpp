#pragma once
#include "mikudancestudio/scene_display_options.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mikudancestudio::ray {

// Ray-MMD shading model IDs matching Ray-MMD Shader/common.fxsub.
enum class RayShadingModel : std::uint8_t {
    Default = 0,
    Skin = 1,
    Emissive = 2,
    Anisotropy = 3,
    Glass = 4,
    Cloth = 5,
    ClearCoat = 6,
    Subsurface = 7,
    Cel = 8
};

// Ray-MMD HDR tonemapping operator IDs (HDR_TONEMAP_OPERATOR 0..6).
enum class RayTonemapOperator : std::uint8_t {
    Linear = 0,
    Reinhard = 1,
    Hable = 2,
    Uncharted2 = 3,
    Hejl2015 = 4,
    ACES = 5,
    NaughtyDog = 6
};

// Ray-MMD post anti-aliasing modes (AA_QUALITY 0..6).
enum class RayAntiAliasingMode : std::uint8_t {
    Off = 0,
    FXAA = 1,
    SMAALow = 2,
    SMAAMedium = 3,
    SMAAHigh = 4,
    SMAAUltra = 5,
    TAA = 6
};

// Analytic multi-light types (Lighting/*).
enum class RayLightType : std::uint8_t {
    Point = 0,
    Spot = 1,
    SphereArea = 2,
    RectArea = 3
};

struct RayAnalyticLight {
    RayLightType type = RayLightType::Point;
    std::array<float, 3> worldPosition{0.0f, 5.0f, -4.0f};
    std::array<float, 3> worldDirection{0.0f, -1.0f, 0.0f};
    std::array<float, 3> color{1.0f, 1.0f, 1.0f};
    float intensity = 0.0f;
    float range = 20.0f;
    float innerConeCos = 0.90f;
    float outerConeCos = 0.70f;
    // Finite lights use emitted radiance. The radius is the sphere radius
    // or the half width of a two-sided panel normal to worldDirection.
    float areaRadius = 0.5f;
    float rectHalfHeight = 0.5f;
    float iesStrength = 0.0f;
    float shadowBias = 0.004f;
    bool castShadow = false;
    bool enabled = false;
    std::string iesProfilePath;
};

// Optional per-material PBR override configured directly in plain-text `.ray.txt`
// via `material.<subset_or_*>.<field> = <value>`.
struct RayMaterialOverride {
    std::optional<RayShadingModel> shadingModel;
    std::optional<std::array<float, 3>> albedo;
    std::optional<float> smoothness;
    std::optional<float> metalness;
    std::optional<float> emissiveIntensity;
    std::optional<float> normalScale;
    std::optional<float> parallaxScale;
    std::string normalMapPath;
    std::string roughnessMapPath;
    std::string metallicMapPath;
    std::string aoMapPath;
    std::string emissiveMapPath;
    std::string heightMapPath;
};

// Complete Ray-MMD rendering configuration loaded directly from a plain-text
// `.txt` file (`key = value`). Defaults mirror Ray-MMD's ray.conf /
// ray_controller.pmx neutral defaults so scenes render cleanly without any UI
// adjustment panel or external `.txt` file.
struct RayConfig {
    // Master switches
    bool enableShadows = true;
    bool enableSSDO = true; // Legacy AO master switch.
    bool useCortao = false; // Screen-space fallback defaults to GTAO.
    bool enableSSSS = true;
    bool enableSSR = true;
    bool enableBokehDOF = false;
    bool enableEyeAdaptation = false;
    bool enableBloom = true;
    bool enableFog = true;
    bool enableOutline = true;
    // Hybrid transparency: defer opaque geometry, shade transparent draws in a
    // forward pass so overlapping layers composite in draw order instead of
    // collapsing into one GB5..GB8 layer. Disable to reproduce the original
    // single-layer Ray-MMD alpha path (A/B oracle mode).
    bool transparentForward = true;

    // Directional sun light
    std::array<float, 3> sunDirection{0.5f, 1.0f, -0.5f}; // World vector toward sun
    std::array<float, 3> sunColor{1.0f, 0.97f, 0.93f};
    float sunIntensity = 3.2f;
    std::array<float, 3> shadowTint{0.03f, 0.035f, 0.055f};
    float envShadowStrength = 0.30f;

    // Skybox & IBL
    std::array<float, 3> skyZenithColor{0.22f, 0.42f, 0.76f};
    std::array<float, 3> skyHorizonColor{0.72f, 0.80f, 0.90f};
    std::array<float, 3> skyGroundColor{0.32f, 0.34f, 0.38f};
    std::array<float, 3> iblSkyColor{0.58f, 0.72f, 0.96f};
    std::array<float, 3> iblGroundColor{0.44f, 0.42f, 0.46f};
    float iblIntensity = 1.6f;
    bool iblExplicit = false;
    bool iblColorsExplicit = false;
    bool HasIblColors() const;
    std::array<std::array<float, 3>, 3> LightingSkyColors() const;
    // Opt in to the PBR power/specular encoding used by generated .x scenes.
    bool packedXMaterials = false;
    float emissionScale = 1.f;
    std::string skyboxTexturePath;
    float skyboxRotation = 0.0f;
    float skyboxExposure = 1.0f;
    float SkyboxRadianceScale() const {
        return skyboxExposure > 0.f && iblIntensity > 0.f ? skyboxExposure * iblIntensity : 0.f;
    }
    std::optional<float> glassIorOverride;

    // PSSM Cascaded Sun Shadows
    std::uint32_t shadowMapSize = 1024;
    bool dynamicCascadeFit = true;
    std::array<float, 4> cascadeSplits{14.0f, 32.0f, 80.0f, 160.0f};
    std::array<float, 4> cascadeExtents{18.0f, 40.0f, 96.0f, 200.0f};
    float shadowBiasMin = 0.0025f;
    float shadowBiasMax = 0.009f;
    float contactShadowStrength = 0.45f;
    float shadowBlurDepthScale = 2.0f;
    // Caster alpha coverage. `false` keeps the legacy binary cutout at 1%;
    // `true` thresholds with a light-space 4x4 Bayer dither so partially
    // transparent casters write partial (dithered) shadow coverage.
    bool shadowAlphaDither = false;
    // Also let alpha-blended materials (RayMeshDraw::transparent) cast shadows.
    // Those casters always use the dithered path: a solid shadow would be wrong.
    bool shadowAlphaTransparent = false;

    // GTAO (legacy SSDO field names are also used by existing sidecars)
    float ssdoRadius = 2.0f;
    float ssdoBias = 0.02f;
    float ssdoIntensity = 1.0f;
    float ssdoMaxDistance = 2.5f;
    float ssdoBouncePower = 1.0f;
    float ssdoBlurDepthScale = 2.5f;

    // SSSS (Screen-Space Subsurface Scattering)
    float ssssWidth = 1.5f;
    float ssssDepthFalloff = 3.0f;

    // Volumetric / Height Fog
    float fogDensity = 0.006f;
    float fogHeightFalloff = 0.18f;
    float fogBaseHeight = 0.0f;
    float fogMaxDistance = 80.0f;
    std::array<float, 3> fogColor{0.55f, 0.65f, 0.78f};
    float fogMieStrength = 0.6f;
    float fogMieG = 0.65f;

    // Outline
    std::array<float, 3> outlineColor{0.18f, 0.14f, 0.16f};
    float outlineWidth = 0.015f;
    float outlineOpacity = 0.45f;

    // SSR (Screen-Space Reflections)
    float ssrStepLength = 0.35f;
    float ssrThickness = 0.45f;
    float ssrMinSmoothness = 0.30f;
    float ssrIntensity = 0.65f;

    // Hexagonal Bokeh Depth of Field
    float dofFocalDistance = 25.0f;
    float dofFocalRegion = 12.0f;
    float dofApertureScale = 0.85f;
    float dofBlurRadius = 2.5f;
    float dofSkyDepth = 150.0f;

    // Eye Adaptation (Auto Exposure)
    float eyeKeyValue = 0.35f;
    float eyeMinExposure = 0.5f;
    float eyeMaxExposure = 2.0f;
    float eyeAdaptationSpeed = 1.0f;

    // HDR Glare, Bloom, Star Streaks & Lens Ghost
    float bloomThreshold = 1.0f;
    float bloomExposure = 1.0f;
    float bloomSoftKnee = 0.5f;
    float bloomIntensity = 0.30f;
    float bloomStarStrength = 0.25f;
    float bloomGhostStrength = 0.15f;
    float bloomStreakAttenuation = 0.85f;
    std::array<float, 3> bloomTint{1.0f, 1.0f, 1.0f};

    // Tonemapping & Color Grading (ray_controller.pmx parity via .txt)
    RayTonemapOperator tonemapOperator = RayTonemapOperator::Hejl2015;
    float exposure = 1.15f;
    float dispersion = 0.002f;
    float vignette = 0.18f;
    float contrast = 1.0f;
    float saturation = 1.03f;
    float gamma = 1.0f;
    float colorTemperatureKelvin = 6600.0f;
    std::array<float, 3> colorBalance{0.0f, 0.0f, 0.0f};

    // Anti-Aliasing
    RayAntiAliasingMode aaMode = RayAntiAliasingMode::FXAA;
    float aaEdgeThreshold = 0.166f;
    float aaEdgeThresholdMin = 0.0333f;
    float taaBlendWeight = 0.85f;
    bool svgfEnabled = false;
    bool svgfEnabledSpecified = false; // A valid svgf_enabled key was parsed.
    std::uint32_t svgfHistoryMax = 32;
    float svgfDepthRel = .05f;
    float svgfNormalDot = .9f;
    float svgfAlphaMin = .05f;

    // Hybrid Real-Time Ray Tracing (RenderGraph Compute/RayQuery passes).
    // All feature switches default OFF so the raster Ray-MMD baseline is unchanged.
    bool hybridRtEnabled = false;
    bool hybridRtShadows = false;
    bool hybridRtao = false;
    bool hybridSurfelGi = false;
    SurfelDebugView surfelDebug = SurfelDebugView::Off; // viewport only
    bool freezeSurfels = false;
    bool hybridSsrPtFallback = false;
    bool hybridSvgf = true;
    bool hybridHalfRes = false;
    float hybridSunAngularRadius = 0.0175f; // ~1 deg soft sun cone (0 = hard RT shadow)
    std::uint32_t hybridShadowSamples = 1;
    float hybridRtaoRadius = 2.0f;
    float hybridRtaoBias = 0.02f;
    float hybridRtaoIntensity = 1.0f;
    std::uint32_t hybridRtaoSamples = 2;
    std::uint32_t hybridSvgfAtrousIterations = 3;
    float hybridSvgfPhiColor = 4.0f;
    float hybridSvgfPhiNormal = 64.0f;
    float hybridSvgfPhiDepth = 1.5f;
    float hybridSvgfTemporalAlpha = 0.10f;
    std::uint32_t hybridSvgfMaxHistory = 32;
    float hybridSurfelCellSize = 0.5f;
    std::uint32_t hybridSurfelRaysPerSurfel = 6;
    std::uint32_t hybridSurfelTimeSlice = 1;
    // Maximum primary hemisphere rays per frame. Zero selects the automatic budget.
    std::uint32_t hybridSurfelRayBudget = 0;
    bool hybridSurfelRayGuiding = false;
    float hybridSurfelGiIntensity = 1.0f;
    float hybridSurfelMaxRadiance = 12.0f;
    std::uint32_t hybridSsrPtSamples = 1;
    float hybridSsrMaxRadiance = 16.0f;

    // Optional up to 4 analytic lights configured directly in ray.txt
    std::array<RayAnalyticLight, 4> lights{};

    // Optional per-material PBR overrides (keyed by subset index e.g. "0", "3", or "*")
    std::unordered_map<std::string, RayMaterialOverride> materialOverrides;
    // Base directory of loaded `.ray.txt` for resolving relative texture paths
    std::filesystem::path baseDir;
    // Parse-time provenance, never serialized: true when a loaded config
    // explicitly set a `sky_*` colour. Viewport-only display backdrops skip
    // projects with an explicit sky.
    bool skyColorExplicit = false;

    void SetAoMode(AmbientOcclusionMode mode) {
        if (mode == AmbientOcclusionMode::Inherit)
            return;
        enableSSDO = mode != AmbientOcclusionMode::Off;
        hybridRtao = mode == AmbientOcclusionMode::Rtao;
        useCortao = mode == AmbientOcclusionMode::Cortao;
    }

    AmbientOcclusionMode AoMode(bool allowRayTracing = true) const {
        if (!enableSSDO)
            return AmbientOcclusionMode::Off;
        if (allowRayTracing && hybridRtao)
            return AmbientOcclusionMode::Rtao;
        return useCortao ? AmbientOcclusionMode::Cortao : AmbientOcclusionMode::Gtao;
    }
};

// Set sampling budgets without changing the enabled effects or lighting.
void ApplyHybridQuality(RayConfig& config, HybridRtQuality quality);

// Parse `key = value` text into `out` (starting from `out`'s existing defaults).
// Unknown keys are ignored cleanly; malformed numeric values are recorded in
// `warning` without failing the whole load.
bool ParseRayConfigText(std::string_view text, RayConfig& out, std::string* warning = nullptr);

// Load a `.txt` configuration file from disk into `out`. Returns false only if
// the file cannot be opened.
bool LoadRayConfigFile(const std::filesystem::path& path, RayConfig& out,
                       std::string* warning = nullptr);

// Search standard sidecar `.txt` paths for a scene or model:
//   1. `<scenePath>.ray.txt`
//   2. `<sceneDir>/ray.txt`
//   3. `./ray.txt`
// If found, loads into `out` and sets `loadedPath` (optional). Returns true if
// any file was found and loaded; otherwise leaves `out` unchanged and returns false.
bool LoadRayConfigForScene(const std::filesystem::path& scenePath, RayConfig& out,
                           std::filesystem::path* loadedPath = nullptr,
                           std::string* warning = nullptr);

// Serialize a RayConfig back to human-readable `key = value` `.txt` format.
std::string SerializeRayConfigText(const RayConfig& config);

} // namespace mikudancestudio::ray
