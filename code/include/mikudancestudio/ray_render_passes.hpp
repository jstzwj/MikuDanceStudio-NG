#pragma once

#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/program.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics/types.hpp"
#include "mikudancestudio/ray_config.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mikudancestudio::ray {

class RayHybridRtResources;

// Shared 624-byte constant buffer layout mirroring `cbuffer RayConstants : register(b0)`
// in `src/render/shaders/ray_passes.hlsl`.
struct alignas(16) RayPassConstants {
    graphics::Matrix4x4 matWorld{};
    graphics::Matrix4x4 matView{};
    graphics::Matrix4x4 matProj{};
    graphics::Matrix4x4 matAux0{};
    graphics::Matrix4x4 matAux1{};
    graphics::Matrix4x4 matAux2{};
    graphics::Matrix4x4 matAux3{};
    graphics::Matrix4x4 matAux4{};
    float viewportParams[4]{};
    float param0[4]{};
    float param1[4]{};
    float param2[4]{};
    float param3[4]{};
    float param4[4]{};
    float param5[4]{};
};
static_assert(sizeof(RayPassConstants) == 624, "RayPassConstants must match HLSL b0 layout");

// Frame-level constants for the forward transparent pass (HLSL b1). Kept
// separate from RayPassConstants so every existing per-draw pass keeps its
// 624-byte b0 layout.
struct alignas(16) RayFrameConstants {
    graphics::Matrix4x4 cascadeViewProj[4]{};
    float sunDirIntensity[4]{}; // view-space xyz, w = intensity
    float sunColorParams[4]{};  // rgb, w = environment shadow strength
    float cascadeSplits[4]{};   // view-space cascade far distances
    float shadowParams[4]{};    // x = near bias, y = far bias, z = texel
    float iblSky[4]{};          // rgb, w = intensity
    float iblGround[4]{};
    float skyZenith[4]{};
    float skyHorizon[4]{};
    float skyGround[4]{};
    float skyParams[4]{};         // x = max range, y = rotation, z = exposure
    float fogParams[4]{};         // density, height falloff, base height, max distance
    float fogColor[4]{};          // rgb, w = Mie strength
    float fogSun[4]{};            // world-space sun xyz, w = Mie G
    float lightPosRange[4][4]{};  // view-space xyz, w = range
    float lightColorType[4][4]{}; // rgb * intensity, w = type
    float lightDirCone[4][4]{};   // view-space xyz, w = outer cone cos
    float lightParams[4][4]{};    // area radius, rect half height, inner cone, IES
    float lightFlags[4][4]{};     // x = enabled, y = tile + 1 or zero, z = bias, w = tile size
    graphics::Matrix4x4 lightShadowViewProj{};
    float lightShadowParams[4]{}; // reserved for b1 layout compatibility
    float transparentMisc[4]{};   // tanHalfFovX, tanHalfFovY, fog enabled
};
static_assert(sizeof(RayFrameConstants) == 880, "RayFrameConstants must match HLSL b1 layout");

// Per-draw PBR material parameters consumed by Ray G-Buffer, PSSM, SSAO, and Outline passes.
struct RayMaterialParams {
    std::array<float, 4> albedo{1.0f, 1.0f, 1.0f, 1.0f}; // sRGB rgb + alpha
    float smoothness = 0.5f;
    float metalness = 0.0f;
    float customDataA = 0.0f; // skin/SSS strength, clearcoat, glass IOR scale, etc.
    RayShadingModel shadingModel = RayShadingModel::Default;
    std::array<float, 3> specularF0{0.04f, 0.04f, 0.04f};
    float emissiveIntensity = 0.0f;
    float ssaoVisibility = 1.0f;
    std::array<float, 3> customDataB{0.0f, 0.0f, 0.0f}; // SSS tint, cloth fuzz, emissive color
    float glassIor = 1.5f;
    float glassExtinction = 0.8f;
    float matcapIntensity = 0.0f;
    bool castShadow = true;
    bool drawOutline = false;
    bool doubleSided = false;
    std::array<float, 3> outlineColor{0.12f, 0.08f, 0.10f};
    float outlineWidth = 0.025f;
    float outlineOpacity = 0.85f;
    float normalScale = 1.0f;
    float parallaxScale = 0.0f;
    std::uint8_t sphereMode = 0;
    std::array<float, 4> sphereMultiply{1, 1, 1, 1}, sphereAdd{};
};

