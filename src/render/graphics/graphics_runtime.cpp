#include "graphics_runtime.hpp"
#include "system_info_internal.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_swapchain.hpp"
#include <memory>

namespace mikudancestudio::graphics::detail {
namespace {

std::unique_ptr<GraphicsRuntime>& RuntimeStorage() {
    static std::unique_ptr<GraphicsRuntime> runtime;
    return runtime;
}

rhi::Backend MapBackend(GraphicsDeviceType type) {
    switch (type) {
    case GraphicsDeviceType::Null:
        return rhi::Backend::Null;
    case GraphicsDeviceType::Direct3D9:
        return rhi::Backend::D3D9;
    case GraphicsDeviceType::Direct3D11:
        return rhi::Backend::D3D11;
    case GraphicsDeviceType::Direct3D12:
        return rhi::Backend::D3D12;
    case GraphicsDeviceType::Vulkan:
        return rhi::Backend::Vulkan;
    case GraphicsDeviceType::Metal:
        return rhi::Backend::Metal;
    case GraphicsDeviceType::Unknown:
        break;
    }
    return rhi::DefaultBackend();
}

} // namespace

GraphicsRuntime* ActiveRuntime() {
    return RuntimeStorage().get();
}

void SwapActiveRuntime(std::unique_ptr<GraphicsRuntime>& slot) {
    std::swap(RuntimeStorage(), slot);
    if (auto* active = RuntimeStorage().get(); active && active->context) {
        InstallSystemInfoSnapshot(active->context->Info());
    } else {
        InstallSystemInfoSnapshot(SystemInfoSnapshot{});
    }
}

bool CreateActiveRuntime(GraphicsDeviceType deviceType, std::uint32_t width, std::uint32_t height,
                         std::string& reason, bool softwareDriver) {
    if (RuntimeStorage()) {
        reason = "graphics_host_already_active";
        return false;
    }
    auto context = GraphicsContext::CreateOffscreen(MapBackend(deviceType), width, height, reason,
                                                    softwareDriver);
    if (!context)
        return false;
    auto runtime = std::make_unique<GraphicsRuntime>();
    runtime->context = std::move(context);
    InstallSystemInfoSnapshot(runtime->context->Info());
    RuntimeStorage() = std::move(runtime);
    return true;
}

bool WaitForPending(std::uint32_t timeoutMs, std::string& reason) {
    auto* runtime = ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (!runtime->pendingToken)
        return true;
    if (!runtime->context->WaitAndCollect(runtime->pendingToken, timeoutMs, reason))
        return false;
    runtime->lastCompletedFence = runtime->lastSubmittedFence;
    runtime->pendingFences.clear();
    runtime->pendingToken = {};
    return true;
}

bool IsFenceComplete(std::uint64_t value) {
    auto* runtime = ActiveRuntime();
    if (!runtime || !value)
        return false;
    const auto found = runtime->pendingFences.find(value);
    if (found != runtime->pendingFences.end())
        return runtime->context->IsComplete(found->second);
    return value <= runtime->lastCompletedFence;
}

bool WaitForFence(std::uint64_t value, std::uint32_t timeoutMs, std::string& reason) {
    auto* runtime = ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (!value) {
        reason = "invalid_fence";
        return false;
    }
    if (value <= runtime->lastCompletedFence)
        return true;
    const auto found = runtime->pendingFences.find(value);
    if (found == runtime->pendingFences.end()) {
        reason = "fence_not_pending";
        return false;
    }
    if (!runtime->context->WaitAndCollect(found->second, timeoutMs, reason))
        return false;
    runtime->lastCompletedFence = runtime->lastSubmittedFence;
    runtime->pendingFences.clear();
    runtime->pendingToken = {};
    return true;
}

bool IsComputeFenceComplete(std::uint64_t value) {
    auto* runtime = ActiveRuntime();
    if (!runtime || !value)
        return false;
    if (value <= runtime->lastCompletedComputeFence)
        return true;
    const auto found = runtime->computeFences.find(value);
    if (found == runtime->computeFences.end())
        return false;
    if (runtime->context->PollCompute(found->second) == rhi::CompletionState::Complete) {
        runtime->lastCompletedComputeFence = std::max(runtime->lastCompletedComputeFence, value);
        return true;
    }
    return false;
}

bool WaitForComputeFence(std::uint64_t value, std::uint32_t timeoutMs, std::string& reason) {
    auto* runtime = ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (value <= runtime->lastCompletedComputeFence) {
        reason.clear();
        return true;
    }
    const auto found = runtime->computeFences.find(value);
    if (found == runtime->computeFences.end()) {
        reason = "compute_fence_not_pending";
        return false;
    }
    const auto state = runtime->context->PollCompute(found->second);
    if (state == rhi::CompletionState::Invalid || state == rhi::CompletionState::DeviceLost) {
        reason = "compute_fence_invalid";
        return false;
    }
    if (state == rhi::CompletionState::Pending &&
        !runtime->context->WaitCompute(found->second, timeoutMs)) {
        reason = "compute_fence_timeout";
        return false;
    }
    runtime->lastCompletedComputeFence = std::max(runtime->lastCompletedComputeFence, value);
    runtime->computeFences.erase(found);
    reason.clear();
    return true;
}

bool UnloadSceneGroup(std::uint64_t logicalScene, std::string& reason) {
    auto* runtime = ActiveRuntime();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    const auto found = runtime->sceneFrames.find(logicalScene);
    if (found == runtime->sceneFrames.end()) {
        reason = "scene_not_loaded";
        return false;
    }
    bool any = false;
    for (auto render : found->second) {
        std::string ignored;
        if (runtime->context->UnloadScene(render, ignored))
            any = true;
        if (runtime->lastScene == render)
            runtime->lastScene = 0;
    }
    runtime->sceneFrames.erase(found);
    if (!any) {
        reason = "scene_not_loaded";
        return false;
    }
    return true;
}

bool CreateWindowRuntime(const rhi::SwapchainDesc& description, const rhi::BackendOptions& options,
                         std::string& reason) {
    if (RuntimeStorage()) {
        reason = "graphics_host_already_active";
        return false;
    }
    auto context = GraphicsContext::CreateWindow(description, options, reason);
    if (!context)
        return false;
    auto runtime = std::make_unique<GraphicsRuntime>();
    runtime->context = std::move(context);
    InstallSystemInfoSnapshot(runtime->context->Info());
    RuntimeStorage() = std::move(runtime);
    return true;
}

void DestroyActiveRuntime() {
    if (!RuntimeStorage())
        return;
    RuntimeStorage().reset();
    InstallSystemInfoSnapshot({});
}

} // namespace mikudancestudio::graphics::detail
