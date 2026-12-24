#include "borrowed_compute_host.hpp"
#include "mikudancestudio/graphics/command_buffer.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/rhi_vulkan.hpp"
#include "graphics_runtime.hpp"
#include "scene_frame_internal.hpp"
#include "command_buffer_internal.hpp"
#include "mikudancestudio/rhi_render_pass.hpp"
#include "mikudancestudio/rhi_surface.hpp"
#include "mikudancestudio/rhi_swapchain.hpp"

namespace mikudancestudio::graphics {
namespace {
GraphicsFormat MapFrameFormat(rhi::TextureFormat format) {
    switch (format) {
    case rhi::TextureFormat::Rgba8:
        return GraphicsFormat::Rgba8Unorm;
    case rhi::TextureFormat::Depth24Stencil8:
        return GraphicsFormat::Depth24Stencil8;
    case rhi::TextureFormat::DepthStencil:
        return GraphicsFormat::Depth32FloatStencil8;
    case rhi::TextureFormat::R32Float:
        return GraphicsFormat::R32Float;
    case rhi::TextureFormat::Rgba16Float:
        return GraphicsFormat::Rgba16Float;
    case rhi::TextureFormat::R8Unorm:
        return GraphicsFormat::R8Unorm;
    case rhi::TextureFormat::Rg8Unorm:
        return GraphicsFormat::Rg8Unorm;
    case rhi::TextureFormat::R16Float:
        return GraphicsFormat::R16Float;
    }
    return GraphicsFormat::Rgba8Unorm;
}

RenderTextureDesc MapFrameTarget(const rhi::RenderTextureDesc& source) {
    RenderTextureDesc target;
    target.width = source.width;
    target.height = source.height;
    target.format = MapFrameFormat(source.format);
    target.access = source.access;
    target.mips = source.mips;
    target.layers = source.layers;
    target.samples = source.samples;
    return target;
}
} // namespace

namespace {

GraphicsFormat MapReadbackFormat(rhi::TextureFormat format) {
    switch (format) {
    case rhi::TextureFormat::Rgba8:
        return GraphicsFormat::Rgba8Unorm;
    case rhi::TextureFormat::R8Unorm:
        return GraphicsFormat::R8Unorm;
    case rhi::TextureFormat::Rg8Unorm:
        return GraphicsFormat::Rg8Unorm;
    case rhi::TextureFormat::R16Float:
        return GraphicsFormat::R16Float;
    case rhi::TextureFormat::R32Float:
        return GraphicsFormat::R32Float;
    case rhi::TextureFormat::Rgba16Float:
        return GraphicsFormat::Rgba16Float;
    case rhi::TextureFormat::Depth24Stencil8:
        return GraphicsFormat::Depth24Stencil8;
    case rhi::TextureFormat::DepthStencil:
        return GraphicsFormat::Depth32FloatStencil8;
    }
    return GraphicsFormat::Rgba8Unorm;
}

} // namespace

struct GraphicsHost::Impl {
    GraphicsDeviceType deviceType = GraphicsDeviceType::Unknown;
    bool windowMode = false;
    std::shared_ptr<detail::GraphicsRuntime> runtime;
};

namespace detail {
struct HostAccess {
    static std::shared_ptr<GraphicsRuntime> Runtime(GraphicsHost& host) {
        return host.impl_ ? host.impl_->runtime : std::shared_ptr<GraphicsRuntime>{};
    }
    static std::unique_ptr<GraphicsHost> Borrow(rhi::Device& device, GraphicsDeviceType type) {
        auto impl = std::make_unique<GraphicsHost::Impl>();
        impl->deviceType = type;
        impl->runtime = CreateBorrowedComputeRuntime(device, type);
        return std::unique_ptr<GraphicsHost>(new GraphicsHost(std::move(impl)));
    }
};

std::shared_ptr<GraphicsRuntime> HostRuntime(GraphicsHost& host) {
    return HostAccess::Runtime(host);
}

std::unique_ptr<GraphicsHost> BorrowComputeHost(rhi::Device& device, GraphicsDeviceType type) {
    return HostAccess::Borrow(device, type);
}

rhi::Handle NativeComputeTexture(GraphicsHost& host, ComputeTextureHandle texture) {
    auto runtime = HostRuntime(host);
    return runtime->context->NativeComputeTexture(texture);
}
} // namespace detail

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

rhi::WindowSystem MapWindowSystem(GraphicsWindowSystem system) {
    switch (system) {
    case GraphicsWindowSystem::Win32:
        return rhi::WindowSystem::Win32;
    case GraphicsWindowSystem::Cocoa:
        return rhi::WindowSystem::Cocoa;
    case GraphicsWindowSystem::Xcb:
        return rhi::WindowSystem::Xcb;
    case GraphicsWindowSystem::Wayland:
        return rhi::WindowSystem::Wayland;
    case GraphicsWindowSystem::Android:
        return rhi::WindowSystem::Android;
    }
    return rhi::WindowSystem::None;
}

std::unique_ptr<GraphicsHost> GraphicsHost::CreateForWindow(const GraphicsWindowDesc& window,
                                                            GraphicsDeviceType deviceType,
                                                            std::string& reason) {
    if (!window.handle || ((window.system == GraphicsWindowSystem::Xcb ||
                            window.system == GraphicsWindowSystem::Wayland) &&
                           !window.display)) {
        reason = "window_surface_invalid";
        return nullptr;
    }
    if (!window.width || !window.height) {
        reason = "invalid_target_size";
        return nullptr;
    }
    const auto native = rhi::NativeWindow{MapWindowSystem(window.system), window.handle};
    auto lease = std::make_shared<int>(0);
    auto surface = rhi::CreateWindowSurface(
        native, window.display, lease, [] { return rhi::SurfaceHealth::Ready; }, reason);
    if (!surface)
        return nullptr;
    rhi::SwapchainDesc description;
    description.window = native;
    description.width = window.width;
    description.height = window.height;
    description.present = rhi::PresentMode::VSync;
    rhi::BackendOptions options;
    options.backend = MapBackend(deviceType);
    options.surface = surface;
    auto runtime = detail::CreateWindowRuntime(description, options, reason);
    if (!runtime)
        return nullptr;
    auto impl = std::make_unique<Impl>();
    impl->deviceType = deviceType;
    impl->windowMode = true;
    impl->runtime = std::move(runtime);
    if (!detail::ActiveRuntime())
        detail::SetCurrentRuntime(impl->runtime);
    return std::unique_ptr<GraphicsHost>(new GraphicsHost(std::move(impl)));
}

std::unique_ptr<GraphicsHost> GraphicsHost::CreateOffscreen(std::uint32_t width,
                                                            std::uint32_t height,
                                                            GraphicsDeviceType deviceType,
                                                            std::string& reason) {
    if (!width || !height) {
        reason = "invalid_target_size";
        return nullptr;
    }
    auto runtime = detail::CreateOffscreenRuntime(deviceType, width, height, reason, false);
    if (!runtime)
        return nullptr;
    auto impl = std::make_unique<Impl>();
    impl->deviceType = deviceType;
    impl->runtime = std::move(runtime);
    if (!detail::ActiveRuntime())
        detail::SetCurrentRuntime(impl->runtime);
    return std::unique_ptr<GraphicsHost>(new GraphicsHost(std::move(impl)));
}

std::unique_ptr<GraphicsHost> GraphicsHost::CreateOffscreenSoftware(std::uint32_t width,
                                                                    std::uint32_t height,
                                                                    GraphicsDeviceType deviceType,
                                                                    std::string& reason) {
    if (!width || !height) {
        reason = "invalid_target_size";
        return nullptr;
    }
    auto runtime = detail::CreateOffscreenRuntime(deviceType, width, height, reason, true);
    if (!runtime)
        return nullptr;
    auto impl = std::make_unique<Impl>();
    impl->deviceType = deviceType;
    impl->runtime = std::move(runtime);
    if (!detail::ActiveRuntime())
        detail::SetCurrentRuntime(impl->runtime);
    return std::unique_ptr<GraphicsHost>(new GraphicsHost(std::move(impl)));
}

GraphicsHost::GraphicsHost(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {
}

bool GraphicsHost::SubmitFrame(const SceneFrame& frame, GraphicsFence* fence, std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (runtime->frameBegun) {
        reason = "frame_in_progress";
        return false;
    }
    if (frame.Empty()) {
        reason = "empty_scene_frame";
        return false;
    }
    if (const auto* shadow = frame.ShadowFrame()) {
        std::string shadowReason;
        GraphicsFence shadowFence;
        if (!SubmitFrame(*shadow, &shadowFence, shadowReason)) {
            reason = "shadow_submit_failed: " + shadowReason;
            return false;
        }
        // Both frames share one SceneRenderer namespace; finish the producer
        // before queuing the consumer on that namespace.
        if (!shadowFence.Wait(10000)) {
            reason = "shadow_submit_wait_failed";
            return false;
        }
    }
    auto commands = detail::SceneFrameAccess::Commands(frame);
    if (!commands) {
        reason = "scene_frame_not_command_buffer";
        return false;
    }
    detail::RuntimeBindGuard guard(runtime);
    runtime->stream = {};
    runtime->frameBegun = true;
    const auto scheduled = Graphics::ExecuteCommandBuffer(*commands);
    if (!scheduled) {
        runtime->frameBegun = false;
        reason = scheduled.reason;
        return false;
    }
    GraphicsFence submitted;
    const auto result = Graphics::Submit(&submitted);
    if (!result) {
        runtime->frameBegun = false;
        runtime->stream = {};
        reason = "scene_command_submit_failed: " + result.reason;
        return false;
    }
    detail::SceneFrameAccess::AttachSubmittedRuntime(frame, runtime);
    runtime->frameBegun = false;
    runtime->stream = {};
    if (fence)
        *fence = submitted;
    return true;
}

bool GraphicsHost::UnloadScene(std::uint64_t scene, std::string& reason,
                               RenderTextureHandle keepTarget, RenderTextureHandle keepTarget2) {
    if (!impl_ || !impl_->runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (keepTarget || keepTarget2) {
        const auto& groups = impl_->runtime->sceneFrames;
        const auto found = groups.find(scene);
        if (found == groups.end() || found->second.size() != 1) {
            reason = "history_requires_one_render_scene";
            return false;
        }
        return impl_->runtime->context->UnloadScene(*found->second.begin(), reason,
                                                    keepTarget.value, keepTarget2.value);
    }
    return detail::UnloadSceneGroup(*impl_->runtime, scene, reason);
}

bool GraphicsHost::ReadTarget(const SceneFrame& frame, RenderTargetReadback& readback,
                              std::string& reason) {
    if (frame.Empty() || frame.SceneId() == 0) {
        reason = "empty_scene_frame";
        return false;
    }
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (!detail::WaitForPending(*runtime, 5000, reason))
        return false;
    rhi::AttachmentReadback native;
    if (!runtime->context->ReadTarget(detail::SceneFrameAccess::RenderScene(frame),
                                      frame.FinalTarget(), native, reason))
        return false;
    readback.width = native.description.width;
    readback.height = native.description.height;
    readback.format = MapReadbackFormat(native.description.format);
    readback.bytes = std::move(native.bytes);
    return true;
}

bool GraphicsHost::ReleaseFrame(const SceneFrame& frame, std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (frame.Empty() || frame.SceneId() == 0) {
        reason = "empty_scene_frame";
        return false;
    }
    if (!detail::WaitForPending(*runtime, 5000, reason))
        return false;
    const auto renderScene = detail::SceneFrameAccess::RenderScene(frame);
    if (!runtime->context->UnloadScene(renderScene, reason))
        return false;
    const auto found = runtime->sceneFrames.find(frame.SceneId());
    if (found != runtime->sceneFrames.end()) {
        found->second.erase(renderScene);
        if (found->second.empty())
            runtime->sceneFrames.erase(found);
    }
    if (runtime->lastScene == renderScene)
        runtime->lastScene = 0;
    return true;
}

std::size_t GraphicsHost::LiveFrameCount() const {
    const auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime)
        return 0;
    std::size_t count = 0;
    for (const auto& entry : runtime->sceneFrames)
        count += entry.second.size();
    return count;
}

std::size_t GraphicsHost::PendingFrameCount() const {
    const auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    return runtime ? runtime->context->PendingCount() : 0;
}

bool GraphicsHost::RegisterTarget(RenderTextureHandle target, const RenderTextureDesc& description,
                                  std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (!target) {
        reason = "invalid_render_target";
        return false;
    }
    return runtime->context->Registry().AddRenderTexture(target, description, reason, true);
}

bool GraphicsHost::RegisterFrameTargets(const SceneFrame& frame, std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    for (const auto& target : detail::SceneFrameAccess::Targets(frame)) {
        std::string ignored;
        if (!runtime->context->Registry().AddRenderTexture(RenderTextureHandle{target.id},
                                                           MapFrameTarget(target.description),
                                                           ignored, target.initialized)) {
            reason = "duplicate_frame_target";
            return false;
        }
    }
    reason.clear();
    return true;
}

void GraphicsHost::SetTargetPoolBudget(std::size_t bytes) {
    if (impl_ && impl_->runtime && impl_->runtime->context->Renderer())
        impl_->runtime->context->Renderer()->SetTargetPoolBudget(bytes);
}

void GraphicsHost::SetReplayPoolBudget(std::size_t bytes) {
    if (impl_ && impl_->runtime && impl_->runtime->context && impl_->runtime->context->Renderer())
        impl_->runtime->context->Renderer()->SetReplayPoolBudget(bytes);
}

void GraphicsHost::SetComputeProfiling(bool enabled) {
    if (impl_ && impl_->runtime)
        impl_->runtime->profileCompute = enabled;
}

GraphicsMemoryStats GraphicsHost::MemoryStats() const {
    GraphicsMemoryStats result;
    const auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime)
        return {};
    if (const auto* renderer = runtime->context->Renderer()) {
        const auto stats = renderer->Stats();
        result.targetCreations = stats.targetCreations;
        result.targetReuses = stats.targetReuses;
        result.pooledTargetBytes = stats.pooledTargetBytes;
        result.replayUploads = stats.uploads;
        result.replayReuses = stats.replayReuses;
        result.pooledReplayBytes = stats.pooledReplayBytes;
    }
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
    if (impl_->deviceType == GraphicsDeviceType::Vulkan) {
        const auto stats = rhi::QueryVulkanStats(runtime->context->Device());
        result.allocatedBytes = stats.allocatedBytes;
        result.peakAllocatedBytes = stats.peakAllocatedBytes;
    }
#endif
    return result;
}

bool GraphicsHost::ReadPresentation(RenderTargetReadback& readback, std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime || !impl_ || !impl_->windowMode) {
        reason = "window_mode_required";
        return false;
    }
    rhi::RgbaImage image;
    if (!runtime->context->ReadPresentation(image, reason))
        return false;
    readback.width = image.width;
    readback.height = image.height;
    readback.format = GraphicsFormat::Rgba8Unorm;
    readback.bytes.assign(image.pixels.begin(), image.pixels.end());
    return true;
}