struct RayMeshDraw {
    graphics::MeshHandle mesh{};
    // Optional pre-expanded MMD edge geometry (same index buffer as `mesh`).
    // When present the outline pass draws it verbatim in model space, so PMX
    // per-vertex edge scales survive the GPU path.
    graphics::MeshHandle outlineMesh{};
    // Optional per-frame dynamic motion mesh (same index buffer as `mesh`) where
    // POSITION holds current local position and NORMAL holds previous-frame local position.
    graphics::MeshHandle motionMesh{};
    graphics::Matrix4x4 world{};
    graphics::Matrix4x4 prevWorld{};
    bool hasPrevWorld = false;
    graphics::TextureHandle albedoTexture{};    // Falls back to white texture when unset
    graphics::TextureHandle matcapTexture{};    // Falls back to checker texture when unset
    graphics::TextureHandle normalTexture{};    // Optional tangent-space normal map
    graphics::TextureHandle roughnessTexture{}; // Optional roughness map (1 - smoothness)
    graphics::TextureHandle metallicTexture{};  // Optional metalness map
    graphics::TextureHandle aoTexture{};        // Optional ambient occlusion map
    graphics::TextureHandle emissiveTexture{};  // Optional emissive map
    graphics::TextureHandle heightTexture{};    // Optional parallax occlusion height map
    graphics::TextureHandle sphereTexture{};    // PMX view-normal sphere map
    RayMaterialParams material{};
    // MMD additive ("Add"/加算) material. Additive draws are shaded in the
    // forward transparent pass and resolved as premultiplied light instead of
    // alpha coverage, so they never occlude the scene behind them.
    bool additive = false;
    bool transparent = false;
    // Camera mesh passes only. Shadows and expanded outlines have different coverage.
    bool cameraVisible = true;
    std::array<float, 4> screenUv{};
};

struct RayCameraParams {
    graphics::Matrix4x4 view{};
    graphics::Matrix4x4 viewInverse{};
    graphics::Matrix4x4 proj{};
    float tanHalfFovX = 0.35726f;
    float tanHalfFovY = 0.26795f;
    float nearZ = 0.5f;
    float farZ = 200.0f;
};

struct RaySceneInputs {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    RayCameraParams camera{};
    // Optional previous-frame camera matrices for rigid + skinned motion vectors.
    bool hasPrevCamera = false;
    std::uint32_t gtaoFrameIndex = 0;
    graphics::Matrix4x4 prevView{};
    graphics::Matrix4x4 prevViewProj{};
    RayConfig config{};
    std::vector<RayMeshDraw> draws;
    // Optional pre-computed 4-cascade light view/proj matrices. When
    // useCustomCascades is false, cascades are derived automatically from
    // config.sunDirection and config.cascadeExtents.
    bool useCustomCascades = false;
    graphics::Matrix4x4 lightView{};
    std::array<graphics::Matrix4x4, 4> cascadeProj{};
    std::array<graphics::Matrix4x4, 4> cascadeViewProj{};
    float shadowNearZ = 1.0f;
    float shadowFarZ = 60.0f;
    // Optional explicit analytic light list (overrides config.lights when non-empty).
    std::vector<RayAnalyticLight> extraLights;
    // Optional camera jitter offset for TAA (in UV units).
    std::array<float, 2> taaJitterUv{0.0f, 0.0f};
    // Optional equirectangular RGBM HDR environment map texture + maxRange (> 0 enables HDR skybox/IBL).
    graphics::TextureHandle skyboxTexture{};
    float skyboxMaxRange = 0.0f;
    // Source rows above the GGX atlas. Zero for a standalone environment texture.
    std::uint32_t skyboxSourceHeight = 0;
    // Optional per-light IES angular profile LUT textures (indexed parallel to config.lights[0..3]).
    std::array<graphics::TextureHandle, 4> lightIesTextures{};
    std::uint32_t lightShadowMapSize = 512;
    // Viewport-only display sky (W-28): when set, the visible procedural sky
    // (ForwardSkyPS) uses this linear colour for all three bands. RayConfig,
    // IBL, reflections, fog and RT keep their existing values.
    std::optional<std::array<float, 3>> displaySkyLinear;
};

// The three ForwardSkyPS band colours (zenith, horizon, ground). Display-only
// backdrop override applies only without a skybox.
inline std::array<std::array<float, 3>, 3> RayForwardSkyColors(const RaySceneInputs& scene) {
    if (scene.displaySkyLinear && !scene.skyboxTexture)
        return {*scene.displaySkyLinear, *scene.displaySkyLinear, *scene.displaySkyLinear};
    return {scene.config.skyZenithColor, scene.config.skyHorizonColor, scene.config.skyGroundColor};
}

// User-layer program/material/utility cache owning compiled SPIR-V+HLSL Ray-MMD
// shader programs, fullscreen triangle mesh, and default white/checker textures.
class RayProgramLibrary {
public:
    RayProgramLibrary() = default;
    ~RayProgramLibrary();
    RayProgramLibrary(const RayProgramLibrary&) = delete;
    RayProgramLibrary& operator=(const RayProgramLibrary&) = delete;

    bool Initialize(std::string& reason);
    void Shutdown();
    bool Ready() const { return ready_; }

    graphics::MeshHandle FullscreenMesh() const { return fullscreenMesh_; }
    graphics::TextureHandle WhiteTexture() const { return whiteTex_; }
    graphics::TextureHandle CheckerTexture() const { return checkerTex_; }
    graphics::TextureHandle FlatNormalTexture() const { return flatNormalTex_; }
    graphics::TextureHandle LtcTable() const { return ltcTable_; }
    graphics::TextureHandle CortaoTable() const { return cortaoTable_; }
    graphics::TextureHandle SmaaAreaTexture() const { return smaaAreaTex_; }
    graphics::TextureHandle SmaaSearchTexture() const { return smaaSearchTex_; }

