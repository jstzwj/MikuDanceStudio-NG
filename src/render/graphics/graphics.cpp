#include "mikudancestudio/graphics/graphics.hpp"
#include "command_buffer_internal.hpp"
#include "graphics_runtime.hpp"

namespace mikudancestudio::graphics {

bool GraphicsFence::IsValid() const {
    return value != 0;
}

bool GraphicsFence::IsComplete() const {
    return detail::IsFenceComplete(value);
}

bool GraphicsFence::Wait(std::uint32_t timeoutMs) {
    std::string reason;
    return detail::WaitForFence(value, timeoutMs, reason);
}

bool ComputeFence::IsValid() const {
    return value != 0;
}

bool ComputeFence::IsComplete() const {
    return detail::IsComputeFenceComplete(value);
}

bool ComputeFence::Wait(std::uint32_t timeoutMs) const {
    std::string reason;
    return detail::WaitForComputeFence(value, timeoutMs, reason);
}

GraphicsResult Graphics::ExecuteCommandBuffer(CommandBuffer& buffer) {
    std::string reason;
    if (!buffer.Validate(reason))
        return {false, reason};
    auto* runtime = detail::ActiveRuntime();
    if (!runtime)
        return {false, "graphics_not_initialized"};
    if (!runtime->frameBegun)
        return {false, "frame_not_begun"};
    if (const auto* compiledCommands = detail::CommandBufferAccess::CompiledCommands(buffer)) {
        if (!runtime->stream.buffers.empty() || !runtime->stream.compiledScenes.empty())
            return {false, "compiled_scene_batch_not_supported"};
        const auto* registry = detail::CommandBufferAccess::CompiledRegistry(buffer);
        if (!registry)
            return {false, "compiled_scene_registry_missing"};
        detail::CompiledSceneCommand command;
        detail::CompiledFrame compiledFrame;
        if (!detail::CompileFrame(*compiledCommands, *registry, compiledFrame, reason))
            return {false, reason};
        command.frame = std::move(compiledFrame.frame);
        command.logicalScene = detail::CommandBufferAccess::CompiledLogicalScene(buffer);
        command.renderScene = detail::CommandBufferAccess::CompiledRenderScene(buffer);
        command.target = detail::CommandBufferAccess::CompiledTarget(buffer);
        runtime->stream.compiledScenes.push_back(std::move(command));
        return {true, {}};
    }
    auto snapshot = detail::CommandBufferAccess::Capture(buffer);
    runtime->stream.buffers.push_back(std::move(snapshot));
    runtime->stats.commandsRecorded += runtime->stream.buffers.back().commands.size();
    return {true, {}};
}

GraphicsResult Graphics::Submit(GraphicsFence* fence) {
    if (fence)
        *fence = {};
    auto* runtime = detail::ActiveRuntime();
    if (!runtime)
        return {false, "graphics_not_initialized"};
    if (!runtime->frameBegun)
        return {false, "frame_not_begun"};
    if (runtime->stream.buffers.empty() && runtime->stream.compiledScenes.empty())
        return {false, "empty_frame"};
    if (!runtime->stream.buffers.empty() && !runtime->stream.compiledScenes.empty())
        return {false, "compiled_scene_batch_not_supported"};
    if (runtime->stream.compiledScenes.size() > 1)
        return {false, "compiled_scene_batch_not_supported"};
    std::string reason;
    std::uint64_t submittedScene = 1;
    rhi::CompletionToken token;
    if (!runtime->stream.compiledScenes.empty()) {
        const auto& compiled = runtime->stream.compiledScenes.front();
        if (!runtime->context->SubmitFrame(compiled.frame, compiled.renderScene, token, reason)) {
            ++runtime->stats.validationFailures;
            return {false, reason};
        }
        submittedScene = compiled.renderScene;
        runtime->sceneFrames[compiled.logicalScene].insert(compiled.renderScene);
        runtime->stats.compiledPasses += compiled.frame.passes.size();
    } else if (!runtime->context->Submit(runtime->stream, token, reason)) {
        ++runtime->stats.validationFailures;
        return {false, reason};
    }
    runtime->stream.buffers.clear();
    runtime->stream.compiledScenes.clear();
    runtime->pendingToken = token;
    runtime->lastSubmittedFence = token.value;
    runtime->pendingFences[token.value] = token;
    runtime->lastScene = submittedScene;
    if (fence)
        *fence = {token.value};
    ++runtime->stats.executions;
    ++runtime->stats.compiledFrames;
    return {true, {}};
}

GraphicsResult Graphics::ExecuteCommandBufferImmediate(CommandBuffer& buffer,
                                                       GraphicsFence* fence) {
    const auto scheduled = ExecuteCommandBuffer(buffer);
    if (!scheduled)
        return scheduled;
    return Submit(fence);
}

namespace {

GraphicsResult ExecuteCommandBufferAsyncImpl(CommandBuffer& buffer, ComputeQueueType queue,
                                             GraphicsFence* completion) {
    if (completion)
        *completion = {};
    std::string reason;
    if (!buffer.Validate(reason))
        return {false, reason};
    auto* runtime = detail::ActiveRuntime();
    if (!runtime)
        return {false, "graphics_not_initialized"};
    if (queue != ComputeQueueType::Default)
        return {false, "async_compute_queue_not_supported"};
    if (runtime->frameBegun)
        return {false, "frame_in_progress"};
    // Non-blocking submission on the default graphics queue. The caller can
    // consume completion through the host readback/pending-fence path.
    runtime->stream = {};
    runtime->frameBegun = true;
    const auto executed = Graphics::ExecuteCommandBuffer(buffer);
    if (!executed) {
        runtime->frameBegun = false;
        runtime->stream = {};
        return executed;
    }
    rhi::ComputeToken computeWait;
    for (const auto& fence : detail::CommandBufferAccess::ComputeFences(buffer)) {
        if (!fence.value || fence.value <= runtime->lastCompletedComputeFence)
            continue;
        const auto found = runtime->computeFences.find(fence.value);
        if (found == runtime->computeFences.end()) {
            runtime->frameBegun = false;
            runtime->stream = {};
            return {false, "compute_fence_not_pending"};
        }
        if (!computeWait || found->second.value > computeWait.value)
            computeWait = found->second;
    }
    runtime->context->SetComputeWait(computeWait);
    GraphicsFence fence;
    const auto submitted = Graphics::Submit(&fence);
    runtime->context->SetComputeWait({});
    if (submitted && completion)
        *completion = fence;
    runtime->frameBegun = false;
    runtime->stream = {};
    return submitted;
}

} // namespace

bool Graphics::WaitForPending(std::uint32_t timeoutMs, std::string& reason) {
    return detail::WaitForPending(timeoutMs, reason);
}

GraphicsResult Graphics::ExecuteCommandBufferAsync(CommandBuffer& buffer, ComputeQueueType queue) {
    return ExecuteCommandBufferAsyncImpl(buffer, queue, nullptr);
}

GraphicsResult Graphics::ExecuteCommandBufferAsync(CommandBuffer& buffer, ComputeQueueType queue,
                                                   GraphicsFence& completion) {
    return ExecuteCommandBufferAsyncImpl(buffer, queue, &completion);
}
ComputeProgramHandle Graphics::CreateComputeProgram(const ComputeProgramDesc& description,
                                                    std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateComputeProgram(description, reason);
}

GraphicsResult Graphics::DispatchCompute(ComputeProgramHandle program,
                                         const ComputeBufferBinding* bindings,
                                         std::uint32_t bindingCount, std::uint32_t groupsX,
                                         std::uint32_t groupsY, std::uint32_t groupsZ) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime)
        return {false, "graphics_not_initialized"};
    return runtime->context->DispatchCompute(program, bindings, bindingCount, groupsX, groupsY,
                                             groupsZ);
}

