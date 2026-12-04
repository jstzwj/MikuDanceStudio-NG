#pragma once
#include "command_buffer.hpp"
#include "system_info.hpp"

namespace mikudancestudio::graphics {

// Execution entry for the application layer. M1 only validates and reports
// that no Graphics context is initialized; M2 wires the frame compiler.
class Graphics {
public:
    static GraphicsResult ExecuteCommandBuffer(CommandBuffer& buffer);
    static GraphicsResult Submit(GraphicsFence* fence = nullptr);
    static GraphicsResult ExecuteCommandBufferImmediate(CommandBuffer& buffer,
                                                        GraphicsFence* fence = nullptr);
    static GraphicsResult ExecuteCommandBufferAsync(CommandBuffer& buffer,
                                                    ComputeQueueType queueType);

    static MeshHandle CreateMesh(const MeshDesc& description, std::string& reason);
    static TextureHandle CreateTexture(const TextureDesc& description, ByteView pixels,
                                       std::string& reason);
    static RenderTextureHandle CreateRenderTexture(const RenderTextureDesc& description,
                                                   std::string& reason);
    static MaterialHandle CreateMaterial(const MaterialDesc& description, std::string& reason);
    static GraphicsBufferHandle CreateBuffer(const BufferDesc& description, ByteView bytes,
                                             std::string& reason);
    static void Destroy(MeshHandle handle);
    static void Destroy(TextureHandle handle);
    static void Destroy(RenderTextureHandle handle);
    static void Destroy(MaterialHandle handle);
    static void Destroy(GraphicsBufferHandle handle);

    static const SystemInfoSnapshot& Info();
    static GraphicsStats Stats();
};

} // namespace mikudancestudio::graphics