    // Materials indexed by logical pass pipeline state
    graphics::MaterialHandle ForwardSkyMat() const { return matForwardSky_; }
    graphics::MaterialHandle ForwardMeshMat(bool doubleSided = false) const {
        return doubleSided ? matForwardMeshDouble_ : matForwardMesh_;
    }
    graphics::MaterialHandle GBufferOpaqueMat(bool doubleSided = false) const {
        return doubleSided ? matGBufferOpaqueDouble_ : matGBufferOpaque_;
    }
    graphics::MaterialHandle GBufferAlphaMat(bool doubleSided = false) const {
        return doubleSided ? matGBufferAlphaDouble_ : matGBufferAlpha_;
    }
    graphics::MaterialHandle PSSMCascadeMat() const { return matPSSM_; }
    graphics::MaterialHandle SSAOVisibilityMat() const { return matSSAOVis_; }
    graphics::MaterialHandle IBLProbeMat() const { return matIBL_; }
    graphics::MaterialHandle MultiLightOpaqueMat() const { return matMultiLightOpaque_; }
    graphics::MaterialHandle MultiLightAlphaMat() const { return matMultiLightAlpha_; }
    graphics::MaterialHandle VolumetricFogMat() const { return matFog_; }
    graphics::MaterialHandle OutlineMat() const { return matOutline_; }
    graphics::MaterialHandle MotionVectorMat(bool doubleSided = false) const {
        return doubleSided ? matMotionVectorDouble_ : matMotionVector_;
    }

    graphics::MaterialHandle SunShadowGenMat() const { return matSunShadowGen_; }
    graphics::MaterialHandle ShadowBlurMat() const { return matShadowBlur_; }
    graphics::MaterialHandle GTAOTemporalMat() const { return matGtaoTemporal_; }
    graphics::MaterialHandle GTAOHistoryMat() const { return matGtaoHistory_; }
    graphics::MaterialHandle CORTAOMat() const { return matCortao_; }
    graphics::MaterialHandle GTAOMat() const { return matGTAO_; }
    graphics::MaterialHandle GTAOBlurMat() const { return matGTAOBlur_; }
    graphics::MaterialHandle DeferredOpaqueMat() const { return matDeferredOpaque_; }
    graphics::MaterialHandle SSSSStencilMat() const { return matSSSSStencil_; }
    graphics::MaterialHandle SSSSBlurMat() const { return matSSSSBlur_; }
    graphics::MaterialHandle SSSSAlbedoMat() const { return matSSSSAlbedo_; }
    graphics::MaterialHandle SSSSSpecAddMat() const { return matSSSSSpecAdd_; }
    graphics::MaterialHandle DeferredTransparentMat() const { return matDeferredTransparent_; }
    graphics::MaterialHandle TransparentForwardMat(bool doubleSided = false) const {
        return doubleSided ? matTransparentForwardDouble_ : matTransparentForward_;
    }
    graphics::MaterialHandle TransparentCompositeMat() const { return matTransparentComposite_; }
    graphics::MaterialHandle OutlineCompositeMat() const { return matOutlineComposite_; }
    graphics::MaterialHandle SSRTraceMat() const { return matSSRTrace_; }
    graphics::MaterialHandle GaussianBlurMat() const { return matGaussianBlur_; }
    graphics::MaterialHandle SSRCombineMat() const { return matSSRCombine_; }

    graphics::MaterialHandle BokehCoCMat() const { return matBokehCoC_; }
    graphics::MaterialHandle BokehHexBlur1Mat() const { return matBokehHexBlur1_; }
    graphics::MaterialHandle BokehHexGatherMat() const { return matBokehHexGather_; }
    graphics::MaterialHandle EyeLogLumMat() const { return matEyeLogLum_; }
    graphics::MaterialHandle EyeAdaptMat() const { return matEyeAdapt_; }
    graphics::MaterialHandle GlareDetectMat() const { return matGlareDetect_; }
    graphics::MaterialHandle StarStreakMat() const { return matStarStreak_; }
    graphics::MaterialHandle GhostGlareCompMat() const { return matGhostGlareComp_; }
    graphics::MaterialHandle HDRTonemapMat() const { return matHDRTonemap_; }
    graphics::MaterialHandle AntiAliasingMat() const { return matAA_; }
    graphics::MaterialHandle SmaaEdgeMat() const { return matSmaaEdge_; }
    graphics::MaterialHandle SmaaWeightMat() const { return matSmaaWeight_; }
    graphics::MaterialHandle SmaaBlendMat() const { return matSmaaBlend_; }
    graphics::MaterialHandle CopyMat() const { return matCopy_; }

private:
    bool ready_ = false;
    graphics::MeshHandle fullscreenMesh_{};
    graphics::TextureHandle whiteTex_{};
    graphics::TextureHandle checkerTex_{};
    graphics::TextureHandle flatNormalTex_{};
    graphics::TextureHandle ltcTable_{};
    graphics::TextureHandle cortaoTable_{};
    graphics::TextureHandle smaaAreaTex_{};
    graphics::TextureHandle smaaSearchTex_{};
    std::vector<graphics::ProgramHandle> programs_;
    std::vector<graphics::MaterialHandle> materials_;