GraphicsResult Graphics::DispatchCompute(ComputeProgramHandle program,
                                         const ComputeBindings& bindings, std::uint32_t groupsX,
                                         std::uint32_t groupsY, std::uint32_t groupsZ) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime)
        return {false, "graphics_not_initialized"};
    return runtime->context->DispatchCompute(program, bindings, groupsX, groupsY, groupsZ);
}

ComputeTextureHandle Graphics::CreateComputeTexture(const ComputeTextureDesc& description,
                                                    std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateComputeTexture(description, reason);
}

AccelerationStructureHandle
Graphics::CreateBottomLevelAS(const AccelerationStructureTriangleGeometry* geometries,
                              std::size_t count, std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateBottomLevelAS(geometries, count, reason);
}

AccelerationStructureHandle
Graphics::CreateTopLevelAS(const AccelerationStructureInstance* instances, std::size_t count,
                           std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateTopLevelAS(instances, count, reason);
}

void Graphics::Destroy(AccelerationStructureHandle handle) {
    if (auto* runtime = detail::ActiveRuntime())
        runtime->context->Destroy(handle);
}

bool Graphics::ReadComputeTexture(ComputeTextureHandle texture, void* output, std::size_t rowPitch,
                                  std::size_t bytes, std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    return runtime->context->ReadComputeTexture(texture, output, rowPitch, bytes, reason);
}

