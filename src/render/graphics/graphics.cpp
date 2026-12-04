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

GraphicsResult Graphics::ExecuteCommandBuffer(CommandBuffer& buffer) {
    std::string reason;
    if (!buffer.Validate(reason))
        return {false, reason};
    auto* runtime = detail::ActiveRuntime();
    if (!runtime)
        return {false, "graphics_not_initialized"};
    if (!runtime->frameBegun)
        return {false, "frame_not_begun"};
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
    if (runtime->stream.buffers.empty())
        return {false, "empty_frame"};
    std::string reason;
    rhi::CompletionToken token;
    if (!runtime->context->Submit(runtime->stream, token, reason)) {
        ++runtime->stats.validationFailures;
        return {false, reason};
    }
    runtime->stream.buffers.clear();
    runtime->pendingToken = token;
    runtime->lastSubmittedFence = token.value;
    runtime->pendingFences[token.value] = token;
    runtime->lastScene = 1;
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

GraphicsResult Graphics::ExecuteCommandBufferAsync(CommandBuffer& buffer, ComputeQueueType) {
    std::string reason;
    if (!buffer.Validate(reason))
        return {false, reason};
    return {false, "not_implemented"};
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

GraphicsBufferHandle Graphics::CreateBuffer(const BufferDesc&, ByteView, std::string& reason) {
    reason = "graphics_not_initialized";
    return {};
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
void Graphics::Destroy(GraphicsBufferHandle) {}

const SystemInfoSnapshot& Graphics::Info() {
    return SystemInfo::Current();
}

GraphicsStats Graphics::Stats() {
    if (const auto* runtime = detail::ActiveRuntime())
        return runtime->stats;
    return {};
}

} // namespace mikudancestudio::graphics