    graphics::MaterialHandle matForwardSky_{};
    graphics::MaterialHandle matForwardMesh_{};
    graphics::MaterialHandle matForwardMeshDouble_{};
    graphics::MaterialHandle matGBufferOpaque_{};
    graphics::MaterialHandle matGBufferOpaqueDouble_{};
    graphics::MaterialHandle matGBufferAlpha_{};
    graphics::MaterialHandle matGBufferAlphaDouble_{};
    graphics::MaterialHandle matPSSM_{};
    graphics::MaterialHandle matSSAOVis_{};
    graphics::MaterialHandle matIBL_{};
    graphics::MaterialHandle matMultiLightOpaque_{};
    graphics::MaterialHandle matMultiLightAlpha_{};
    graphics::MaterialHandle matFog_{};
    graphics::MaterialHandle matOutline_{};
    graphics::MaterialHandle matMotionVector_{};
    graphics::MaterialHandle matMotionVectorDouble_{};

    graphics::MaterialHandle matSunShadowGen_{};
    graphics::MaterialHandle matShadowBlur_{};
    graphics::MaterialHandle matGtaoTemporal_{};
    graphics::MaterialHandle matGtaoHistory_{};
    graphics::MaterialHandle matCortao_{};
    graphics::MaterialHandle matGTAO_{};
    graphics::MaterialHandle matGTAOBlur_{};
    graphics::MaterialHandle matDeferredOpaque_{};
    graphics::MaterialHandle matSSSSStencil_{};
    graphics::MaterialHandle matSSSSBlur_{};
    graphics::MaterialHandle matSSSSAlbedo_{};
    graphics::MaterialHandle matSSSSSpecAdd_{};
    graphics::MaterialHandle matDeferredTransparent_{};
    graphics::MaterialHandle matTransparentForward_{};
    graphics::MaterialHandle matTransparentForwardDouble_{};
    graphics::MaterialHandle matTransparentComposite_{};
    graphics::MaterialHandle matOutlineComposite_{};
    graphics::MaterialHandle matSSRTrace_{};
    graphics::MaterialHandle matGaussianBlur_{};
    graphics::MaterialHandle matSSRCombine_{};

    graphics::MaterialHandle matBokehCoC_{};
    graphics::MaterialHandle matBokehHexBlur1_{};
    graphics::MaterialHandle matBokehHexGather_{};
    graphics::MaterialHandle matEyeLogLum_{};
    graphics::MaterialHandle matEyeAdapt_{};
    graphics::MaterialHandle matGlareDetect_{};
    graphics::MaterialHandle matStarStreak_{};
    graphics::MaterialHandle matGhostGlareComp_{};
    graphics::MaterialHandle matHDRTonemap_{};
    graphics::MaterialHandle matAA_{};
    graphics::MaterialHandle matSmaaEdge_{};
    graphics::MaterialHandle matSmaaWeight_{};
    graphics::MaterialHandle matSmaaBlend_{};
    graphics::MaterialHandle matCopy_{};
};

// Shared blackboard of RenderGraph texture handles flowing across all 19 Ray-MMD passes.
struct RayGraphHandles {
    graphics::RenderGraphTextureHandle depthMain{};
    graphics::RenderGraphTextureHandle scnMap{};
    std::array<graphics::RenderGraphTextureHandle, 4> gbufferOpaque{}; // GB1..4
    std::array<graphics::RenderGraphTextureHandle, 4> gbufferAlpha{};  // GB5..8
    std::array<graphics::RenderGraphTextureHandle, 4> pssm{};          // PSSM1..4
    graphics::RenderGraphTextureHandle shadowDepth{};
    graphics::RenderGraphTextureHandle lightShadowMap{};
    std::uint32_t lightShadowTileSize = 0;
    graphics::RenderGraphTextureHandle ssaoVisibility{};
    graphics::RenderGraphTextureHandle envLight{};
    graphics::RenderGraphTextureHandle envLightAlpha{};
    graphics::RenderGraphTextureHandle lightDiff{};
    graphics::RenderGraphTextureHandle lightSpec{};
    graphics::RenderGraphTextureHandle lightAlpha{};
    graphics::RenderGraphTextureHandle fogMap{};
    graphics::RenderGraphTextureHandle outlineMap{};
    graphics::RenderGraphTextureHandle motionVectorMap{};
    graphics::RenderGraphTextureHandle shadowMap{};
    graphics::RenderGraphTextureHandle ssdoMap{};
    // Optional hybrid RT compute outputs (sampleable directly by deferred passes).
    graphics::ComputeTextureHandle hybridShadowTex{};
    graphics::ComputeTextureHandle hybridSsdoTex{};
    graphics::ComputeTextureHandle hybridGiTex{};
    graphics::ComputeTextureHandle hybridReflectionTex{};
    graphics::ComputeTextureHandle hybridGlassTex{};
    graphics::RenderGraphTextureHandle glassMask{};
    graphics::RenderGraphTextureHandle shadingTemp{};
    graphics::RenderGraphTextureHandle shadingSpec{};
    graphics::RenderGraphTextureHandle transparentColor{};
    graphics::RenderGraphTextureHandle shadingMap{};
    graphics::RenderGraphTextureHandle shadingAfterTransparent{};
    graphics::RenderGraphTextureHandle shadingAfterSSR{};
    graphics::RenderGraphTextureHandle bokehOut{};
    graphics::RenderGraphTextureHandle eyeAdapt{};
    graphics::RenderGraphTextureHandle eyePrev{};
    graphics::RenderGraphTextureHandle bloomComp{};
    graphics::RenderGraphTextureHandle tonemapLdr{};
    graphics::RenderGraphTextureHandle smaaEdges{};
    graphics::RenderGraphTextureHandle smaaWeights{};
    graphics::RenderGraphTextureHandle finalAa{};
    graphics::RenderGraphTextureHandle aaHistory{};
    graphics::RenderGraphTextureHandle gtaoHistory{};
};