bool GraphicsHost::Resize(std::uint32_t width, std::uint32_t height, std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime || !impl_ || !impl_->windowMode) {
        reason = "window_mode_required";
        return false;
    }
    return runtime->context->Resize(width, height, reason);
}

bool GraphicsHost::Present(std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime || !impl_ || !impl_->windowMode) {
        reason = "window_mode_required";
        return false;
    }
    return runtime->context->Present(reason);
}

GraphicsHost::~GraphicsHost() {
    if (impl_ && impl_->runtime) {
        detail::ClearCurrentRuntimeIfMatches(impl_->runtime.get());
        impl_->runtime.reset();
    }
}

bool GraphicsHost::BeginFrame(std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (runtime->frameBegun) {
        reason = "frame_already_begun";
        return false;
    }
    if (runtime->pendingToken) {
        reason = "frame_already_pending";
        return false;
    }
    runtime->stream = {};
    runtime->frameBegun = true;
    return true;
}

bool GraphicsHost::EndFrame(std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (!runtime->frameBegun) {
        reason = "frame_not_begun";
        return false;
    }
    if (!runtime->stream.buffers.empty()) {
        detail::RuntimeBindGuard guard(runtime);
        const auto submitted = Graphics::Submit();
        if (!submitted) {
            reason = submitted.reason;
            return false;
        }
    }
    runtime->frameBegun = false;
    runtime->stream = {};
    return true;
}

