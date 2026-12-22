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
// - Raw RT Shadow + RTAO + BentNormal texture (Rgba16Float)
// - Persistent ping-pong SVGF temporal history SSBOs + à-trous wavelet textures
// - Denoised Shadow & SSDO/RTAO outputs directly sampleable by RayDeferredOpaquePass
class RayHybridRtResources {
public:
    RayHybridRtResources() = default;
    ~RayHybridRtResources();
    RayHybridRtResources(const RayHybridRtResources&) = delete;
    RayHybridRtResources& operator=(const RayHybridRtResources&) = delete;

    // Build acceleration structure and geometry buffers (reusable across frames/resizes).
    bool BuildGeometry(const RayPTMesh& mesh, std::string& reason,
                       RayPTTraversal traversal = RayPTTraversal::Auto,
                       const std::vector<RayPTMaterial>* materials = nullptr);

    // Allocate or resize screen-space compute textures, SVGF history buffers, and programs.
    bool EnsureRenderTargets(std::uint32_t width, std::uint32_t height, std::string& reason);

    // Convenience helper: BuildGeometry + EnsureRenderTargets in one call.
    bool Build(const RayPTMesh& mesh, std::uint32_t width, std::uint32_t height,
               std::string& reason, RayPTTraversal traversal = RayPTTraversal::Auto,
               const std::vector<RayPTMaterial>* materials = nullptr);

    // Upload per-frame camera, sun, RTAO, and SVGF parameters before graph execution.
    bool UpdateParams(const RaySceneInputs& scene, bool traceShadows, bool traceAo,
                      std::string& reason, bool allowHistory = true);

    // Advance temporal ping-pong state and record previous camera matrices after Execute().
    void CommitFrame();
    void ResetHistory();
    void Release();

    // Read back Rgba16Float outputs unpacked to linear float4 per pixel (for tests/diagnostics).
    bool ReadRawShadowAo(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadOutputShadow(std::vector<float>& outRgba, std::string& reason) const;
    bool ReadOutputSsdo(std::vector<float>& outRgba, std::string& reason) const;

    bool HasGeometry() const { return bool(tlas_) || bool(bvhBuffer_); }
    bool Valid() const {
        return HasGeometry() && width_ > 0 && height_ > 0 && bool(shadowAoProgram_) &&
               bool(svgfTemporalProgram_) && bool(svgfAtrousProgram_) && bool(rawShadowAo_) &&
               bool(outputShadow_) && bool(outputSsdo_);
    }
    bool UsesRayQuery() const { return usesRayQuery_; }
    std::uint32_t Width() const { return width_; }
    std::uint32_t Height() const { return height_; }
    std::uint32_t FrameIndex() const { return frameIndex_; }
    std::uint32_t ActiveAtrousIterations() const { return activeAtrousIterations_; }
    bool HasHistory() const { return hasHistory_; }

    graphics::AccelerationStructureHandle Tlas() const { return tlas_; }
    graphics::GraphicsBufferHandle BvhBuffer() const { return bvhBuffer_; }
    graphics::GraphicsBufferHandle PositionsBuffer() const { return positionsBuffer_; }
    graphics::GraphicsBufferHandle IndicesBuffer() const { return indicesBuffer_; }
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

    static constexpr std::uint32_t kMaxAtrousIterations = 5;

private:
    bool EnsurePrograms(std::string& reason);
    void ReleaseGeometry();
    void ReleaseRenderTargets();

    // Acceleration & geometry buffers
    bool usesRayQuery_ = false;
    std::uint32_t bvhNodeCount_ = 0;
    std::uint32_t bvhTriangleOffset_ = 0;
    std::uint32_t triangleCount_ = 0;
    graphics::AccelerationStructureHandle blas_{};
    graphics::AccelerationStructureHandle tlas_{};
    graphics::GraphicsBufferHandle bvhBuffer_{};
    graphics::GraphicsBufferHandle positionsBuffer_{};
    graphics::GraphicsBufferHandle indicesBuffer_{};

    // Screen-space resources & SVGF state
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::uint32_t frameIndex_ = 0;
    std::uint32_t historyIndex_ = 0;
    std::uint32_t activeAtrousIterations_ = 1;
    bool hasHistory_ = false;
    bool paramsPrepared_ = false;
    graphics::Matrix4x4 prevView_{};
    graphics::Matrix4x4 prevViewProj_{};
    graphics::Matrix4x4 pendingView_{};
    graphics::Matrix4x4 pendingViewProj_{};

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
};

// User-layer RenderGraphPass: traces RT soft sun shadows + RTAO + bent normal
// directly from G-Buffer GB2 (view normal) and GB4 (linear depth).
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

// User-layer RenderGraphPass: SVGF temporal reprojection + moments + variance bootstrap.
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

// User-layer RenderGraphPass: variance-guided à-trous wavelet pass (+ final resolve).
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

// Registers RayHybridShadowAoPass + RayHybridSvgfTemporalPass + N x RayHybridSvgfAtrousPass
// into `graph`, updating `handles.hybridShadowTex` / `handles.hybridSsdoTex` accordingly.
bool AddRayHybridShadowAoPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                                const RaySceneInputs& scene, RayGraphHandles& handles,
                                bool traceShadows, bool traceAo, std::string* reason = nullptr);

} // namespace mikudancestudio::ray
