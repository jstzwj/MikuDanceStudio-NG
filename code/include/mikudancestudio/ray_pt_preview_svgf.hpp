#pragma once

#include "mikudancestudio/ray_pt_passes.hpp"

namespace mikudancestudio::ray {

struct RayPTPreviewSvgfSettings {
    std::uint32_t historyMax = 16;
    float depthRel = 0.05f;
    float normalDot = 0.9f;
    float alphaMin = 0.05f;
};

// Bound to the current GraphicsHost. Reuse at one extent, invalidate when scene
// content changes, and release with the owning host bound (like RayPTGpuResources).
class RayPTPreviewSvgfResources {
public:
    RayPTPreviewSvgfResources() = default;
    ~RayPTPreviewSvgfResources();
    RayPTPreviewSvgfResources(const RayPTPreviewSvgfResources&) = delete;
    RayPTPreviewSvgfResources& operator=(const RayPTPreviewSvgfResources&) = delete;

    bool Build(std::uint32_t width, std::uint32_t height, std::string& reason);
    // filmSamples is the total spp already represented by the linear film.
    // With allowHistory=false the raw film mean seeds new history without blending twice.
    bool UpdateParams(const RayPTCamera& camera, float exposure, std::string& reason,
                      bool allowHistory = true, std::uint32_t filmSamples = 1,
                      const RayPTPreviewSvgfSettings& settings = {});
    // Only after the enqueued graph has completed successfully on the GPU.
    void CommitFrame();
    void InvalidateHistory();
    void Release();
    bool Valid() const;

    graphics::ComputeTextureHandle OutputTexture() const { return output_; }
    // The caller must wait for the produced frame before reading (commit may follow readback).
    bool ReadOutputRgba(std::vector<std::uint8_t>& rgba, std::string& reason) const;
    // Explicit diagnostic readback of the last committed frame (row-major; 0 for invalid guides).
    bool ReadHistoryLength(std::vector<float>& length, std::string& reason) const;

private:
    friend graphics::ComputeTextureHandle AddRayPTPreviewSvgfPasses(graphics::RenderGraph&,
                                                                    RayPTPreviewSvgfResources&,
                                                                    graphics::ComputeTextureHandle,
                                                                    graphics::ComputeTextureHandle,
                                                                    graphics::ComputeTextureHandle);

    std::array<graphics::ComputeProgramHandle, 3> programs_{};
    std::array<graphics::GraphicsBufferHandle, 2> history_{};
    graphics::GraphicsBufferHandle params_{};
    graphics::ComputeTextureHandle atrous_{}, output_{};
    RayPTCamera pendingCamera_{}, previousCamera_{};
    std::uint32_t width_ = 0, height_ = 0;
    unsigned previousIndex_ = 0;
    bool hasHistory_ = false, prepared_ = false, enqueued_ = false;
};

// Append temporal reprojection, one à-trous pass, and à-trous + display resolve.
// The three RGBA16F inputs must already be graph-imported. Both guide W values
// must be positive for reuse. W - 1 in position/normal encodes the low/high 11 bits
// of a shared material/albedo signature (perceptual RGB 5:5:5, then 7 material bits).
// No input is modified.
graphics::ComputeTextureHandle
AddRayPTPreviewSvgfPasses(graphics::RenderGraph& graph, RayPTPreviewSvgfResources& resources,
                          graphics::ComputeTextureHandle linear,
                          graphics::ComputeTextureHandle guidePosition,
                          graphics::ComputeTextureHandle guideNormal);

} // namespace mikudancestudio::ray
