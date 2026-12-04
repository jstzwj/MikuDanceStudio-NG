#pragma once
#include "frame_compiler.hpp"
#include "resource_registry.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/graphics/system_info.hpp"
#include <memory>
#include <string>

namespace mikudancestudio::graphics::detail {

class GraphicsContext {
public:
    static std::unique_ptr<GraphicsContext> CreateOffscreen(rhi::Backend backend,
                                                            std::uint32_t width,
                                                            std::uint32_t height,
                                                            std::string& reason);
    static std::unique_ptr<GraphicsContext> CreateWindow(const rhi::SwapchainDesc& description,
                                                         const rhi::BackendOptions& options,
                                                         std::string& reason);
    ~GraphicsContext();
    GraphicsContext(const GraphicsContext&) = delete;
    GraphicsContext& operator=(const GraphicsContext&) = delete;

    ResourceRegistry& Registry() { return registry_; }
    const ResourceRegistry& Registry() const { return registry_; }
    rhi::Backend BackendType() const { return backendType_; }
    rhi::Device& Device();
    const rhi::Device& Device() const;
    const SystemInfoSnapshot& Info() const { return info_; }
    bool WindowMode() const { return windowMode_; }

    RenderTextureHandle CreateRenderTexture(const RenderTextureDesc& description,
                                            std::string& reason);
    bool DestroyRenderTexture(RenderTextureHandle handle);
    MeshHandle CreateMesh(const MeshDesc& description, std::string& reason);
    TextureHandle CreateTexture(const TextureDesc& description, ByteView pixels,
                                std::string& reason);
    MaterialHandle CreateMaterial(const MaterialDesc& description, std::string& reason);
    void Destroy(MeshHandle handle);
    void Destroy(TextureHandle handle);
    void Destroy(MaterialHandle handle);

    bool Submit(const FrameCommandStream& stream, rhi::CompletionToken& token,
                std::string& reason);
    bool SubmitFrame(const rhi::RenderFrame& frame, std::uint64_t scene,
                     rhi::CompletionToken& token, std::string& reason);
    bool WaitAndCollect(const rhi::CompletionToken& token, std::uint32_t timeoutMs,
                        std::string& reason);
    bool ReadTarget(std::uint64_t scene, RenderTextureHandle target,
                    rhi::AttachmentReadback& readback, std::string& reason);
    bool ReadPresentation(rhi::RgbaImage& image, std::string& reason);
    bool Resize(std::uint32_t width, std::uint32_t height, std::string& reason);
    bool Present(std::string& reason);
    bool UnloadScene(std::uint64_t scene, std::string& reason);
    bool Pending() const { return !pending_.empty(); }
    std::size_t PendingCount() const { return pending_.size(); }
    const rhi::CompletionToken& PendingToken() const { return pendingToken_; }
    bool IsComplete(const rhi::CompletionToken& token) const;

private:
    GraphicsContext() = default;

    rhi::Backend backendType_ = rhi::Backend::Null;
    rhi::OffscreenBackendDevice backend_;
    rhi::BackendDevice windowBackend_;
    rhi::SwapchainDesc windowDescription_;
    bool windowMode_ = false;
    std::unique_ptr<rhi::SceneRenderer> renderer_;
    ResourceRegistry registry_;
    SystemInfoSnapshot info_;
    std::uint64_t nextHandle_ = 1;
    struct PendingFrame {
        std::unique_ptr<rhi::PreparedModelFrame> prepared;
        rhi::CompletionToken token;
        std::uint64_t scene = 0;
    };
    std::vector<PendingFrame> pending_;
    rhi::CompletionToken pendingToken_{};
};

} // namespace mikudancestudio::graphics::detail