bool GraphicsHost::SubmitCommandBuffer(CommandBuffer& commands, GraphicsFence* fence,
                                       std::string& reason) {
    return SubmitCommandBuffer(commands, fence, nullptr, reason);
}

bool GraphicsHost::SubmitCommandBuffer(CommandBuffer& commands, GraphicsFence* fence,
                                       const ComputeFence* waitForCompute, std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    rhi::ComputeToken computeWait;
    const auto resolveComputeFence = [&](std::uint64_t value, std::uint64_t runtimeId) -> bool {
        if (runtimeId && runtimeId != runtime->id)
            return false;
        if (!value || value <= runtime->lastCompletedComputeFence)
            return true;
        const auto found = runtime->computeFences.find(value);
        if (found == runtime->computeFences.end())
            return false;
        if (!computeWait || found->second.value > computeWait.value)
            computeWait = found->second;
        return true;
    };
    if (waitForCompute && !resolveComputeFence(waitForCompute->value, waitForCompute->runtimeId)) {
        reason = (waitForCompute->runtimeId && waitForCompute->runtimeId != runtime->id)
                     ? "fence_runtime_mismatch"
                     : "compute_fence_not_pending";
        return false;
    }
    for (const auto& cf : detail::CommandBufferAccess::ComputeFences(commands))
        if (!resolveComputeFence(cf.value, cf.runtimeId)) {
            reason = (cf.runtimeId && cf.runtimeId != runtime->id) ? "fence_runtime_mismatch"
                                                                   : "compute_fence_not_pending";
            return false;
        }
    if (runtime->frameBegun) {
        reason = "frame_in_progress";
        return false;
    }
    detail::RuntimeBindGuard guard(runtime);
    runtime->stream = {};
    runtime->frameBegun = true;
    const auto executed = Graphics::ExecuteCommandBuffer(commands);
    if (!executed) {
        runtime->frameBegun = false;
        reason = executed.reason;
        return false;
    }
    runtime->context->SetComputeWait(computeWait);
    GraphicsFence local;
    const auto submitted = Graphics::Submit(&local);
    runtime->context->SetComputeWait({});
    if (!submitted) {
        runtime->frameBegun = false;
        runtime->stream = {};
        reason = submitted.reason.empty() ? "command_buffer_submit_failed" : submitted.reason;
        return false;
    }
    runtime->frameBegun = false;
    runtime->stream = {};
    if (fence)
        *fence = local;
    return true;
}

