#pragma once

#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/ray_pt_passes.hpp"
#include "mikudancestudio/ray_render_passes.hpp"
#include "mikudancestudio/scene_render_list.hpp"

#include <array>
#include <cstdint>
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
class RayHybridRtResources {
public:
    RayHybridRtResources() = default;
    ~RayHybridRtResources();
    RayHybridRtResources(const RayHybridRtResources&) = delete;
    RayHybridRtResources& operator=(const RayHybridRtResources&) = delete;

    // Build acceleration structure and geometry/material buffers.
    bool BuildGeometry(const RayPTMesh& mesh, std::string& reason,
                       RayPTTraversal traversal = RayPTTraversal::Auto,
                       const std::vector<RayPTMaterial>* materials = nullptr);

    // Allocate or resize M1 Shadow/RTAO + SVGF render targets and programs.
    bool EnsureRenderTargets(std::uint32_t width, std::uint32_t height, std::string& reason);

    // Lazily allocate or resize M2 SurfelGI pool, GI SVGF buffers, and programs.
    bool EnsureSurfelGiResources(std::uint32_t width, std::uint32_t height, std::string& reason);

    // Convenience helper: BuildGeometry + EnsureRenderTargets in one call.
    bool Build(const RayPTMesh& mesh, std::uint32_t width, std::uint32_t height,
               std::string& reason, RayPTTraversal traversal = RayPTTraversal::Auto,
               const std::vector<RayPTMaterial>* materials = nullptr);

    // Upload per-frame parameters before graph execution.
    bool UpdateParams(const RaySceneInputs& scene, bool traceShadows, bool traceAo,
                      std::string& reason, bool allowHistory = true);
    bool UpdateSurfelGiParams(const RaySceneInputs& scene, std::string& reason,
                              bool allowHistory = true);

    // Advance temporal ping-pong states and record previous camera matrices after Execute().
    void CommitFrame();
    void ResetHistory();
    void Release();

