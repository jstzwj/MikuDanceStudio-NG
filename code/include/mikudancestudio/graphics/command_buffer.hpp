#pragma once
#include "types.hpp"
#include <memory>

namespace mikudancestudio::graphics {

class Graphics;
namespace detail {
class CommandBufferAccess;
}

// Ordered CPU command stream. Recording does not touch the GPU; Graphics owns
// scheduling and frame submission.
class CommandBuffer {
public:
    CommandBuffer();
    ~CommandBuffer();
    CommandBuffer(CommandBuffer&&) noexcept;
    CommandBuffer& operator=(CommandBuffer&&) noexcept;
    CommandBuffer(const CommandBuffer&) = delete;
    CommandBuffer& operator=(const CommandBuffer&) = delete;

    // Render target / pass state.
    void SetRenderTarget(RenderTextureHandle color, RenderTextureHandle depth = {},
                         LoadOp colorLoad = LoadOp::Clear, StoreOp colorStore = StoreOp::Store,
                         LoadOp depthLoad = LoadOp::Clear, StoreOp depthStore = StoreOp::Store,
                         Color clear = {0, 0, 0, 1}, float clearDepth = 1,
                         std::uint8_t clearStencil = 0);
    void SetRenderTargets(const RenderTargetBinding* colors, std::size_t colorCount,
                          const RenderTargetBinding* depth = nullptr);
    void ClearRenderTarget(bool color, bool depth, bool stencil, Color clear, float clearDepth,
                           std::uint8_t clearStencil);

    // Pipeline and bindings.
    void SetViewport(Viewport viewport);
    void SetPipeline(MaterialHandle material, int pass = -1);
    void SetTexture(std::uint32_t slot, TextureHandle texture);
    // Bind a render target as a sampled texture. Requires a later pass to
    // declare the target in its sampled set.
    void SetTexture(std::uint32_t slot, RenderTextureHandle texture);
    // Bind a same-device compute storage texture (Rgba8, Rgba16Float or R32Float)
    // as a sampled pixel-shader texture without CPU readback or copy.
    void SetTexture(std::uint32_t slot, ComputeTextureHandle texture);
    void SetConstantBuffer(std::uint32_t slot, ByteView bytes);

    // Draw / copy / post-process.
    void DrawMesh(MeshHandle mesh, const Matrix4x4& world, MaterialHandle material,
                  std::uint32_t submesh = 0, int pass = -1);
    void Blit(TextureHandle source, RenderTextureHandle destination, MaterialHandle material = {});
    void Blit(RenderTextureHandle source, RenderTextureHandle destination,
              MaterialHandle material = {});
    void CopyTexture(TextureHandle source, RenderTextureHandle destination);
    void GenerateMips(RenderTextureHandle texture);

    // Temporary render targets. The returned handle is valid until Release.
    TemporaryTextureId GetTemporaryRT(const RenderTextureDesc& description);
    void ReleaseTemporaryRT(TemporaryTextureId texture);

    // Global shader state (recorded for later compilation).
    void SetGlobalTexture(std::uint32_t name, TextureHandle texture);
    void SetGlobalFloat(std::uint32_t name, float value);
    void SetGlobalVector(std::uint32_t name, float x, float y, float z, float w);

    // Profiling and synchronization.
    void BeginSample(const char* name);
    void EndSample();
    GraphicsFence CreateGraphicsFence(GraphicsFenceType type, SynchronisationStage stage);
    void WaitOnGraphicsFence(GraphicsFence fence);

    // Lifecycle / diagnostics.
    void Clear();
    bool Empty() const;
    std::size_t SizeInBytes() const;
    bool Validate(std::string& reason) const;
    void SetName(const std::string& name);
    const std::string& Name() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    friend class Graphics;
    friend class detail::CommandBufferAccess;
};

} // namespace mikudancestudio::graphics