// Math helpers shared by Stage 1/2/3 passes and tests (row-major, LH).
graphics::Matrix4x4 RayIdentityMatrix();
graphics::Matrix4x4 RayMultiplyMatrix(const graphics::Matrix4x4& a, const graphics::Matrix4x4& b);
graphics::Matrix4x4 RayLookAtLH(const std::array<float, 3>& eye, const std::array<float, 3>& at,
                                const std::array<float, 3>& up);
graphics::Matrix4x4 RayPerspectiveFovLH(float fovYRadians, float aspect, float zn, float zf);
graphics::Matrix4x4 RayOrthoLH(float width, float height, float zn, float zf);
graphics::Matrix4x4 RayOrthoOffCenterLH(float left, float right, float bottom, float top, float zn,
                                        float zf);
graphics::Matrix4x4 RayInverseRigid(const graphics::Matrix4x4& m);
std::array<float, 2> RayHaltonJitterUv(std::uint32_t frameIndex, std::uint32_t width,
                                       std::uint32_t height);
graphics::Matrix4x4 RayApplyProjectionJitter(const graphics::Matrix4x4& proj,
                                             const std::array<float, 2>& jitterUv);
bool RayComputeAnalyticLightShadowMatrix(const RayAnalyticLight& light,
                                         graphics::Matrix4x4& outView, graphics::Matrix4x4& outProj,
                                         graphics::Matrix4x4& outViewProj);
void RayComputeSunCascades(const RaySceneInputs& scene, graphics::Matrix4x4& outLightView,
                           std::array<graphics::Matrix4x4, 4>& outProj,
                           std::array<graphics::Matrix4x4, 4>& outViewProj);
std::array<float, 3> RayNormalize3(const std::array<float, 3>& v);
std::array<float, 3> RayTransformDir(const std::array<float, 3>& dir, const graphics::Matrix4x4& m);
std::array<float, 3> RayTransformPoint(const std::array<float, 3>& p, const graphics::Matrix4x4& m);

// ============================================================================
// STAGE 1 RenderGraphPass Classes (Passes 1 - 8)
// ============================================================================

// Pass 1: Sky dome + forward base matcap meshes -> ScnMap (RGBA16F) + DepthMain
class RayForwardBasePass final : public graphics::RenderGraphPass {
public:
    RayForwardBasePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                       RayGraphHandles& handles,
                       graphics::RenderGraphTextureHandle outputScnMap = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    graphics::RenderGraphTextureHandle outputScnMap_{};
};

// Pass 2: Dual 4-MRT G-Buffer (Opaque GB1..4 + Transparent GB5..8)
class RayGBufferOpaquePass final : public graphics::RenderGraphPass {
public:
    RayGBufferOpaquePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                         RayGraphHandles& handles,
                         std::array<graphics::RenderGraphTextureHandle, 4> outputs = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    std::array<graphics::RenderGraphTextureHandle, 4> outputs_{};
};

class RayGBufferAlphaPass final : public graphics::RenderGraphPass {
public:
    RayGBufferAlphaPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                        RayGraphHandles& handles,
                        std::array<graphics::RenderGraphTextureHandle, 4> outputs = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    std::array<graphics::RenderGraphTextureHandle, 4> outputs_{};
};

// Convenience wrapper that adds both RayGBufferOpaquePass and RayGBufferAlphaPass.
void AddRayGBufferPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                         const RaySceneInputs& scene, RayGraphHandles& handles,
                         std::array<graphics::RenderGraphTextureHandle, 4> opaqueOutputs = {},
                         std::array<graphics::RenderGraphTextureHandle, 4> alphaOutputs = {});

// Pass 3: Single PSSM Cascade Depth Map (R32F) — instantiate for cascade 0..3
class RayPSSMCascadePass final : public graphics::RenderGraphPass {
public:
    RayPSSMCascadePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                       RayGraphHandles& handles, std::uint32_t cascadeIndex,
                       graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    std::uint32_t cascadeIndex_ = 0;
    graphics::RenderGraphTextureHandle outputTarget_{};
};

// Pass 4: SSAO per-material visibility mask (R8Unorm)
class RaySSAOVisibilityPass final : public graphics::RenderGraphPass {
public:
    RaySSAOVisibilityPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                          RayGraphHandles& handles,
                          graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    graphics::RenderGraphTextureHandle outputTarget_{};
};

