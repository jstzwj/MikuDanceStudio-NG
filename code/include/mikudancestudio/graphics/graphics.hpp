#pragma once
#include "command_buffer.hpp"
#include "program.hpp"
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
    static GraphicsResult ExecuteCommandBufferAsync(CommandBuffer& buffer,
                                                    ComputeQueueType queueType,
                                                    GraphicsFence& completion);
    // Wait for all submissions issued through this runtime.
    static bool WaitForPending(std::uint32_t timeoutMs, std::string& reason);

    static MeshHandle CreateMesh(const MeshDesc& description, std::string& reason);
    static TextureHandle CreateTexture(const TextureDesc& description, ByteView pixels,
                                       std::string& reason);
    static RenderTextureHandle CreateRenderTexture(const RenderTextureDesc& description,
                                                   std::string& reason);
    static MaterialHandle CreateMaterial(const MaterialDesc& description, std::string& reason);
    static GraphicsBufferHandle CreateBuffer(const BufferDesc& description, ByteView bytes,
                                             std::string& reason);
    // Creates an immutable generic shader program. The backend compiles or
    // reflects it immediately; failure leaves no program registered.
    static ProgramHandle CreateProgram(const ProgramDesc& description, std::string& reason);
    static ComputeProgramHandle CreateComputeProgram(const ComputeProgramDesc& description,
                                                     std::string& reason);
    static ComputeTextureHandle CreateComputeTexture(const ComputeTextureDesc& description,
                                                     std::string& reason);
    static AccelerationStructureHandle
    CreateBottomLevelAS(const AccelerationStructureTriangleGeometry* geometries, std::size_t count,
                        std::string& reason);
    static AccelerationStructureHandle
    CreateTopLevelAS(const AccelerationStructureInstance* instances, std::size_t count,
                     std::string& reason);
    static bool ReadComputeTexture(ComputeTextureHandle texture, void* output, std::size_t rowPitch,
                                   std::size_t bytes, std::string& reason);
    static void Destroy(ComputeTextureHandle texture);
    static void Destroy(AccelerationStructureHandle handle);
    static GraphicsResult DispatchCompute(ComputeProgramHandle program,
                                          const ComputeBufferBinding* bindings,
                                          std::uint32_t bindingCount, std::uint32_t groupsX,
                                          std::uint32_t groupsY, std::uint32_t groupsZ);
    static GraphicsResult DispatchCompute(ComputeProgramHandle program,
                                          const ComputeBindings& bindings, std::uint32_t groupsX,
                                          std::uint32_t groupsY, std::uint32_t groupsZ);
    static GraphicsResult DispatchComputeAsync(ComputeProgramHandle program,
                                               const ComputeBindings& bindings,
                                               std::uint32_t groupsX, std::uint32_t groupsY,
                                               std::uint32_t groupsZ, ComputeFence& fence);
    static GraphicsResult DispatchComputeAsync(ComputeProgramHandle program,
                                               const ComputeBindings& bindings,
                                               std::uint32_t groupsX, std::uint32_t groupsY,
                                               std::uint32_t groupsZ, const GraphicsFence* waitFor,
                                               ComputeFence& fence);
    static GraphicsResult DispatchComputeAsync(ComputeProgramHandle program,
                                               const ComputeBindings& bindings,
                                               std::uint32_t groupsX, std::uint32_t groupsY,
                                               std::uint32_t groupsZ, const ComputeFence* waitFor,
                                               ComputeFence& fence);
    static bool WriteBuffer(GraphicsBufferHandle buffer, ByteView bytes, std::string& reason);
    static bool ReadBuffer(GraphicsBufferHandle buffer, void* output, std::size_t bytes,
                           std::string& reason);
    static void Destroy(MeshHandle handle);
    static void Destroy(TextureHandle handle);
    static void Destroy(RenderTextureHandle handle);
    static void Destroy(MaterialHandle handle);
    static void Destroy(GraphicsBufferHandle handle);
    static void Destroy(ProgramHandle handle);
    static void Destroy(ComputeProgramHandle handle);

    static const SystemInfoSnapshot& Info();
    static GraphicsStats Stats();
};

} // namespace mikudancestudio::graphics
