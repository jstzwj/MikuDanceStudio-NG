#pragma once

#include "mikudancestudio/graphics/render_graph.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace mikudancestudio::ray {

class RayPTPreviewDenoiseResources;

struct RayPTPreviewDenoiseGraphHandles {
    graphics::RenderGraphBufferHandle params{};
    graphics::ComputeTextureHandle output{};
};

// Owns a display-referred RGBA8 result, separate from the path tracer's film.
// Build, update and release with the owning GraphicsHost bound.
class RayPTPreviewDenoiseResources {
public:
    RayPTPreviewDenoiseResources() = default;
    ~RayPTPreviewDenoiseResources();
    RayPTPreviewDenoiseResources(const RayPTPreviewDenoiseResources&) = delete;
    RayPTPreviewDenoiseResources& operator=(const RayPTPreviewDenoiseResources&) = delete;

    bool Build(std::uint32_t width, std::uint32_t height, std::string& reason);
    bool UpdateParams(float exposure, float tolerance, std::string& reason);
    void Release();
    bool Valid() const { return program_ && params_ && output_; }
    graphics::ComputeTextureHandle OutputTexture() const { return output_; }
    bool ReadOutputRgba(std::vector<std::uint8_t>& rgba, std::string& reason) const;

private:
    friend class RayPTPreviewDenoisePass;
    friend RayPTPreviewDenoiseGraphHandles
    ImportRayPTPreviewDenoiseResources(graphics::RenderGraph&, const RayPTPreviewDenoiseResources&);

    graphics::ComputeProgramHandle program_{};
    graphics::GraphicsBufferHandle params_{};
    graphics::ComputeTextureHandle output_{};
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
};

RayPTPreviewDenoiseGraphHandles
ImportRayPTPreviewDenoiseResources(graphics::RenderGraph& graph,
                                   const RayPTPreviewDenoiseResources& resources);

// Reads the imported Rgba16Float film at the denoiser's full output extent.
// Must be added after the path trace (and before any consumer of its result).
class RayPTPreviewDenoisePass final : public graphics::RenderGraphPass {
public:
    RayPTPreviewDenoisePass(const RayPTPreviewDenoiseResources& resources,
                            graphics::ComputeTextureHandle linear,
                            RayPTPreviewDenoiseGraphHandles handles);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext&) override {}

private:
    const RayPTPreviewDenoiseResources& resources_;
    graphics::ComputeTextureHandle linear_{};
    RayPTPreviewDenoiseGraphHandles handles_{};
};

// Owns only the reusable RGBA8 nearest-neighbor scale program.
class RayPTPreviewScaleResources {
public:
    RayPTPreviewScaleResources() = default;
    ~RayPTPreviewScaleResources();
    RayPTPreviewScaleResources(const RayPTPreviewScaleResources&) = delete;
    RayPTPreviewScaleResources& operator=(const RayPTPreviewScaleResources&) = delete;

    bool Build(std::string& reason);
    void Release();
    bool Valid() const { return bool(program_); }

private:
    friend class RayPTPreviewScalePass;
    graphics::ComputeProgramHandle program_{};
};

// Copies/scales all four channels to a distinct, caller-owned RGBA8 texture.
// Both textures must be imported; width and height are the destination extent.
class RayPTPreviewScalePass final : public graphics::RenderGraphPass {
public:
    RayPTPreviewScalePass(const RayPTPreviewScaleResources& resources,
                          graphics::ComputeTextureHandle input,
                          graphics::ComputeTextureHandle output, std::uint32_t width,
                          std::uint32_t height);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext&) override {}

private:
    const RayPTPreviewScaleResources& resources_;
    graphics::ComputeTextureHandle input_{};
    graphics::ComputeTextureHandle output_{};
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
};

} // namespace mikudancestudio::ray