GraphicsResult Graphics::DispatchComputeAsync(ComputeProgramHandle program,
                                              const ComputeBindings& bindings,
                                              std::uint32_t groupsX, std::uint32_t groupsY,
                                              std::uint32_t groupsZ, ComputeFence& fence) {
    return DispatchComputeAsync(program, bindings, groupsX, groupsY, groupsZ,
                                static_cast<const GraphicsFence*>(nullptr), fence);
}

GraphicsResult Graphics::DispatchComputeAsync(ComputeProgramHandle program,
                                              const ComputeBindings& bindings,
                                              std::uint32_t groupsX, std::uint32_t groupsY,
                                              std::uint32_t groupsZ, const GraphicsFence* waitFor,
                                              ComputeFence& fence) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime)
        return {false, "graphics_not_initialized"};
    rhi::CompletionToken waitToken;
    if (waitFor && waitFor->value) {
        if (waitFor->value <= runtime->lastCompletedFence) {
            waitToken = {};
        } else {
            const auto found = runtime->pendingFences.find(waitFor->value);
            if (found == runtime->pendingFences.end())
                return {false, "fence_not_pending"};
            waitToken = found->second;
        }
    }
    std::string reason;
    const auto token = runtime->context->DispatchComputeAsync(program, bindings, groupsX, groupsY,
                                                              groupsZ, waitToken, reason);
    if (!token)
        return {false, reason.empty() ? "async_compute_not_supported" : reason};
    fence.value = runtime->nextComputeFence++;
    runtime->computeFences.emplace(fence.value, token);
    return {true, {}};
}

bool Graphics::WriteBuffer(GraphicsBufferHandle buffer, ByteView bytes, std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    return runtime->context->WriteBuffer(buffer, bytes, reason);
}

bool Graphics::ReadBuffer(GraphicsBufferHandle buffer, void* output, std::size_t bytes,
                          std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    return runtime->context->ReadBuffer(buffer, output, bytes, reason);
}

MeshHandle Graphics::CreateMesh(const MeshDesc& description, std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateMesh(description, reason);
}

TextureHandle Graphics::CreateTexture(const TextureDesc& description, ByteView pixels,
                                      std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateTexture(description, pixels, reason);
}

RenderTextureHandle Graphics::CreateRenderTexture(const RenderTextureDesc& description,
                                                  std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateRenderTexture(description, reason);
}

MaterialHandle Graphics::CreateMaterial(const MaterialDesc& description, std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateMaterial(description, reason);
}

GraphicsBufferHandle Graphics::CreateBuffer(const BufferDesc& description, ByteView bytes,
                                            std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateBuffer(description, bytes, reason);
}

ProgramHandle Graphics::CreateProgram(const ProgramDesc& description, std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->CreateProgram(description, reason);
}

void Graphics::Destroy(MeshHandle handle) {
    if (auto* runtime = detail::ActiveRuntime())
        runtime->context->Destroy(handle);
}
void Graphics::Destroy(TextureHandle handle) {
    if (auto* runtime = detail::ActiveRuntime())
        runtime->context->Destroy(handle);
}
void Graphics::Destroy(RenderTextureHandle handle) {
    if (auto* runtime = detail::ActiveRuntime())
        runtime->context->DestroyRenderTexture(handle);
}
void Graphics::Destroy(MaterialHandle handle) {
    if (auto* runtime = detail::ActiveRuntime())
        runtime->context->Destroy(handle);
}
void Graphics::Destroy(GraphicsBufferHandle) {
}
void Graphics::Destroy(ProgramHandle handle) {
    if (auto* runtime = detail::ActiveRuntime())
        runtime->context->Destroy(handle);
}
void Graphics::Destroy(ComputeTextureHandle handle) {
    auto* runtime = detail::ActiveRuntime();
    if (runtime)
        runtime->context->Destroy(handle);
}

void Graphics::Destroy(ComputeProgramHandle handle) {
    if (auto* runtime = detail::ActiveRuntime())
        runtime->context->Destroy(handle);
}

const SystemInfoSnapshot& Graphics::Info() {
    return SystemInfo::Current();
}

GraphicsStats Graphics::Stats() {
    if (const auto* runtime = detail::ActiveRuntime())
        return runtime->stats;
    return {};
}

} // namespace mikudancestudio::graphics
