#pragma once

#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/ray_pt_passes.hpp"
#include "mikudancestudio/ray_render_passes.hpp"
#include "mikudancestudio/scene_render_list.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mikudancestudio::ray {

// Extracts world-space triangle geometry (and optional PBR material table) from
// a SceneRenderList so hybrid RT passes can build a TLAS or Compute-BVH.
bool ExtractRayPTMeshFromSceneRenderList(const render::SceneRenderList& sceneList,
                                         RayPTMesh& outMesh,
                                         std::vector<RayPTMaterial>* outMaterials = nullptr);

// User-layer GPU resources for Ray-MMD hybrid real-time ray tracing passes:
// - Shared scene acceleration structure (inline RayQuery BLAS/TLAS or Compute-BVH)
//   plus geometry/material SSBOs shared by Shadow/AO, SurfelGI, and SSR fallback
// - M1: RT soft sun shadows + RTAO + BentNormal + SVGF temporal/à-trous buffers
// - M2: World-space multi-scale spatial hash SurfelGI pool + GI SVGF buffers
// - M3: Selective SSR hit-miss PT fallback + roughness-aware Reflection SVGF buffers
class RayHybridRtResources {
public:
    RayHybridRtResources();
    ~RayHybridRtResources();
    RayHybridRtResources(const RayHybridRtResources&) = delete;
    RayHybridRtResources& operator=(const RayHybridRtResources&) = delete;

    // Optional RGBA8 sRGB albedo + linear alpha atlas for hit-point texture sampling
    // and alpha-cutout traversal in Shadow/AO, SurfelGI, and SSR-PT passes.
    // Call before BuildGeometry(); passing empty data clears the atlas.
    void SetAlbedoAtlas(std::vector<std::uint8_t> rgba, std::uint32_t width, std::uint32_t height);
    void ClearAlbedoAtlas();

    // Build acceleration structure and geometry/material buffers.
    bool BuildGeometry(const RayPTMesh& mesh, std::string& reason,
                       RayPTTraversal traversal = RayPTTraversal::Auto,
                       const std::vector<RayPTMaterial>* materials = nullptr);

    // Preserve temporal samples for compatible poses. ComputeBVH refits the
    // existing tree, while RayQuery can retain the static stage BLAS.
    bool BuildGeometrySplit(const RayPTMesh& staticMesh,
                            const std::vector<RayPTMaterial>& staticMaterials,
                            std::uint64_t staticKey, const RayPTMesh& dynamicMesh,
                            const std::vector<RayPTMaterial>& dynamicMaterials, bool atlasChanged,
                            std::string& reason, RayPTTraversal traversal = RayPTTraversal::Auto);

    // Allocate or resize M1 Shadow/RTAO + SVGF render targets and programs.
    bool EnsureRenderTargets(std::uint32_t width, std::uint32_t height, std::string& reason,
                             bool halfRes = false);

    // Lazily allocate or resize M2 SurfelGI pool, GI SVGF buffers, and programs.
    bool EnsureSurfelGiResources(std::uint32_t width, std::uint32_t height, std::string& reason,
                                 bool halfRes = false, bool guiding = false);

    // Lazily allocate or resize M3 SSR PT fallback + Reflection SVGF resources and programs.
    bool EnsureSsrPtResources(std::uint32_t width, std::uint32_t height, std::string& reason,
                              bool halfRes = false);

    bool EnsureGlassResources(std::uint32_t width, std::uint32_t height, std::string& reason);

    // Convenience helper: BuildGeometry + EnsureRenderTargets in one call.
    bool Build(const RayPTMesh& mesh, std::uint32_t width, std::uint32_t height,
               std::string& reason, RayPTTraversal traversal = RayPTTraversal::Auto,
               const std::vector<RayPTMaterial>* materials = nullptr);

    // Upload per-frame parameters before graph execution.
    bool UpdateParams(const RaySceneInputs& scene, bool traceShadows, bool traceAo,
                      std::string& reason, bool allowHistory = true, bool hasMotionVectors = false,
                      bool hasGlassMask = false);
    bool UpdateSurfelGiParams(const RaySceneInputs& scene, std::string& reason,
                              bool allowHistory = true, bool hasMotionVectors = false,
                              bool hasGlassMask = false);
    bool UpdateSsrPtParams(const RaySceneInputs& scene, bool useSurfelGi, std::string& reason,
                           bool allowHistory = true, bool hasMotionVectors = false,
                           bool glassOnly = false, bool traceGlass = false);

    // Advance temporal ping-pong states and record previous camera matrices after Execute().
    void CommitFrame();
    // Camera cuts invalidate screen history even when inspecting a frozen world cache.
    void ResetHistory(bool keepSurfelCache = false);
    void Release();