// Pass 5: IBL Sky Lighting Probe (Checkerboard YCbCr EnvLightMap or EnvLightAlphaMap)
class RayIBLProbePass final : public graphics::RenderGraphPass {
public:
    RayIBLProbePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                    RayGraphHandles& handles, bool alphaLayer = false,
                    graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    bool alphaLayer_ = false;
    graphics::RenderGraphTextureHandle outputTarget_{};
};

// Pass 6: Multi-Light Analytic & Area Light Accumulation (Opaque Diff+Spec or Alpha)
class RayMultiLightPass final : public graphics::RenderGraphPass {
public:
    RayMultiLightPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                      RayGraphHandles& handles, bool alphaLayer = false,
                      graphics::RenderGraphTextureHandle outputDiffOrAlpha = {},
                      graphics::RenderGraphTextureHandle outputSpec = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    bool alphaLayer_ = false;
    graphics::RenderGraphTextureHandle ao_{};
    graphics::RenderGraphTextureHandle outputDiffOrAlpha_{};
    graphics::RenderGraphTextureHandle outputSpec_{};
};

// Pass 7: Volumetric & Atmospheric Height Fog (FogMap RGBA16F)
class RayVolumetricFogPass final : public graphics::RenderGraphPass {
public:
    RayVolumetricFogPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                         RayGraphHandles& handles,
                         graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    graphics::RenderGraphTextureHandle outputTarget_{};
};

// Pass 8: Backface Extruded Silhouette Outline (OutlineMap RGBA8)
class RayOutlinePass final : public graphics::RenderGraphPass {
public:
    RayOutlinePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                   RayGraphHandles& handles, graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    graphics::RenderGraphTextureHandle outputTarget_{};
};

// Per-pixel rigid + skinned/morphed motion vectors (prevUv - currUv, prevViewZ, valid)
class RayMotionVectorPass final : public graphics::RenderGraphPass {
public:
    RayMotionVectorPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                        RayGraphHandles& handles);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
};

// ============================================================================
// STAGE 2 RenderGraphPass Classes (Passes 9 - 14)
// ============================================================================

// Pass 9: Sun Shadow Reconstruction (4-cascade PCF + contact shadow + bilateral blur)
class RaySunShadowPass final : public graphics::RenderGraphPass {
public:
    enum class SubStage {
        Generate,
        BlurX,
        BlurY
    };
    RaySunShadowPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                     RayGraphHandles& handles, SubStage stage,
                     graphics::RenderGraphTextureHandle inputTex = {},
                     graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    SubStage stage_ = SubStage::Generate;
    graphics::RenderGraphTextureHandle inputTex_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
};

void AddRaySunShadowPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                           const RaySceneInputs& scene, RayGraphHandles& handles,
                           graphics::RenderGraphTextureHandle outputShadowMap = {});

// Pass 10: GTAO or CORTAO with shared bilateral filtering and temporal reuse
class RayGTAOPass final : public graphics::RenderGraphPass {
public:
    enum class SubStage {
        Compute,
        BlurX,
        BlurY,
        Temporal,
        Store
    };
    RayGTAOPass(const RayProgramLibrary& lib, const RaySceneInputs& scene, RayGraphHandles& handles,
                SubStage stage, graphics::RenderGraphTextureHandle inputTex = {},
                graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    SubStage stage_ = SubStage::Compute;
    graphics::RenderGraphTextureHandle inputTex_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
};

void AddRayGTAOPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                      const RaySceneInputs& scene, RayGraphHandles& handles,
                      graphics::RenderGraphTextureHandle outputAO = {});

// Pass 11: Deferred Opaque Multi-Model PBR Shading
class RayDeferredOpaquePass final : public graphics::RenderGraphPass {
public:
    RayDeferredOpaquePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                          RayGraphHandles& handles,
                          graphics::RenderGraphTextureHandle outputDiff = {},
                          graphics::RenderGraphTextureHandle outputSpec = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    graphics::RenderGraphTextureHandle outputDiff_{};
    graphics::RenderGraphTextureHandle outputSpec_{};
};

// Pass 12: Screen-Space Subsurface Scattering (Stencil + Jimenez Blur + Albedo Mod + Spec Add)
class RaySSSSPass final : public graphics::RenderGraphPass {
public:
    enum class SubStage {
        StencilMark,
        BlurX,
        BlurY,
        AlbedoModulate,
        SpecularAdd
    };
    RaySSSSPass(const RayProgramLibrary& lib, const RaySceneInputs& scene, RayGraphHandles& handles,
                SubStage stage, graphics::RenderGraphTextureHandle inputTex = {},
                graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    SubStage stage_ = SubStage::StencilMark;
    graphics::RenderGraphTextureHandle inputTex_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
};

void AddRaySSSSPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                      const RaySceneInputs& scene, RayGraphHandles& handles,
                      graphics::RenderGraphTextureHandle outputOut = {});

// Hybrid transparency (deferred opaque + forward transparent). The forward
// pass shades every transparent draw with its own sun/IBL/analytic lighting and
// writes premultiplied color + coverage; overlapping layers therefore resolve
// through standard alpha compositing instead of a single deferred layer.
class RayTransparentForwardPass final : public graphics::RenderGraphPass {
public:
    RayTransparentForwardPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                              RayGraphHandles& handles,
                              graphics::RenderGraphTextureHandle outputTarget = {},
                              bool glassMaskOnly = false);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    graphics::RenderGraphTextureHandle outputTarget_{};
    bool glassMaskOnly_;
};

