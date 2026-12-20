#include "graphics_runtime.hpp"
#include "system_info_internal.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_swapchain.hpp"
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace mikudancestudio::graphics::detail {
namespace {

std::atomic<std::uint64_t> g_nextRuntimeId{1};
std::mutex g_registryMutex;
std::unordered_map<std::uint64_t, std::weak_ptr<GraphicsRuntime>> g_runtimeRegistry;

thread_local std::weak_ptr<GraphicsRuntime> g_currentRuntime;

void RegisterRuntime(const std::shared_ptr<GraphicsRuntime>& runtime) {
    if (!runtime || !runtime->id)
        return;
    std::lock_guard<std::mutex> lock(g_registryMutex);
    g_runtimeRegistry[runtime->id] = runtime;
}

void UnregisterRuntime(std::uint64_t id) {
    if (!id)
        return;
    std::lock_guard<std::mutex> lock(g_registryMutex);
    g_runtimeRegistry.erase(id);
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

std::shared_ptr<GraphicsRuntime> ResolveRuntimeForFence(std::uint64_t runtimeId) {
    return runtimeId ? FindRuntime(runtimeId) : ActiveRuntimeShared();
}

} // namespace

GraphicsRuntime::GraphicsRuntime() : id(g_nextRuntimeId.fetch_add(1, std::memory_order_relaxed)) {
}

GraphicsRuntime::~GraphicsRuntime() {
    UnregisterRuntime(id);
}

std::shared_ptr<GraphicsRuntime> ActiveRuntimeShared() {
    return g_currentRuntime.lock();
}

GraphicsRuntime* ActiveRuntime() {
    return g_currentRuntime.lock().get();
}

std::shared_ptr<GraphicsRuntime> FindRuntime(std::uint64_t runtimeId) {
    if (!runtimeId)
        return {};
    std::lock_guard<std::mutex> lock(g_registryMutex);
    const auto it = g_runtimeRegistry.find(runtimeId);
    return it == g_runtimeRegistry.end() ? std::shared_ptr<GraphicsRuntime>{} : it->second.lock();
}

std::uint64_t CurrentRuntimeId() {
    if (auto rt = g_currentRuntime.lock())
        return rt->id;
    return 0;
}

void SetCurrentRuntime(const std::shared_ptr<GraphicsRuntime>& runtime) {
    g_currentRuntime = runtime;
}

void ClearCurrentRuntime() {
    g_currentRuntime.reset();
}

void ClearCurrentRuntimeIfMatches(const GraphicsRuntime* runtime) {
    if (!runtime)
        return;
    if (auto current = g_currentRuntime.lock(); current && current.get() == runtime)
        g_currentRuntime.reset();
}

RuntimeBindGuard::RuntimeBindGuard(const std::shared_ptr<GraphicsRuntime>& runtime)
    : previousId_(CurrentRuntimeId()) {
    SetCurrentRuntime(runtime);
}

RuntimeBindGuard::~RuntimeBindGuard() {
    if (previousId_)
        SetCurrentRuntime(FindRuntime(previousId_));
    else
        ClearCurrentRuntime();
}

std::shared_ptr<GraphicsRuntime> CreateOffscreenRuntime(GraphicsDeviceType deviceType,
                                                        std::uint32_t width, std::uint32_t height,
                                                        std::string& reason, bool softwareDriver) {
    auto context = GraphicsContext::CreateOffscreen(MapBackend(deviceType), width, height, reason,
                                                    softwareDriver);
    if (!context)
        return {};
    auto runtime = std::make_shared<GraphicsRuntime>();
    runtime->context = std::move(context);
    RegisterRuntime(runtime);
    return runtime;
}

std::shared_ptr<GraphicsRuntime> CreateWindowRuntime(const rhi::SwapchainDesc& description,
                                                     const rhi::BackendOptions& options,
                                                     std::string& reason) {
    auto context = GraphicsContext::CreateWindow(description, options, reason);
    if (!context)
        return {};
    auto runtime = std::make_shared<GraphicsRuntime>();
    runtime->context = std::move(context);
    RegisterRuntime(runtime);
    return runtime;
}

std::shared_ptr<GraphicsRuntime> CreateCompilerRuntime() {
    auto runtime = std::make_shared<GraphicsRuntime>();
    runtime->context = GraphicsContext::CreateCompilerOnly();
    RegisterRuntime(runtime);
    return runtime;
}

std::shared_ptr<GraphicsRuntime> CreateBorrowedComputeRuntime(rhi::Device& device,
                                                              GraphicsDeviceType type) {
    auto runtime = std::make_shared<GraphicsRuntime>();
    runtime->context = GraphicsContext::BorrowCompute(device, MapBackend(type));
    RegisterRuntime(runtime);
    return runtime;
}

bool WaitForPending(GraphicsRuntime& runtime, std::uint32_t timeoutMs, std::string& reason) {
    if (!runtime.pendingToken)
        return true;
    if (!runtime.context->WaitAndCollect(runtime.pendingToken, timeoutMs, reason))
        return false;
    runtime.lastCompletedFence = runtime.lastSubmittedFence;
    runtime.pendingFences.clear();
    runtime.pendingToken = {};
    return true;
}

bool WaitForPending(std::uint32_t timeoutMs, std::string& reason) {
    auto runtime = ActiveRuntimeShared();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    return WaitForPending(*runtime, timeoutMs, reason);
}

constexpr std::uint64_t kSyntheticCompletedFenceBit = 1ull << 62;

bool IsFenceComplete(GraphicsRuntime& runtime, std::uint64_t value) {
    if (!value)
        return false;
    if ((value & kSyntheticCompletedFenceBit) != 0)
        return true;
    const auto found = runtime.pendingFences.find(value);
    if (found != runtime.pendingFences.end())
        return runtime.context->IsComplete(found->second);
    return value <= runtime.lastCompletedFence;
}

bool IsFenceComplete(std::uint64_t value, std::uint64_t runtimeId) {
    auto runtime = ResolveRuntimeForFence(runtimeId);
    if (!runtime || !value)
        return false;
    return IsFenceComplete(*runtime, value);
}

bool WaitForFence(GraphicsRuntime& runtime, std::uint64_t value, std::uint32_t timeoutMs,
                  std::string& reason) {
    if (!value) {
        reason = "invalid_fence";
        return false;
    }
    if ((value & kSyntheticCompletedFenceBit) != 0) {
        reason.clear();
        return true;
    }
    if (value <= runtime.lastCompletedFence)
        return true;
    const auto found = runtime.pendingFences.find(value);
    if (found == runtime.pendingFences.end()) {
        reason = "fence_not_pending";
        return false;
    }
    if (!runtime.context->WaitAndCollect(found->second, timeoutMs, reason))
        return false;
    runtime.lastCompletedFence = runtime.lastSubmittedFence;
    runtime.pendingFences.clear();
    runtime.pendingToken = {};
    return true;
}

bool WaitForFence(std::uint64_t value, std::uint32_t timeoutMs, std::string& reason,
                  std::uint64_t runtimeId) {
    auto runtime = ResolveRuntimeForFence(runtimeId);
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    return WaitForFence(*runtime, value, timeoutMs, reason);
}

bool IsComputeFenceComplete(GraphicsRuntime& runtime, std::uint64_t value) {
    if (!value)
        return false;
    if (value <= runtime.lastCompletedComputeFence)
        return true;
    const auto found = runtime.computeFences.find(value);
    if (found == runtime.computeFences.end())
        return false;
    if (runtime.context->PollCompute(found->second) == rhi::CompletionState::Complete) {
        runtime.lastCompletedComputeFence = std::max(runtime.lastCompletedComputeFence, value);
        return true;
    }
    return false;
}

bool IsComputeFenceComplete(std::uint64_t value, std::uint64_t runtimeId) {
    auto runtime = ResolveRuntimeForFence(runtimeId);
    if (!runtime || !value)
        return false;
    return IsComputeFenceComplete(*runtime, value);
}

bool WaitForComputeFence(GraphicsRuntime& runtime, std::uint64_t value, std::uint32_t timeoutMs,
                         std::string& reason) {
    if (value <= runtime.lastCompletedComputeFence) {
        reason.clear();
        return true;
    }
    const auto found = runtime.computeFences.find(value);
    if (found == runtime.computeFences.end()) {
        reason = "compute_fence_not_pending";
        return false;
    }
    const auto state = runtime.context->PollCompute(found->second);
    if (state == rhi::CompletionState::Invalid || state == rhi::CompletionState::DeviceLost) {
        reason = "compute_fence_invalid";
        return false;
    }
    if (state == rhi::CompletionState::Pending &&
        !runtime.context->WaitCompute(found->second, timeoutMs)) {
        reason = "compute_fence_timeout";
        return false;
    }
    runtime.lastCompletedComputeFence = std::max(runtime.lastCompletedComputeFence, value);
    runtime.computeFences.erase(found);
    reason.clear();
    return true;
}

bool WaitForComputeFence(std::uint64_t value, std::uint32_t timeoutMs, std::string& reason,
                         std::uint64_t runtimeId) {
    auto runtime = ResolveRuntimeForFence(runtimeId);
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    return WaitForComputeFence(*runtime, value, timeoutMs, reason);
}

bool UnloadSceneGroup(GraphicsRuntime& runtime, std::uint64_t logicalScene, std::string& reason) {
    const auto found = runtime.sceneFrames.find(logicalScene);
    if (found == runtime.sceneFrames.end()) {
        reason = "scene_not_loaded";
        return false;
    }
    bool any = false;
    for (auto render : found->second) {
        std::string ignored;
        if (runtime.context->UnloadScene(render, ignored))
            any = true;
        if (runtime.lastScene == render)
            runtime.lastScene = 0;
    }
    runtime.sceneFrames.erase(found);
    if (!any) {
        reason = "scene_not_loaded";
        return false;
    }
    return true;
}

bool UnloadSceneGroup(std::uint64_t logicalScene, std::string& reason) {
    auto runtime = ActiveRuntimeShared();
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    return UnloadSceneGroup(*runtime, logicalScene, reason);
}

} // namespace mikudancestudio::graphics::detail
