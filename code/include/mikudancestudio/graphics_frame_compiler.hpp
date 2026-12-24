#pragma once

#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace mikudancestudio::graphics {

// System-layer offline RenderGraph -> rhi::RenderFrame compiler.
// Allows host/editor scene bridges to execute user-layer RenderGraphPass
// pipelines directly through graphics::RenderGraph without duplicating pass
// orchestration and without requiring an active GraphicsHost singleton.
class OfflineRenderGraphCompiler {
public:
    OfflineRenderGraphCompiler();
    ~OfflineRenderGraphCompiler();
    OfflineRenderGraphCompiler(const OfflineRenderGraphCompiler&) = delete;
    OfflineRenderGraphCompiler& operator=(const OfflineRenderGraphCompiler&) = delete;

    // RAII scope that binds this compiler's offline GraphicsRuntime as active
    // for Graphics::CreateProgram/CreateMaterial/CreateMesh/RenderGraph::Compile,
    // restoring any previous active runtime when destroyed.
    class Scope {
    public:
        explicit Scope(OfflineRenderGraphCompiler& owner);
        ~Scope();
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        OfflineRenderGraphCompiler* owner_ = nullptr;
    };

    Scope Activate() { return Scope(*this); }

    // Zero-copy external geometry & texture registration from an existing
    // rhi::RenderFrame (preserves original ReplayResourceKey versions for GPU
    // buffer/texture cache hits). Must be called inside an Activate() scope.
    MeshHandle ImportExternalMesh(const rhi::ModelReplayDraw& draw,
                                  std::shared_ptr<const rhi::ModelReplayResource> vertices,
                                  std::shared_ptr<const rhi::ModelReplayResource> indices,
                                  std::string& reason);
    TextureHandle ImportExternalTexture(std::shared_ptr<const rhi::ModelReplayResource> texture,
                                        std::string& reason);

    // Compile a recorded RenderGraph into a validated rhi::RenderFrame.
    // Remaps the graph's final output target to `finalTargetId` and (if non-zero)
    // `mainDepthHandle` to `depthTargetId` so external overlays can composite
    // cleanly over the compiled frame. Must be called inside an Activate() scope.
    bool CompileToRenderFrame(RenderGraph& graph, RenderTextureHandle mainDepthHandle,
                              std::uint64_t finalTargetId, std::uint64_t depthTargetId,
                              rhi::RenderFrame& outFrame, std::string& reason);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Register a draw range on the bound GraphicsHost. Ranges sharing replay
// keys must reference the same buffers. Release the handle with Graphics::Destroy.
MeshHandle ImportFrameMesh(const rhi::ModelReplayDraw& draw,
                           std::shared_ptr<const rhi::ModelReplayResource> vertices,
                           std::shared_ptr<const rhi::ModelReplayResource> indices,
                           std::string& reason);

// Queue an immutable copy of a submitted RGBA8 target on a matching adapter.
// A valid ready future must succeed before recycling the source or importing.
std::shared_ptr<const rhi::SharedRgbaBuffer>
ShareFrameTarget(RenderTextureHandle target, unsigned width, unsigned height,
                 const std::array<std::uint8_t, 16>& destinationDevice);

} // namespace mikudancestudio::graphics