// Resolves the forward transparent target over the shaded opaque scene, then
// applies opaque emissive and fog (the outline composite stays a separate pass).
class RayTransparentCompositePass final : public graphics::RenderGraphPass {
public:
    RayTransparentCompositePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                RayGraphHandles& handles,
                                graphics::RenderGraphTextureHandle inputTransparent = {},
                                graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    graphics::RenderGraphTextureHandle inputTransparent_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
};

void AddRayTransparentPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                             const RaySceneInputs& scene, RayGraphHandles& handles,
                             graphics::RenderGraphTextureHandle outputTarget = {});

// Pass 13: Deferred Transparent + Glass Refraction + Fog + Emissive + Outline Composite
class RayDeferredTransparentPass final : public graphics::RenderGraphPass {
public:
    RayDeferredTransparentPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                               RayGraphHandles& handles, bool outlineCompositeStage = false,
                               graphics::RenderGraphTextureHandle inputShading = {},
                               graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    bool outlineCompositeStage_ = false;
    graphics::RenderGraphTextureHandle inputShading_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
};

void AddRayDeferredTransparentPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                                     const RaySceneInputs& scene, RayGraphHandles& handles,
                                     graphics::RenderGraphTextureHandle outputTarget = {});

// Pass 14: Screen-Space Reflections (Cone Trace + Half-Res Blur + Combine)
class RaySSRPass final : public graphics::RenderGraphPass {
public:
    enum class SubStage {
        ConeTrace,
        BlurX,
        BlurY,
        Combine
    };
    RaySSRPass(const RayProgramLibrary& lib, const RaySceneInputs& scene, RayGraphHandles& handles,
               SubStage stage, graphics::RenderGraphTextureHandle inputA = {},
               graphics::RenderGraphTextureHandle inputB = {},
               graphics::RenderGraphTextureHandle outputTarget = {}, bool hybridMode = false);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    SubStage stage_ = SubStage::ConeTrace;
    graphics::RenderGraphTextureHandle inputA_{};
    graphics::RenderGraphTextureHandle inputB_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
    bool hybridMode_ = false;
};

void AddRaySSRPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                     const RaySceneInputs& scene, RayGraphHandles& handles,
                     graphics::RenderGraphTextureHandle outputTarget = {});

// ============================================================================
// STAGE 3 RenderGraphPass Classes (Passes 15 - 19)
// ============================================================================

// Pass 15: Hexagonal Bokeh Depth of Field (CoC + Dual-Axis Blur + Hex Gather)
class RayBokehDOFPass final : public graphics::RenderGraphPass {
public:
    enum class SubStage {
        CoC,
        HexBlur1,
        HexGather
    };
    RayBokehDOFPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                    RayGraphHandles& handles, SubStage stage,
                    graphics::RenderGraphTextureHandle inputA = {},
                    graphics::RenderGraphTextureHandle inputB = {},
                    graphics::RenderGraphTextureHandle inputC = {},
                    graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    SubStage stage_ = SubStage::CoC;
    graphics::RenderGraphTextureHandle inputA_{};
    graphics::RenderGraphTextureHandle inputB_{};
    graphics::RenderGraphTextureHandle inputC_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
};

void AddRayBokehDOFPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                          const RaySceneInputs& scene, RayGraphHandles& handles,
                          graphics::RenderGraphTextureHandle outputTarget = {});

// Pass 16: Eye Adaptation / Auto Exposure (16x16 LogLum + 1x1 Temporal Adapt)
class RayEyeAdaptationPass final : public graphics::RenderGraphPass {
public:
    enum class SubStage {
        LogLuminance,
        Adapt
    };
    RayEyeAdaptationPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                         RayGraphHandles& handles, SubStage stage,
                         graphics::RenderGraphTextureHandle inputA = {},
                         graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    SubStage stage_ = SubStage::LogLuminance;
    graphics::RenderGraphTextureHandle inputA_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
};

void AddRayEyeAdaptationPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                               const RaySceneInputs& scene, RayGraphHandles& handles,
                               graphics::RenderGraphTextureHandle prevAdapt = {},
                               graphics::RenderGraphTextureHandle outputTarget = {});

// Pass 17: HDR Glare, 3-Level Bloom Pyramid, Star Streaks & Lens Ghost
class RayBloomGlarePass final : public graphics::RenderGraphPass {
public:
    enum class SubStage {
        GlareDetect,
        Blur1X,
        Blur1Y,
        Blur2X,
        Blur2Y,
        Blur3X,
        Blur3Y,
        StarStreak,
        GhostGlareComp
    };
    RayBloomGlarePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                      RayGraphHandles& handles, SubStage stage,
                      std::array<graphics::RenderGraphTextureHandle, 4> inputs = {},
                      graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    SubStage stage_ = SubStage::GlareDetect;
    std::array<graphics::RenderGraphTextureHandle, 4> inputs_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
};

void AddRayBloomGlarePasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                            const RaySceneInputs& scene, RayGraphHandles& handles,
                            graphics::RenderGraphTextureHandle outputTarget = {});

// Pass 18: Chromatic Dispersion, Color Grading & 7 Filmic Tonemappers
class RayTonemapColorGradingPass final : public graphics::RenderGraphPass {
public:
    RayTonemapColorGradingPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                               RayGraphHandles& handles,
                               graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    graphics::RenderGraphTextureHandle outputTarget_{};
};

// One tile per spot light, six per omnidirectional light.
class RayLightShadowPass final : public graphics::RenderGraphPass {
public:
    RayLightShadowPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                       RayGraphHandles& handles, std::vector<RayAnalyticLight> casters);
    RayLightShadowPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                       RayGraphHandles& handles, const RayAnalyticLight& light,
                       graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    std::vector<RayAnalyticLight> casters_;
    std::uint32_t columns_ = 1;
    bool singleProjection_ = false;
    graphics::RenderGraphTextureHandle outputTarget_{};
};

// Pass 19: Post Anti-Aliasing (Off / FXAA / TAA) + True 3-Pass LUT SMAA
class RayAntiAliasingPass final : public graphics::RenderGraphPass {
public:
    RayAntiAliasingPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                        RayGraphHandles& handles,
                        graphics::RenderGraphTextureHandle historyTex = {},
                        graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    graphics::RenderGraphTextureHandle historyTex_{};
    graphics::RenderGraphTextureHandle outputTarget_{};
};

// True 3-Pass LUT-based SMAA (EdgeDetection -> BlendingWeightCalculation -> NeighborhoodBlending)
class RaySMAAPass final : public graphics::RenderGraphPass {
public:
    enum class SubStage : std::uint8_t {
        EdgeDetect = 0,
        BlendWeight = 1,
        NeighborhoodBlend = 2
    };
    RaySMAAPass(const RayProgramLibrary& lib, const RaySceneInputs& scene, RayGraphHandles& handles,
                SubStage stage, graphics::RenderGraphTextureHandle outputTarget = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayProgramLibrary& lib_;
    const RaySceneInputs& scene_;
    RayGraphHandles& handles_;
    SubStage stage_ = SubStage::EdgeDetect;
    graphics::RenderGraphTextureHandle outputTarget_{};
};

void AddRaySMAAPasses(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                      const RaySceneInputs& scene, RayGraphHandles& handles,
                      graphics::RenderGraphTextureHandle outputTarget = {});

// Optional per-pass imported targets so unit / A-B harnesses can ReadTarget()
// any intermediate or final pass output from a full RayPipelineRenderGraph run.
struct RayPipelineImports {
    graphics::RenderTextureHandle mainDepth{};
    graphics::RenderTextureHandle scnMap{};
    std::array<graphics::RenderTextureHandle, 4> gbufferOpaque{};
    std::array<graphics::RenderTextureHandle, 4> gbufferAlpha{};
    std::array<graphics::RenderTextureHandle, 4> pssm{};
    graphics::RenderTextureHandle ssaoVisibility{};
    graphics::RenderTextureHandle envLight{};
    graphics::RenderTextureHandle lightDiff{};
    graphics::RenderTextureHandle lightSpec{};
    graphics::RenderTextureHandle fogMap{};
    graphics::RenderTextureHandle outlineMap{};
    graphics::RenderTextureHandle shadowMap{};
    graphics::RenderTextureHandle ssdoMap{};
    graphics::RenderTextureHandle shadingTemp{};
    graphics::RenderTextureHandle shadingSpec{};
    graphics::RenderTextureHandle ssssOut{};
    graphics::RenderTextureHandle deferredTransparentOut{};
    graphics::RenderTextureHandle transparentColor{};
    graphics::RenderTextureHandle ssrOut{};
    graphics::RenderTextureHandle bokehOut{};
    graphics::RenderTextureHandle eyeAdaptPrev{};
    graphics::RenderTextureHandle eyeAdaptOut{};
    graphics::RenderTextureHandle bloomComp{};
    graphics::RenderTextureHandle tonemapLdr{};
    graphics::RenderTextureHandle aaHistory{};
    // RGBA16F: depth, packed geometric and bent normals, visibility.
    graphics::RenderTextureHandle gtaoHistory{};
    graphics::RenderTextureHandle finalOutput{};
    // Optional live GPU hybrid RT resources (RT Shadow / RTAO / SVGF / SurfelGI / SSR fallback).
    // When non-null and enabled in RayConfig, BuildRayPipelineGraph replaces the
    // corresponding raster passes with user-layer Compute/RayQuery RenderGraph passes.
    RayHybridRtResources* hybrid = nullptr;
};

// Builds the complete 19-pass Ray-MMD RenderGraph (Stages 1 -> 2 -> 3) into `graph`,
// setting `graph.SetFinalOutput(...)` to the final anti-aliased RGBA8 target.
bool BuildRayPipelineGraph(graphics::RenderGraph& graph, const RayProgramLibrary& lib,
                           const RaySceneInputs& scene, RayGraphHandles& handles,
                           const RayPipelineImports& imports = {});

} // namespace mikudancestudio::ray