bool GraphicsHost::WaitForPending(std::uint32_t timeoutMs, std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    return detail::WaitForPending(*runtime, timeoutMs, reason);
}

bool GraphicsHost::ReadTarget(RenderTextureHandle target, RenderTargetReadback& readback,
                              std::string& reason) {
    auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    if (!runtime) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (!detail::WaitForPending(*runtime, 5000, reason))
        return false;
    rhi::AttachmentReadback native;
    if (!runtime->context->ReadTarget(runtime->lastScene, target, native, reason))
        return false;
    readback.width = native.description.width;
    readback.height = native.description.height;
    readback.format = MapReadbackFormat(native.description.format);
    readback.bytes = std::move(native.bytes);
    return true;
}

GraphicsDeviceType GraphicsHost::DeviceType() const {
    return impl_ ? impl_->deviceType : GraphicsDeviceType::Unknown;
}

SystemInfoSnapshot GraphicsHost::Info() const {
    const auto runtime = impl_ ? impl_->runtime : std::shared_ptr<detail::GraphicsRuntime>{};
    return (runtime && runtime->context) ? runtime->context->Info() : SystemInfoSnapshot{};
}

void GraphicsHost::MakeCurrent() {
    if (impl_ && impl_->runtime)
        detail::SetCurrentRuntime(impl_->runtime);
}

void GraphicsHost::ClearCurrent() {
    detail::ClearCurrentRuntime();
}

bool GraphicsHost::IsCurrent() const {
    return impl_ && impl_->runtime && detail::CurrentRuntimeId() == impl_->runtime->id;
}

GraphicsHost::BindScope::BindScope(GraphicsHost& host)
    : previousRuntimeId_(detail::CurrentRuntimeId()), active_(true) {
    if (host.impl_ && host.impl_->runtime)
        detail::SetCurrentRuntime(host.impl_->runtime);
}

GraphicsHost::BindScope::BindScope(BindScope&& other) noexcept
    : previousRuntimeId_(other.previousRuntimeId_), active_(other.active_) {
    other.previousRuntimeId_ = 0;
    other.active_ = false;
}

GraphicsHost::BindScope::~BindScope() {
    if (!active_)
        return;
    if (previousRuntimeId_)
        detail::SetCurrentRuntime(detail::FindRuntime(previousRuntimeId_));
    else
        detail::ClearCurrentRuntime();
}

} // namespace mikudancestudio::graphics
