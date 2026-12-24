#pragma once
#include "frame_compiler.hpp"
#include "resource_registry.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/graphics/system_info.hpp"
#include <memory>
#include <unordered_map>
#include <string>

namespace mikudancestudio::graphics::detail {

class GraphicsContext {
public:
    static std::unique_ptr<GraphicsContext>
    CreateOffscreen(rhi::Backend backend, std::uint32_t width, std::uint32_t height,
                    std::string& reason, bool softwareDriver = false);
    static std::unique_ptr<GraphicsContext> CreateWindow(const rhi::SwapchainDesc& description,
                                                         const rhi::BackendOptions& options,
                                                         std::string& reason);
    static std::unique_ptr<GraphicsContext> CreateCompilerOnly();
    static std::unique_ptr<GraphicsContext> BorrowCompute(rhi::Device&, rhi::Backend);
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
    MeshHandle ImportExternalMesh(const rhi::ModelReplayDraw& draw,
                                  std::shared_ptr<const rhi::ModelReplayResource> vertices,
                                  std::shared_ptr<const rhi::ModelReplayResource> indices,
                                  std::string& reason);
    TextureHandle CreateTexture(const TextureDesc& description, ByteView pixels,
                                std::string& reason);
    TextureHandle ImportExternalTexture(std::shared_ptr<const rhi::ModelReplayResource> texture,
                                        std::string& reason);
    MaterialHandle CreateMaterial(const MaterialDesc& description, std::string& reason);
    ProgramHandle CreateProgram(const ProgramDesc& description, std::string& reason);
    ComputeProgramHandle CreateComputeProgram(const ComputeProgramDesc& description,
                                              std::string& reason);
    ComputeTextureHandle CreateComputeTexture(const ComputeTextureDesc& description,
                                              std::string& reason);
    rhi::Handle NativeComputeTexture(ComputeTextureHandle) const;
    rhi::Handle NativeRenderTexture(std::uint64_t scene, RenderTextureHandle target) const;
    AccelerationStructureHandle
    CreateBottomLevelAS(const AccelerationStructureTriangleGeometry* geometries, std::size_t count,
                        std::string& reason);
    AccelerationStructureHandle CreateTopLevelAS(const AccelerationStructureInstance* instances,
                                                 std::size_t count, std::string& reason);
    bool ReadComputeTexture(ComputeTextureHandle texture, void* output, std::size_t rowPitch,
                            std::size_t bytes, std::string& reason);
    GraphicsBufferHandle CreateBuffer(const BufferDesc& description, ByteView bytes,
                                      std::string& reason);
    bool WriteBuffer(GraphicsBufferHandle buffer, ByteView bytes, std::string& reason);
    GraphicsResult DispatchComputeBatch(const CompiledGraphStep* steps, std::size_t count,
                                        bool profile);
    GraphicsResult ResolveComputeTextures(const CompiledComputeStep& compute,
                                          std::vector<rhi::ComputeTextureBinding>& textures) const;
    GraphicsResult DispatchCompute(ComputeProgramHandle program,
                                   const ComputeBufferBinding* bindings, std::uint32_t bindingCount,
                                   std::uint32_t groupsX, std::uint32_t groupsY,
                                   std::uint32_t groupsZ);
    GraphicsResult
    DispatchCompute(ComputeProgramHandle program, const ComputeBindings& bindings,
                    std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ,
                    const std::vector<rhi::ComputeTextureBinding>& extraTextures = {});
    rhi::ComputeToken
    DispatchComputeAsync(ComputeProgramHandle program, const ComputeBindings& bindings,
                         std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ,
                         rhi::CompletionToken waitFor, std::string& reason,
                         const std::vector<rhi::ComputeTextureBinding>& extraTextures = {});
    rhi::CompletionState PollCompute(rhi::ComputeToken token);
    bool WaitCompute(rhi::ComputeToken token, std::uint32_t timeoutMs);
    void SetComputeWait(rhi::ComputeToken token);
    bool ReadBuffer(GraphicsBufferHandle buffer, void* output, std::size_t bytes,
                    std::string& reason);
    void Destroy(MeshHandle handle);
    void Destroy(TextureHandle handle);
    void Destroy(MaterialHandle handle);
    void Destroy(ProgramHandle handle);
    void Destroy(ComputeProgramHandle handle);
    void Destroy(ComputeTextureHandle handle);
    void Destroy(AccelerationStructureHandle handle);
    void Destroy(GraphicsBufferHandle handle);

    bool Submit(const FrameCommandStream& stream, rhi::CompletionToken& token, std::string& reason);
    bool SubmitFrame(const rhi::RenderFrame& frame, std::uint64_t scene,
                     rhi::CompletionToken& token, std::string& reason);
    bool WaitAndCollect(const rhi::CompletionToken& token, std::uint32_t timeoutMs,
                        std::string& reason);
    bool ReadTarget(std::uint64_t scene, RenderTextureHandle target,
                    rhi::AttachmentReadback& readback, std::string& reason);
    bool ReadPresentation(rhi::RgbaImage& image, std::string& reason);
    bool Resize(std::uint32_t width, std::uint32_t height, std::string& reason);
    bool Present(std::string& reason);
    bool UnloadScene(std::uint64_t scene, std::string& reason, std::uint64_t keepTarget = 0,
                     std::uint64_t keepTarget2 = 0);
    rhi::SceneRenderer* Renderer() { return renderer_.get(); }
    bool Pending() const { return !pending_.empty(); }
    std::size_t PendingCount() const { return pending_.size(); }
    const rhi::CompletionToken& PendingToken() const { return pendingToken_; }
    bool IsComplete(const rhi::CompletionToken& token) const;
    rhi::Handle EnsureTexture(TextureHandle handle, std::string& reason);

private:
    GraphicsContext() = default;

    rhi::Backend backendType_ = rhi::Backend::Null;
    rhi::OffscreenBackendDevice backend_;
    rhi::Device* borrowedDevice_ = nullptr;
    rhi::BackendDevice windowBackend_;
    rhi::SwapchainDesc windowDescription_;
    bool windowMode_ = false;
    bool compilerOnly_ = false;
    std::unique_ptr<rhi::SceneRenderer> renderer_;
    ResourceRegistry registry_;
    std::unordered_map<std::uint64_t, rhi::ComputeProgramDesc> computePrograms_;
    struct BufferRecord {
        rhi::Handle handle;
        BufferDesc description;
    };
    std::unordered_map<std::uint64_t, BufferRecord> buffers_;
    std::unordered_map<std::uint64_t, rhi::Handle> textureHandles_;
    std::unordered_map<std::uint64_t, rhi::Handle> computeTextures_;
    std::unordered_map<std::uint64_t, rhi::Handle> accelerationStructures_;
    bool MapComputeBindings(ComputeProgramHandle program, const ComputeBindings& values,
                            rhi::ComputeDispatch& native,
                            const rhi::ComputeProgramDesc*& description, std::string& reason,
                            const std::vector<rhi::ComputeTextureBinding>& extraTextures = {});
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