    // Read back Rgba16Float outputs unpacked to linear float4 per pixel (for tests/diagnostics).
    bool ReadRawShadowAo(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadOutputShadow(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadOutputSsdo(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadRawSurfelGi(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadOutputSurfelGi(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadRawReflection(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadOutputReflection(std::vector<float>& outRgba, std::string& reason) const;

    bool HasGeometry() const { return bool(tlas_) || bool(bvhBuffer_); }
    bool Valid() const {
        return HasGeometry() && width_ > 0 && height_ > 0 && bool(shadowAoProgram_) &&
               bool(svgfTemporalProgram_) && bool(svgfAtrousProgram_) && bool(rawShadowAo_) &&
               bool(outputShadow_) && bool(outputSsdo_);
    }
    bool SurfelGiValid() const {
        return HasGeometry() && giWidth_ > 0 && giHeight_ > 0 && bool(surfelAllocateProgram_) &&
               bool(surfelTraceProgram_) && bool(surfelSampleProgram_) &&
               bool(giSvgfTemporalProgram_) && bool(giSvgfAtrousProgram_) && bool(surfelPool_[0]) &&
               bool(surfelPool_[1]) && bool(surfelStamp_) && bool(rawSurfelGi_) && bool(outputGi_);
    }
    bool SsrPtValid() const {
        return HasGeometry() && reflWidth_ > 0 && reflHeight_ > 0 && bool(ssrPtProgram_) &&
               bool(reflSvgfTemporalProgram_) && bool(reflSvgfAtrousProgram_) &&
               bool(rawReflection_) && bool(OutputReflectionTexture()) && bool(dummySurfelPool_) &&
               bool(dummySurfelStamp_);
    }
    bool UsesRayQuery() const { return usesRayQuery_; }
    std::uint32_t Width() const { return width_; }
    std::uint32_t Height() const { return height_; }
    std::uint32_t TraceWidth() const { return traceWidth_; }
    std::uint32_t TraceHeight() const { return traceHeight_; }
    bool HalfRes() const { return halfRes_; }
    std::uint32_t GiWidth() const { return giWidth_; }
    std::uint32_t GiHeight() const { return giHeight_; }
    std::uint32_t GiTraceWidth() const { return giTraceWidth_; }
    std::uint32_t GiTraceHeight() const { return giTraceHeight_; }
    bool GiHalfRes() const { return giHalfRes_; }
    std::uint32_t ReflWidth() const { return reflWidth_; }
    std::uint32_t ReflHeight() const { return reflHeight_; }
    std::uint32_t ReflTraceWidth() const { return reflTraceWidth_; }
    std::uint32_t ReflTraceHeight() const { return reflTraceHeight_; }
    bool ReflHalfRes() const { return reflHalfRes_; }
    std::uint32_t FrameIndex() const { return frameIndex_; }
    std::uint32_t ActiveAtrousIterations() const { return activeAtrousIterations_; }
    std::uint32_t ActiveGiAtrousIterations() const { return activeGiAtrousIterations_; }
    std::uint32_t ActiveReflAtrousIterations() const { return activeReflAtrousIterations_; }
    bool HasHistory() const { return hasHistory_; }
    bool HasGiHistory() const { return hasGiHistory_; }
    bool HasReflHistory() const { return hasReflHistory_; }
    bool HasAlbedoAtlas() const { return atlasEnabled_; }
    bool HasAlphaCutout() const { return hasAlphaCutout_; }
    std::uint32_t AtlasWidth() const { return atlasWidth_; }
    std::uint32_t AtlasHeight() const { return atlasHeight_; }

    // Shared geometry/accel accessors
    graphics::AccelerationStructureHandle Tlas() const { return tlas_; }
    graphics::GraphicsBufferHandle BvhBuffer() const { return bvhBuffer_; }
    graphics::GraphicsBufferHandle PositionsBuffer() const { return positionsBuffer_; }
    graphics::GraphicsBufferHandle NormalsBuffer() const { return normalsBuffer_; }
    graphics::GraphicsBufferHandle IndicesBuffer() const { return indicesBuffer_; }
    graphics::GraphicsBufferHandle TriMaterialBuffer() const { return triMaterialBuffer_; }
    graphics::GraphicsBufferHandle MaterialsBuffer() const { return materialsBuffer_; }
    graphics::TextureHandle AlbedoAtlasTexture() const { return albedoAtlasTex_; }
    graphics::TextureHandle DummyWhiteTexture() const { return dummyWhiteTex_; }

    // M1 Shadow/AO + SVGF accessors
    graphics::GraphicsBufferHandle ShadowAoParamsBuffer() const { return shadowAoParams_; }
    graphics::GraphicsBufferHandle SvgfTemporalParamsBuffer() const { return svgfTemporalParams_; }
    graphics::GraphicsBufferHandle SvgfAtrousParamsBuffer(std::uint32_t iteration) const {
        return iteration < kMaxAtrousIterations ? svgfAtrousParams_[iteration]
                                                : graphics::GraphicsBufferHandle{};
    }
    graphics::GraphicsBufferHandle PrevHistoryBuffer() const {
        return historyBuffers_[historyIndex_];
    }
    graphics::GraphicsBufferHandle CurrHistoryBuffer() const {
        return historyBuffers_[historyIndex_ ^ 1u];
    }
    graphics::GraphicsBufferHandle GlassClearParamsBuffer() const {
        return focusSunlight_ ? glassClearParams_ : graphics::GraphicsBufferHandle{};
    }
    graphics::GraphicsBufferHandle GlassLightBuffer() const { return glassLight_; }
    graphics::ComputeTextureHandle RawShadowAoTexture() const { return rawShadowAo_; }
    graphics::ComputeTextureHandle BentNormalTexture() const { return bentNormalTex_; }
    graphics::ComputeTextureHandle AtrousTexture(std::uint32_t index) const {
        return atrousPing_[index & 1u];
    }
    graphics::ComputeTextureHandle OutputShadowTexture() const { return outputShadow_; }
    graphics::ComputeTextureHandle OutputSsdoTexture() const { return outputSsdo_; }
    graphics::ComputeProgramHandle ShadowAoProgram() const { return shadowAoProgram_; }
    graphics::ComputeProgramHandle SvgfTemporalProgram() const { return svgfTemporalProgram_; }
    graphics::ComputeProgramHandle SvgfAtrousProgram() const { return svgfAtrousProgram_; }

    // M2 SurfelGI + GI SVGF accessors
    graphics::GraphicsBufferHandle SurfelPoolInBuffer() const {
        return surfelPool_[surfelPoolIndex_];
    }
    graphics::GraphicsBufferHandle SurfelPoolOutBuffer() const {
        return surfelPool_[surfelPoolIndex_ ^ 1u];
    }
    bool SurfelsFrozen() const { return surfelsFrozen_; }
    // A frozen frame reads the last committed pool without dispatching a trace.
    graphics::GraphicsBufferHandle CurrentSurfelPool() const {
        return surfelsFrozen_ ? SurfelPoolInBuffer() : SurfelPoolOutBuffer();
    }
    graphics::GraphicsBufferHandle SurfelStampBuffer() const { return surfelStamp_; }
    graphics::GraphicsBufferHandle SurfelAllocateParamsBuffer() const {
        return surfelAllocateParams_;
    }
    graphics::GraphicsBufferHandle SurfelResolveParamsBuffer() const {
        return surfelResolveParams_;
    }
    graphics::GraphicsBufferHandle SurfelTraceParamsBuffer() const { return surfelTraceParams_; }
    graphics::GraphicsBufferHandle SurfelSampleParamsBuffer() const { return surfelSampleParams_; }
    graphics::GraphicsBufferHandle SurfelDebugParamsBuffer() const { return surfelDebugParams_; }
    graphics::GraphicsBufferHandle SurfelScheduleParamsBuffer() const {
        return surfelScheduleParams_;
    }
    graphics::GraphicsBufferHandle GiSvgfTemporalParamsBuffer() const {
        return giSvgfTemporalParams_;
    }
    graphics::GraphicsBufferHandle GiSvgfAtrousParamsBuffer(std::uint32_t iteration) const {
        return iteration < kMaxAtrousIterations ? giSvgfAtrousParams_[iteration]
                                                : graphics::GraphicsBufferHandle{};
    }
    graphics::GraphicsBufferHandle PrevGiHistoryBuffer() const {
        return giHistoryBuffers_[giHistoryIndex_];
    }
    graphics::GraphicsBufferHandle CurrGiHistoryBuffer() const {
        return giHistoryBuffers_[giHistoryIndex_ ^ 1u];
    }
    graphics::ComputeTextureHandle RawSurfelGiTexture() const { return rawSurfelGi_; }
    graphics::ComputeTextureHandle SurfelDebugTexture(SurfelDebugView view) const {
        return IsFullResolutionSurfelView(view) ? surfelFullDebug_ : GiAtrousTexture(1);
    }
    graphics::ComputeTextureHandle GiAtrousTexture(std::uint32_t index) const {
        return giAtrousPing_[index & 1u];
    }
    graphics::ComputeTextureHandle OutputGiTexture() const { return outputGi_; }
    graphics::ComputeProgramHandle SurfelAllocateProgram() const { return surfelAllocateProgram_; }
    graphics::ComputeProgramHandle SurfelTraceProgram() const { return surfelTraceProgram_; }
    graphics::ComputeProgramHandle SurfelSampleProgram() const { return surfelSampleProgram_; }
    graphics::ComputeProgramHandle GiSvgfTemporalProgram() const { return giSvgfTemporalProgram_; }
    graphics::ComputeProgramHandle GiSvgfAtrousProgram() const { return giSvgfAtrousProgram_; }

    // M3 SSR PT Fallback + Reflection SVGF accessors
    graphics::GraphicsBufferHandle SsrPtParamsBuffer() const { return ssrPtParams_; }
    graphics::GraphicsBufferHandle ReflSvgfTemporalParamsBuffer() const {
        return reflSvgfTemporalParams_;
    }
    graphics::GraphicsBufferHandle ReflSvgfAtrousParamsBuffer(std::uint32_t iteration) const {
        return iteration < kMaxAtrousIterations ? reflSvgfAtrousParams_[iteration]
                                                : graphics::GraphicsBufferHandle{};
    }
    graphics::GraphicsBufferHandle PrevReflHistoryBuffer() const {
        return reflHistoryBuffers_[reflHistoryIndex_];
    }
    graphics::GraphicsBufferHandle CurrReflHistoryBuffer() const {
        return reflHistoryBuffers_[reflHistoryIndex_ ^ 1u];
    }
    graphics::GraphicsBufferHandle DummySurfelPoolBuffer() const { return dummySurfelPool_; }
    graphics::GraphicsBufferHandle DummySurfelStampBuffer() const { return dummySurfelStamp_; }
    graphics::ComputeTextureHandle RawReflectionTexture() const { return rawReflection_; }
    graphics::ComputeTextureHandle ReflAtrousTexture(std::uint32_t index) const {
        return reflAtrousPing_[index & 1u];
    }
    graphics::ComputeTextureHandle OutputReflectionTexture() const;
    graphics::ComputeTextureHandle PreviousReflectionTexture() const;
    graphics::ComputeProgramHandle GlassProgram() const { return glassProgram_; }
    graphics::ComputeTextureHandle GlassTexture() const;
    graphics::ComputeTextureHandle PreviousGlassTexture() const;
    bool ReusingGlass() const;
    graphics::ComputeProgramHandle SsrPtProgram() const { return ssrPtProgram_; }
    graphics::ComputeProgramHandle ReflSvgfTemporalProgram() const {
        return reflSvgfTemporalProgram_;
    }
    graphics::ComputeProgramHandle ReflSvgfAtrousProgram() const { return reflSvgfAtrousProgram_; }

    static constexpr std::uint32_t kMaxAtrousIterations = 5;
    static constexpr std::uint32_t kSurfelHashCells = 8192;
    static constexpr std::uint32_t kSurfelSlotsPerCell = 4;
    static constexpr std::uint32_t kSurfelTotalSlots = kSurfelHashCells * kSurfelSlotsPerCell;
    static constexpr std::uint32_t kSurfelTileSize = 4;
    // Shared with ray_hybrid_surfel_gi.hlsl. Addresses are in uint32 words.
    static constexpr std::uint32_t kSurfelStatsOffset = 2u * kSurfelTotalSlots;
    static constexpr std::uint32_t kSurfelRawOffset = kSurfelStatsOffset + 4u * kSurfelTotalSlots;
    static constexpr std::uint32_t kSurfelBirthOffset = kSurfelRawOffset + 2u * kSurfelTotalSlots;
    static constexpr std::uint32_t kSurfelRequestsOffset = kSurfelBirthOffset + kSurfelTotalSlots;
    static constexpr std::uint32_t kSurfelGuideOffset =
        kSurfelRequestsOffset + kSurfelTotalSlots + kSurfelTotalSlots / 64u + 1u;
    static constexpr std::uint32_t kSurfelGuideWords = 6u * 6u / 2u;

private:
    bool EnsurePrograms(std::string& reason);
    bool EnsureSurfelGiPrograms(std::string& reason);
    bool EnsureSsrPtPrograms(std::string& reason);
    bool CreateSpecularInputs(std::string& reason);
    bool BuildMergedGeometry(const RayPTMesh& mesh, std::string& reason, RayPTTraversal traversal,
                             const std::vector<RayPTMaterial>* materials, bool continuing);
    void ReleaseGeometry(bool keepStaticBlas = false, bool keepAtlas = false);
    void ReleaseRenderTargets();
    void ReleaseSurfelGiResources();
    void ReleaseSsrPtResources();

    // Shared acceleration & geometry/material buffers
    struct GeometryCache;
    std::unique_ptr<GeometryCache> geometryCache_;
    bool usesRayQuery_ = false;
    bool atlasEnabled_ = false;
    bool hasAlphaCutout_ = false;
    bool hasGlass_ = false;
    std::uint32_t atlasWidth_ = 1;
    std::uint32_t atlasHeight_ = 1;
    std::vector<std::uint8_t> stagedAtlasRgba_;
    std::uint32_t stagedAtlasWidth_ = 0;
    std::uint32_t stagedAtlasHeight_ = 0;
    std::uint32_t bvhNodeCount_ = 0;
    std::uint32_t firstNonGlassNode_ = 0;
    std::uint32_t bvhTriangleOffset_ = 0;
    std::uint32_t triangleCount_ = 0;
    std::uint32_t emitterTriangleCount_ = 0;
    std::uint32_t materialCount_ = 0;
    std::uint64_t cachedStaticKey_ = 0;
    bool staticHasAlphaCutout_ = false;
    graphics::AccelerationStructureHandle blas_{};
    graphics::AccelerationStructureHandle staticBlas_{};
    graphics::AccelerationStructureHandle dynamicBlas_{};
    graphics::AccelerationStructureHandle tlas_{};
    graphics::GraphicsBufferHandle bvhBuffer_{};
    graphics::GraphicsBufferHandle positionsBuffer_{};
    graphics::GraphicsBufferHandle normalsBuffer_{};
    graphics::GraphicsBufferHandle indicesBuffer_{};
    graphics::GraphicsBufferHandle triMaterialBuffer_{};
    graphics::GraphicsBufferHandle materialsBuffer_{};
    graphics::TextureHandle albedoAtlasTex_{};
    graphics::TextureHandle dummyWhiteTex_{};

    // Shared camera temporal state
    std::uint32_t frameIndex_ = 0;
    graphics::Matrix4x4 prevView_{};
    graphics::Matrix4x4 prevViewProj_{};
    graphics::Matrix4x4 pendingView_{};
    graphics::Matrix4x4 pendingViewProj_{};

    // M1 Shadow/AO + SVGF state
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::uint32_t traceWidth_ = 0;
    std::uint32_t traceHeight_ = 0;
    bool halfRes_ = false;
    std::uint32_t historyIndex_ = 0;
    std::uint32_t activeAtrousIterations_ = 1;
    bool hasHistory_ = false;
    bool shadowAoPrepared_ = false;

    graphics::ComputeProgramHandle shadowAoProgram_{};
    bool shadowAoProgramIsRayQuery_ = false;
    graphics::ComputeProgramHandle svgfTemporalProgram_{};
    graphics::ComputeProgramHandle svgfAtrousProgram_{};

    graphics::GraphicsBufferHandle shadowAoParams_{};
    graphics::GraphicsBufferHandle svgfTemporalParams_{};
    std::array<graphics::GraphicsBufferHandle, kMaxAtrousIterations> svgfAtrousParams_{};
    std::array<graphics::GraphicsBufferHandle, 2> historyBuffers_{};

    graphics::GraphicsBufferHandle glassLight_{};
    graphics::GraphicsBufferHandle glassClearParams_{};
    bool focusSunlight_ = false;
    bool hasFocusHistory_ = false;
    std::array<float, 4> pendingSun_{};
    std::array<float, 4> previousSun_{};
    std::size_t glassLightCapacity_ = 0;
    graphics::ComputeTextureHandle rawShadowAo_{};
    graphics::ComputeTextureHandle bentNormalTex_{};
    std::array<graphics::ComputeTextureHandle, 2> atrousPing_{};
    graphics::ComputeTextureHandle outputShadow_{};
    graphics::ComputeTextureHandle outputSsdo_{};

    // M2 SurfelGI + GI SVGF state
    std::uint32_t giWidth_ = 0;
    std::uint32_t giHeight_ = 0;
    std::uint32_t giTraceWidth_ = 0;
    std::uint32_t giTraceHeight_ = 0;
    bool giHalfRes_ = false;
    bool giGuiding_ = false;
    std::uint32_t surfelPoolIndex_ = 0;
    std::uint32_t giHistoryIndex_ = 0;
    std::uint32_t surfelFrameStamp_ =
        18u; // >= SURFEL_MAX_AGE + 2 so O(1) invalidation never underflows
    std::uint32_t activeGiAtrousIterations_ = 1;
    bool hasGiHistory_ = false;
    bool hasSurfelCache_ = false;
    bool surfelGiPrepared_ = false;
    bool surfelsFrozen_ = false;
    // Compare against the last committed lighting, also across a freeze.
    struct GiLighting {
        std::array<float, 3> sun{}, direction{}, zenith{}, horizon{}, ground{};
        std::array<std::array<float, 16>, 4> lights{};
        float skyRotation = 0.f, skyScale = 0.f;
        std::uint64_t sky = 0;
        bool ChangedFrom(const GiLighting& previous) const;
    };
    GiLighting giLighting_{}, pendingGiLighting_{};

    graphics::ComputeProgramHandle surfelAllocateProgram_{};
    graphics::ComputeProgramHandle surfelTraceProgram_{};
    bool surfelTraceProgramIsRayQuery_ = false;
    graphics::ComputeProgramHandle surfelSampleProgram_{};
    graphics::ComputeProgramHandle giSvgfTemporalProgram_{};
    graphics::ComputeProgramHandle giSvgfAtrousProgram_{};

    std::array<graphics::GraphicsBufferHandle, 2> surfelPool_{};
    graphics::GraphicsBufferHandle surfelStamp_{};
    graphics::GraphicsBufferHandle surfelAllocateParams_{};
    graphics::GraphicsBufferHandle surfelResolveParams_{};
    graphics::GraphicsBufferHandle surfelTraceParams_{};
    graphics::GraphicsBufferHandle surfelSampleParams_{};
    graphics::GraphicsBufferHandle surfelDebugParams_{};
    graphics::GraphicsBufferHandle surfelScheduleParams_{};
    graphics::GraphicsBufferHandle giSvgfTemporalParams_{};
    std::array<graphics::GraphicsBufferHandle, kMaxAtrousIterations> giSvgfAtrousParams_{};
    std::array<graphics::GraphicsBufferHandle, 2> giHistoryBuffers_{};

    graphics::ComputeTextureHandle rawSurfelGi_{};
    graphics::ComputeTextureHandle surfelFullDebug_{};
    std::array<graphics::ComputeTextureHandle, 2> giAtrousPing_{};
    graphics::ComputeTextureHandle outputGi_{};

    // M3 SSR PT Fallback + Reflection SVGF state
    std::uint32_t reflWidth_ = 0;
    std::uint32_t reflHeight_ = 0;
    std::uint32_t reflTraceWidth_ = 0;
    std::uint32_t reflTraceHeight_ = 0;
    bool reflHalfRes_ = false;
    std::uint32_t reflHistoryIndex_ = 0;
    std::uint32_t activeReflAtrousIterations_ = 1;
    bool hasReflHistory_ = false;
    bool reflPrepared_ = false;

    graphics::ComputeProgramHandle glassProgram_{};
    struct SpecularHistory;
    std::unique_ptr<SpecularHistory> glassHistory_;
    std::unique_ptr<SpecularHistory> mirrorHistory_;
    graphics::ComputeProgramHandle ssrPtProgram_{};
    bool ssrPtProgramIsRayQuery_ = false;
    graphics::ComputeProgramHandle reflSvgfTemporalProgram_{};
    graphics::ComputeProgramHandle reflSvgfAtrousProgram_{};

    graphics::GraphicsBufferHandle ssrPtParams_{};
    graphics::GraphicsBufferHandle reflSvgfTemporalParams_{};
    std::array<graphics::GraphicsBufferHandle, kMaxAtrousIterations> reflSvgfAtrousParams_{};
    std::array<graphics::GraphicsBufferHandle, 2> reflHistoryBuffers_{};
    graphics::GraphicsBufferHandle dummySurfelPool_{};
    graphics::GraphicsBufferHandle dummySurfelStamp_{};

    graphics::ComputeTextureHandle rawReflection_{};
    std::array<graphics::ComputeTextureHandle, 2> reflAtrousPing_{};
    graphics::ComputeTextureHandle outputReflection_{};
};

// ============================================================================
// M1 RenderGraphPasses: RT Shadow + RTAO + SVGF
// ============================================================================

class RayHybridShadowAoPass final : public graphics::RenderGraphPass {
public:
    RayHybridShadowAoPass(
        const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
        graphics::RenderGraphTextureHandle gbufferDepth,
        graphics::RenderGraphBufferHandle paramsBuf,
        graphics::RenderGraphAccelerationStructureHandle tlas,
        graphics::RenderGraphBufferHandle bvhBuf, graphics::RenderGraphBufferHandle positionsBuf,
        graphics::RenderGraphBufferHandle normalsBuf, graphics::RenderGraphBufferHandle indicesBuf,
        graphics::RenderGraphBufferHandle triMaterialBuf,
        graphics::RenderGraphBufferHandle materialsBuf, graphics::TextureHandle albedoAtlasTex,
        graphics::ComputeTextureHandle rawOutput, graphics::ComputeTextureHandle shadowGuide,
        graphics::RenderGraphBufferHandle glassLight,
        graphics::RenderGraphTextureHandle glassMask = {}, bool clear = false);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphAccelerationStructureHandle tlas_{};
    graphics::RenderGraphBufferHandle bvhBuf_{};
    graphics::RenderGraphBufferHandle positionsBuf_{};
    graphics::RenderGraphBufferHandle normalsBuf_{};
    graphics::RenderGraphBufferHandle indicesBuf_{};
    graphics::RenderGraphBufferHandle triMaterialBuf_{};
    graphics::RenderGraphBufferHandle materialsBuf_{};
    graphics::TextureHandle albedoAtlasTex_{};
    graphics::ComputeTextureHandle rawOutput_{};
    graphics::ComputeTextureHandle shadowGuide_{};
    graphics::RenderGraphBufferHandle glassLight_{};
    graphics::RenderGraphTextureHandle glassMask_{};
    bool clear_ = false;
};

class RayHybridSvgfTemporalPass final : public graphics::RenderGraphPass {
public:
    RayHybridSvgfTemporalPass(
        const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
        graphics::RenderGraphTextureHandle gbufferDepth,
        graphics::RenderGraphTextureHandle motionVectors,
        graphics::RenderGraphBufferHandle paramsBuf, graphics::RenderGraphBufferHandle prevHistory,
        graphics::RenderGraphBufferHandle currHistory, graphics::ComputeTextureHandle rawShadowAo,
        graphics::ComputeTextureHandle shadowGuide, graphics::ComputeTextureHandle atrousInit,
        graphics::ComputeTextureHandle bentNormalOut, graphics::RenderGraphBufferHandle glassLight);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphTextureHandle motionVectors_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphBufferHandle prevHistory_{};
    graphics::RenderGraphBufferHandle currHistory_{};
    graphics::ComputeTextureHandle rawShadowAo_{};
    graphics::ComputeTextureHandle shadowGuide_{};
    graphics::ComputeTextureHandle atrousInit_{};
    graphics::ComputeTextureHandle bentNormalOut_{};
    graphics::RenderGraphBufferHandle glassLight_{};
};

class RayHybridSvgfAtrousPass final : public graphics::RenderGraphPass {
public:
    RayHybridSvgfAtrousPass(
        const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
        graphics::RenderGraphTextureHandle gbufferDepth,
        graphics::RenderGraphBufferHandle paramsBuf, graphics::ComputeTextureHandle atrousIn,
        graphics::ComputeTextureHandle bentNormalIn, graphics::ComputeTextureHandle atrousOut,
        graphics::ComputeTextureHandle outputShadow, graphics::ComputeTextureHandle outputSsdo,
        graphics::RenderGraphBufferHandle glassLight, bool isFinalPass = false);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::ComputeTextureHandle atrousIn_{};
    graphics::ComputeTextureHandle bentNormalIn_{};
    graphics::ComputeTextureHandle atrousOut_{};
    graphics::ComputeTextureHandle outputShadow_{};
    graphics::ComputeTextureHandle outputSsdo_{};
    graphics::RenderGraphBufferHandle glassLight_{};
    bool isFinalPass_ = false;
};

bool AddRayHybridShadowAoPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                                const RaySceneInputs& scene, RayGraphHandles& handles,
                                bool traceShadows, bool traceAo, std::string* reason = nullptr);

// ============================================================================
// M2 RenderGraphPasses: SurfelGI (Allocate -> Resolve -> Schedule -> Trace -> Sample -> GI SVGF)
// ============================================================================

class RayHybridSurfelAllocatePass final : public graphics::RenderGraphPass {
public:
    enum class Phase {
        Allocate,
        Resolve,
        Schedule
    };

    RayHybridSurfelAllocatePass(const RayHybridRtResources& resources,
                                graphics::RenderGraphTextureHandle gbufferNormal,
                                graphics::RenderGraphTextureHandle gbufferDepth,
                                graphics::RenderGraphBufferHandle paramsBuf,
                                graphics::RenderGraphBufferHandle surfelPool,
                                graphics::RenderGraphBufferHandle surfelStamp, Phase phase,
                                graphics::RenderGraphTextureHandle glassMask = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphBufferHandle surfelPool_{};
    graphics::RenderGraphBufferHandle surfelStamp_{};
    Phase phase_;
    graphics::RenderGraphTextureHandle glassMask_{};
};

class RayHybridSurfelTracePass final : public graphics::RenderGraphPass {
public:
    RayHybridSurfelTracePass(
        const RayHybridRtResources& resources, graphics::RenderGraphBufferHandle paramsBuf,
        graphics::RenderGraphBufferHandle surfelOut, graphics::RenderGraphBufferHandle surfelIn,
        graphics::RenderGraphBufferHandle surfelStamp,
        graphics::RenderGraphAccelerationStructureHandle tlas,
        graphics::RenderGraphBufferHandle bvhBuf, graphics::RenderGraphBufferHandle positionsBuf,
        graphics::RenderGraphBufferHandle normalsBuf, graphics::RenderGraphBufferHandle indicesBuf,
        graphics::RenderGraphBufferHandle triMaterialBuf,
        graphics::RenderGraphBufferHandle materialsBuf, graphics::TextureHandle albedoAtlasTex,
        graphics::TextureHandle skyboxTex);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphBufferHandle surfelOut_{};
    graphics::RenderGraphBufferHandle surfelIn_{};
    graphics::RenderGraphBufferHandle surfelStamp_{};
    graphics::RenderGraphAccelerationStructureHandle tlas_{};
    graphics::RenderGraphBufferHandle bvhBuf_{};
    graphics::RenderGraphBufferHandle positionsBuf_{};
    graphics::RenderGraphBufferHandle normalsBuf_{};
    graphics::RenderGraphBufferHandle indicesBuf_{};
    graphics::RenderGraphBufferHandle triMaterialBuf_{};
    graphics::RenderGraphBufferHandle materialsBuf_{};
    graphics::TextureHandle albedoAtlasTex_{};
    graphics::TextureHandle skyboxTex_{};
};

class RayHybridSurfelSamplePass final : public graphics::RenderGraphPass {
public:
    RayHybridSurfelSamplePass(const RayHybridRtResources& resources,
                              graphics::RenderGraphTextureHandle gbufferNormal,
                              graphics::RenderGraphTextureHandle gbufferDepth,
                              graphics::RenderGraphBufferHandle paramsBuf,
                              graphics::RenderGraphBufferHandle surfelIn,
                              graphics::RenderGraphBufferHandle surfelStamp,
                              graphics::ComputeTextureHandle rawGiOut,
                              graphics::RenderGraphBufferHandle currHistory,
                              graphics::RenderGraphTextureHandle glassMask = {},
                              graphics::ComputeTextureHandle resolvedGi = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphBufferHandle surfelIn_{};
    graphics::RenderGraphBufferHandle surfelStamp_{};
    graphics::ComputeTextureHandle rawGiOut_{};
    graphics::ComputeTextureHandle resolvedGi_{};
    graphics::RenderGraphBufferHandle currHistory_{};
    graphics::RenderGraphTextureHandle glassMask_{};
};

class RayHybridGiSvgfTemporalPass final : public graphics::RenderGraphPass {
public:
    RayHybridGiSvgfTemporalPass(const RayHybridRtResources& resources,
                                graphics::RenderGraphTextureHandle gbufferNormal,
                                graphics::RenderGraphTextureHandle gbufferDepth,
                                graphics::RenderGraphTextureHandle motionVectors,
                                graphics::RenderGraphBufferHandle paramsBuf,
                                graphics::RenderGraphBufferHandle prevHistory,
                                graphics::RenderGraphBufferHandle currHistory,
                                graphics::ComputeTextureHandle rawGiIn,
                                graphics::ComputeTextureHandle atrousInit);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphTextureHandle motionVectors_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphBufferHandle prevHistory_{};
    graphics::RenderGraphBufferHandle currHistory_{};
    graphics::ComputeTextureHandle rawGiIn_{};
    graphics::ComputeTextureHandle atrousInit_{};
};

class RayHybridGiSvgfAtrousPass final : public graphics::RenderGraphPass {
public:
    RayHybridGiSvgfAtrousPass(const RayHybridRtResources& resources,
                              graphics::RenderGraphTextureHandle gbufferNormal,
                              graphics::RenderGraphTextureHandle gbufferDepth,
                              graphics::RenderGraphBufferHandle paramsBuf,
                              graphics::ComputeTextureHandle atrousIn,
                              graphics::ComputeTextureHandle atrousOut,
                              graphics::ComputeTextureHandle outputGi, bool isFinalPass = false);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::ComputeTextureHandle atrousIn_{};
    graphics::ComputeTextureHandle atrousOut_{};
    graphics::ComputeTextureHandle outputGi_{};
    bool isFinalPass_ = false;
};

bool AddRayHybridSurfelGiPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                                const RaySceneInputs& scene, RayGraphHandles& handles,
                                std::string* reason = nullptr);

// ============================================================================
// M3 RenderGraphPasses: Selective SSR Hit-Miss PT Fallback + Reflection SVGF
// ============================================================================

class RayHybridSsrPtFallbackPass final : public graphics::RenderGraphPass {
public:
    RayHybridSsrPtFallbackPass(
        const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferAlbedo,
        graphics::RenderGraphTextureHandle gbufferNormal,
        graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphTextureHandle ssrRaw,
        graphics::RenderGraphBufferHandle paramsBuf,
        graphics::RenderGraphAccelerationStructureHandle tlas,
        graphics::RenderGraphBufferHandle bvhBuf, graphics::RenderGraphBufferHandle positionsBuf,
        graphics::RenderGraphBufferHandle normalsBuf, graphics::RenderGraphBufferHandle indicesBuf,
        graphics::RenderGraphBufferHandle triMaterialBuf,
        graphics::RenderGraphBufferHandle materialsBuf,
        graphics::RenderGraphBufferHandle surfelGridBuf,
        graphics::RenderGraphBufferHandle surfelStampBuf, graphics::TextureHandle albedoAtlasTex,
        graphics::TextureHandle skyboxTex, graphics::ComputeTextureHandle rawReflOut,
        bool glass = false, graphics::ComputeTextureHandle previousGlass = {});
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferAlbedo_{};
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphTextureHandle ssrRaw_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphAccelerationStructureHandle tlas_{};
    graphics::RenderGraphBufferHandle bvhBuf_{};
    graphics::RenderGraphBufferHandle positionsBuf_{};
    graphics::RenderGraphBufferHandle normalsBuf_{};
    graphics::RenderGraphBufferHandle indicesBuf_{};
    graphics::RenderGraphBufferHandle triMaterialBuf_{};
    graphics::RenderGraphBufferHandle materialsBuf_{};
    graphics::RenderGraphBufferHandle surfelGridBuf_{};
    graphics::RenderGraphBufferHandle surfelStampBuf_{};
    graphics::TextureHandle albedoAtlasTex_{};
    graphics::TextureHandle skyboxTex_{};
    graphics::ComputeTextureHandle rawReflOut_{};
    bool glass_;
    graphics::ComputeTextureHandle previousGlass_{};
};

class RayHybridReflSvgfTemporalPass final : public graphics::RenderGraphPass {
public:
    RayHybridReflSvgfTemporalPass(const RayHybridRtResources& resources,
                                  graphics::RenderGraphTextureHandle gbufferAlbedo,
                                  graphics::RenderGraphTextureHandle gbufferNormal,
                                  graphics::RenderGraphTextureHandle gbufferDepth,
                                  graphics::RenderGraphTextureHandle motionVectors,
                                  graphics::RenderGraphBufferHandle paramsBuf,
                                  graphics::RenderGraphBufferHandle prevHistory,
                                  graphics::RenderGraphBufferHandle currHistory,
                                  graphics::ComputeTextureHandle rawReflIn,
                                  graphics::ComputeTextureHandle atrousInit);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferAlbedo_{};
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphTextureHandle motionVectors_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphBufferHandle prevHistory_{};
    graphics::RenderGraphBufferHandle currHistory_{};
    graphics::ComputeTextureHandle rawReflIn_{};
    graphics::ComputeTextureHandle atrousInit_{};
};

class RayHybridReflSvgfAtrousPass final : public graphics::RenderGraphPass {
public:
    RayHybridReflSvgfAtrousPass(
        const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferAlbedo,
        graphics::RenderGraphTextureHandle gbufferNormal,
        graphics::RenderGraphTextureHandle gbufferDepth,
        graphics::RenderGraphBufferHandle paramsBuf, graphics::ComputeTextureHandle atrousIn,
        graphics::ComputeTextureHandle atrousOut, graphics::ComputeTextureHandle outputRefl,
        graphics::ComputeTextureHandle nativeReflection,
        graphics::ComputeTextureHandle previousReflection, bool isFinalPass = false);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferAlbedo_{};
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::ComputeTextureHandle atrousIn_{};
    graphics::ComputeTextureHandle atrousOut_{};
    graphics::ComputeTextureHandle outputRefl_{};
    graphics::ComputeTextureHandle nativeReflection_{};
    graphics::ComputeTextureHandle previousReflection_{};
    bool isFinalPass_ = false;
};

bool AddRayHybridGlassPass(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                           const RaySceneInputs& scene, RayGraphHandles& handles, bool useSurfelGi);

bool AddRayHybridSsrPtPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                             const RaySceneInputs& scene, RayGraphHandles& handles,
                             graphics::RenderGraphTextureHandle ssrRaw, bool useSurfelGi,
                             std::string* reason = nullptr);

} // namespace mikudancestudio::ray