    // Read back Rgba16Float outputs unpacked to linear float4 per pixel (for tests/diagnostics).
    bool ReadRawShadowAo(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadOutputShadow(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadOutputSsdo(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadRawSurfelGi(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadOutputSurfelGi(std::vector<float>& outRgba, std::string& reason) const;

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
    bool UsesRayQuery() const { return usesRayQuery_; }
    std::uint32_t Width() const { return width_; }
    std::uint32_t Height() const { return height_; }
    std::uint32_t GiWidth() const { return giWidth_; }
    std::uint32_t GiHeight() const { return giHeight_; }
    std::uint32_t FrameIndex() const { return frameIndex_; }
    std::uint32_t ActiveAtrousIterations() const { return activeAtrousIterations_; }
    std::uint32_t ActiveGiAtrousIterations() const { return activeGiAtrousIterations_; }
    bool HasHistory() const { return hasHistory_; }
    bool HasGiHistory() const { return hasGiHistory_; }

    // Shared geometry/accel accessors
    graphics::AccelerationStructureHandle Tlas() const { return tlas_; }
    graphics::GraphicsBufferHandle BvhBuffer() const { return bvhBuffer_; }
    graphics::GraphicsBufferHandle PositionsBuffer() const { return positionsBuffer_; }
    graphics::GraphicsBufferHandle NormalsBuffer() const { return normalsBuffer_; }
    graphics::GraphicsBufferHandle IndicesBuffer() const { return indicesBuffer_; }
    graphics::GraphicsBufferHandle TriMaterialBuffer() const { return triMaterialBuffer_; }
    graphics::GraphicsBufferHandle MaterialsBuffer() const { return materialsBuffer_; }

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
    graphics::GraphicsBufferHandle SurfelStampBuffer() const { return surfelStamp_; }
    graphics::GraphicsBufferHandle SurfelAllocateParamsBuffer() const {
        return surfelAllocateParams_;
    }
    graphics::GraphicsBufferHandle SurfelTraceParamsBuffer() const { return surfelTraceParams_; }
    graphics::GraphicsBufferHandle SurfelSampleParamsBuffer() const { return surfelSampleParams_; }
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
    graphics::ComputeTextureHandle GiAtrousTexture(std::uint32_t index) const {
        return giAtrousPing_[index & 1u];
    }
    graphics::ComputeTextureHandle OutputGiTexture() const { return outputGi_; }
    graphics::ComputeProgramHandle SurfelAllocateProgram() const { return surfelAllocateProgram_; }
    graphics::ComputeProgramHandle SurfelTraceProgram() const { return surfelTraceProgram_; }
    graphics::ComputeProgramHandle SurfelSampleProgram() const { return surfelSampleProgram_; }
    graphics::ComputeProgramHandle GiSvgfTemporalProgram() const { return giSvgfTemporalProgram_; }
    graphics::ComputeProgramHandle GiSvgfAtrousProgram() const { return giSvgfAtrousProgram_; }

    static constexpr std::uint32_t kMaxAtrousIterations = 5;
    static constexpr std::uint32_t kSurfelHashCells = 8192;
    static constexpr std::uint32_t kSurfelSlotsPerCell = 4;
    static constexpr std::uint32_t kSurfelTotalSlots = kSurfelHashCells * kSurfelSlotsPerCell;
    static constexpr std::uint32_t kSurfelTileSize = 4;

private:
    bool EnsurePrograms(std::string& reason);
    bool EnsureSurfelGiPrograms(std::string& reason);
    void ReleaseGeometry();
    void ReleaseRenderTargets();
    void ReleaseSurfelGiResources();

    // Shared acceleration & geometry/material buffers
    bool usesRayQuery_ = false;
    std::uint32_t bvhNodeCount_ = 0;
    std::uint32_t bvhTriangleOffset_ = 0;
    std::uint32_t triangleCount_ = 0;
    std::uint32_t materialCount_ = 0;
    graphics::AccelerationStructureHandle blas_{};
    graphics::AccelerationStructureHandle tlas_{};
    graphics::GraphicsBufferHandle bvhBuffer_{};
    graphics::GraphicsBufferHandle positionsBuffer_{};
    graphics::GraphicsBufferHandle normalsBuffer_{};
    graphics::GraphicsBufferHandle indicesBuffer_{};
    graphics::GraphicsBufferHandle triMaterialBuffer_{};
    graphics::GraphicsBufferHandle materialsBuffer_{};

    // Shared camera temporal state
    std::uint32_t frameIndex_ = 0;
    graphics::Matrix4x4 prevView_{};
    graphics::Matrix4x4 prevViewProj_{};
    graphics::Matrix4x4 pendingView_{};
    graphics::Matrix4x4 pendingViewProj_{};

    // M1 Shadow/AO + SVGF state
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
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

    graphics::ComputeTextureHandle rawShadowAo_{};
    graphics::ComputeTextureHandle bentNormalTex_{};
    std::array<graphics::ComputeTextureHandle, 2> atrousPing_{};
    graphics::ComputeTextureHandle outputShadow_{};
    graphics::ComputeTextureHandle outputSsdo_{};

    // M2 SurfelGI + GI SVGF state
    std::uint32_t giWidth_ = 0;
    std::uint32_t giHeight_ = 0;
    std::uint32_t surfelPoolIndex_ = 0;
    std::uint32_t giHistoryIndex_ = 0;
    std::uint32_t surfelFrameStamp_ =
        18u; // >= SURFEL_MAX_AGE + 2 so O(1) invalidation never underflows
    std::uint32_t activeGiAtrousIterations_ = 1;
    bool hasGiHistory_ = false;
    bool surfelGiPrepared_ = false;

    graphics::ComputeProgramHandle surfelAllocateProgram_{};
    graphics::ComputeProgramHandle surfelTraceProgram_{};
    bool surfelTraceProgramIsRayQuery_ = false;
    graphics::ComputeProgramHandle surfelSampleProgram_{};
    graphics::ComputeProgramHandle giSvgfTemporalProgram_{};
    graphics::ComputeProgramHandle giSvgfAtrousProgram_{};

    std::array<graphics::GraphicsBufferHandle, 2> surfelPool_{};
    graphics::GraphicsBufferHandle surfelStamp_{};
    graphics::GraphicsBufferHandle surfelAllocateParams_{};
    graphics::GraphicsBufferHandle surfelTraceParams_{};
    graphics::GraphicsBufferHandle surfelSampleParams_{};
    graphics::GraphicsBufferHandle giSvgfTemporalParams_{};
    std::array<graphics::GraphicsBufferHandle, kMaxAtrousIterations> giSvgfAtrousParams_{};
    std::array<graphics::GraphicsBufferHandle, 2> giHistoryBuffers_{};

    graphics::ComputeTextureHandle rawSurfelGi_{};
    std::array<graphics::ComputeTextureHandle, 2> giAtrousPing_{};
    graphics::ComputeTextureHandle outputGi_{};
};

// ============================================================================
// M1 RenderGraphPasses: RT Shadow + RTAO + SVGF
// ============================================================================

class RayHybridShadowAoPass final : public graphics::RenderGraphPass {
public:
    RayHybridShadowAoPass(const RayHybridRtResources& resources,
                          graphics::RenderGraphTextureHandle gbufferNormal,
                          graphics::RenderGraphTextureHandle gbufferDepth,
                          graphics::RenderGraphBufferHandle paramsBuf,
                          graphics::RenderGraphAccelerationStructureHandle tlas,
                          graphics::RenderGraphBufferHandle bvhBuf,
                          graphics::RenderGraphBufferHandle positionsBuf,
                          graphics::RenderGraphBufferHandle indicesBuf,
                          graphics::ComputeTextureHandle rawOutput);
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
    graphics::RenderGraphBufferHandle indicesBuf_{};
    graphics::ComputeTextureHandle rawOutput_{};
};

class RayHybridSvgfTemporalPass final : public graphics::RenderGraphPass {
public:
    RayHybridSvgfTemporalPass(
        const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
        graphics::RenderGraphTextureHandle gbufferDepth,
        graphics::RenderGraphBufferHandle paramsBuf, graphics::RenderGraphBufferHandle prevHistory,
        graphics::RenderGraphBufferHandle currHistory, graphics::ComputeTextureHandle rawShadowAo,
        graphics::ComputeTextureHandle atrousInit, graphics::ComputeTextureHandle bentNormalOut);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphBufferHandle prevHistory_{};
    graphics::RenderGraphBufferHandle currHistory_{};
    graphics::ComputeTextureHandle rawShadowAo_{};
    graphics::ComputeTextureHandle atrousInit_{};
    graphics::ComputeTextureHandle bentNormalOut_{};
};

class RayHybridSvgfAtrousPass final : public graphics::RenderGraphPass {
public:
    RayHybridSvgfAtrousPass(
        const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
        graphics::RenderGraphTextureHandle gbufferDepth,
        graphics::RenderGraphBufferHandle paramsBuf, graphics::ComputeTextureHandle atrousIn,
        graphics::ComputeTextureHandle bentNormalIn, graphics::ComputeTextureHandle atrousOut,
        graphics::ComputeTextureHandle outputShadow, graphics::ComputeTextureHandle outputSsdo);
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
};

bool AddRayHybridShadowAoPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                                const RaySceneInputs& scene, RayGraphHandles& handles,
                                bool traceShadows, bool traceAo, std::string* reason = nullptr);

// ============================================================================
// M2 RenderGraphPasses: SurfelGI (Allocate -> Trace -> Sample -> GI SVGF)
// ============================================================================

class RayHybridSurfelAllocatePass final : public graphics::RenderGraphPass {
public:
    RayHybridSurfelAllocatePass(const RayHybridRtResources& resources,
                                graphics::RenderGraphTextureHandle gbufferNormal,
                                graphics::RenderGraphTextureHandle gbufferDepth,
                                graphics::RenderGraphBufferHandle paramsBuf,
                                graphics::RenderGraphBufferHandle surfelPool,
                                graphics::RenderGraphBufferHandle surfelStamp);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayHybridRtResources& resources_;
    graphics::RenderGraphTextureHandle gbufferNormal_{};
    graphics::RenderGraphTextureHandle gbufferDepth_{};
    graphics::RenderGraphBufferHandle paramsBuf_{};
    graphics::RenderGraphBufferHandle surfelPool_{};
    graphics::RenderGraphBufferHandle surfelStamp_{};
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
        graphics::RenderGraphBufferHandle materialsBuf);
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
};

class RayHybridSurfelSamplePass final : public graphics::RenderGraphPass {
public:
    RayHybridSurfelSamplePass(const RayHybridRtResources& resources,
                              graphics::RenderGraphTextureHandle gbufferNormal,
                              graphics::RenderGraphTextureHandle gbufferDepth,
                              graphics::RenderGraphBufferHandle paramsBuf,
                              graphics::RenderGraphBufferHandle surfelIn,
                              graphics::RenderGraphBufferHandle surfelStamp,
                              graphics::ComputeTextureHandle rawGiOut);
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
};

class RayHybridGiSvgfTemporalPass final : public graphics::RenderGraphPass {
public:
    RayHybridGiSvgfTemporalPass(const RayHybridRtResources& resources,
                                graphics::RenderGraphTextureHandle gbufferNormal,
                                graphics::RenderGraphTextureHandle gbufferDepth,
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
                              graphics::ComputeTextureHandle outputGi);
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
};

bool AddRayHybridSurfelGiPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                                const RaySceneInputs& scene, RayGraphHandles& handles,
                                std::string* reason = nullptr);

} // namespace mikudancestudio::ray
