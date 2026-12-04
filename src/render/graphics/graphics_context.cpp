#include "graphics_context.hpp"
#include "system_info_internal.hpp"
#include <utility>

namespace mikudancestudio::graphics::detail {

std::unique_ptr<GraphicsContext> GraphicsContext::CreateOffscreen(rhi::Backend backend,
                                                                  std::uint32_t width,
                                                                  std::uint32_t height,
                                                                  std::string& reason) {
    reason.clear();
    rhi::BackendOptions options;
    options.backend = backend;
    auto native = rhi::CreateOffscreenBackendDevice(width, height, options);
    if (!native) {
        reason = native.reason.empty() ? "offscreen_device_unavailable" : native.reason;
        return nullptr;
    }
    auto context = std::unique_ptr<GraphicsContext>(new GraphicsContext());
    context->backendType_ = backend;
    context->backend_ = std::move(native);
    context->renderer_ = std::make_unique<rhi::SceneRenderer>(*context->backend_.device);
    context->info_ = BuildSystemInfoSnapshot(*context->backend_.device, context->backend_.adapter);
    return context;
}

std::unique_ptr<GraphicsContext> GraphicsContext::CreateWindow(
    const rhi::SwapchainDesc& description, const rhi::BackendOptions& options,
    std::string& reason) {
    reason.clear();
    auto native = rhi::CreateBackendDevice(description, options);
    if (!native) {
        reason = native.reason.empty() ? "window_device_unavailable" : native.reason;
        return nullptr;
    }
    auto context = std::unique_ptr<GraphicsContext>(new GraphicsContext());
    context->backendType_ = options.backend;
    context->windowBackend_ = std::move(native);
    context->windowDescription_ = description;
    context->windowMode_ = true;
    context->renderer_ = std::make_unique<rhi::SceneRenderer>(*context->windowBackend_.device);
    context->info_ =
        BuildSystemInfoSnapshot(*context->windowBackend_.device, context->windowBackend_.adapter);
    return context;
}

rhi::Device& GraphicsContext::Device() {
    return windowMode_ ? *windowBackend_.device : *backend_.device;
}

const rhi::Device& GraphicsContext::Device() const {
    return windowMode_ ? *windowBackend_.device : *backend_.device;
}

RenderTextureHandle GraphicsContext::CreateRenderTexture(const RenderTextureDesc& description,
                                                         std::string& reason) {
    const RenderTextureHandle handle{nextHandle_};
    if (!registry_.AddRenderTexture(handle, description, reason))
        return {};
    ++nextHandle_;
    return handle;
}

bool GraphicsContext::DestroyRenderTexture(RenderTextureHandle handle) {
    return registry_.RemoveRenderTexture(handle);
}

MeshHandle GraphicsContext::CreateMesh(const MeshDesc& description, std::string& reason) {
    const MeshHandle handle{nextHandle_};
    if (!registry_.AddMesh(handle, description, reason))
        return {};
    ++nextHandle_;
    return handle;
}

TextureHandle GraphicsContext::CreateTexture(const TextureDesc& description, ByteView pixels,
                                             std::string& reason) {
    const TextureHandle handle{nextHandle_};
    if (!registry_.AddTexture(handle, description, pixels, reason))
        return {};
    ++nextHandle_;
    return handle;
}

MaterialHandle GraphicsContext::CreateMaterial(const MaterialDesc& description,
                                               std::string& reason) {
    const MaterialHandle handle{nextHandle_};
    if (!registry_.AddMaterial(handle, description, reason))
        return {};
    ++nextHandle_;
    return handle;
}

void GraphicsContext::Destroy(MeshHandle handle) {
    registry_.RemoveMesh(handle);
}

void GraphicsContext::Destroy(TextureHandle handle) {
    registry_.RemoveTexture(handle);
}

void GraphicsContext::Destroy(MaterialHandle handle) {
    registry_.RemoveMaterial(handle);
}

GraphicsContext::~GraphicsContext() {
    if (renderer_)
        renderer_->Detach();
}

bool GraphicsContext::Submit(const FrameCommandStream& stream, rhi::CompletionToken& token,
                             std::string& reason) {
    reason.clear();
    token = {};
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    CompiledFrame compiled;
    if (!CompileFrame(stream, registry_, compiled, reason))
        return false;
    return SubmitFrame(compiled.frame, 1, token, reason);
}

bool GraphicsContext::SubmitFrame(const rhi::RenderFrame& frame, std::uint64_t scene,
                                  rhi::CompletionToken& token, std::string& reason) {
    reason.clear();
    token = {};
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    for (const auto& pending : pending_)
        if (pending.scene == scene) {
            reason = "scene_frame_already_pending";
            return false;
        }
    auto prepared = std::make_unique<rhi::PreparedModelFrame>();
    const auto output =
        windowMode_ ? rhi::FrameOutput::Presentation : rhi::FrameOutput::Offscreen;
    const auto preparedResult = renderer_->Prepare(scene, frame, *prepared, output);
    if (!preparedResult) {
        reason = preparedResult.reason.empty() ? "prepare_failed" : preparedResult.reason;
        return false;
    }
    const auto submitted = renderer_->Submit(*prepared, token);
    if (!submitted || !token) {
        reason = submitted.reason.empty() ? "submit_failed" : submitted.reason;
        return false;
    }
    pending_.push_back({std::move(prepared), token, scene});
    pendingToken_ = token;
    return true;
}

bool GraphicsContext::WaitAndCollect(const rhi::CompletionToken& token, std::uint32_t timeoutMs,
                                     std::string& reason) {
    reason.clear();
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (pending_.empty()) {
        if (!token)
            return true;
        if (!Device().WaitCompletion(token, timeoutMs)) {
            reason = "completion_timeout";
            return false;
        }
    } else {
        for (const auto& pending : pending_)
            if (!Device().WaitCompletion(pending.token, timeoutMs)) {
                reason = "completion_timeout";
                return false;
            }
    }
    if (!renderer_->Collect()) {
        reason = "collect_failed";
        return false;
    }
    pending_.clear();
    pendingToken_ = {};
    return true;
}

bool GraphicsContext::IsComplete(const rhi::CompletionToken& token) const {
    if (!backend_.device || !token)
        return false;
    return backend_.device->PollCompletion(token) == rhi::CompletionState::Complete;
}

bool GraphicsContext::ReadTarget(std::uint64_t scene, RenderTextureHandle target,
                                 rhi::AttachmentReadback& readback, std::string& reason) {
    reason.clear();
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (windowMode_) {
        reason = "window_surface_target_readback_unsupported";
        return false;
    }
    if (!renderer_->ReadTarget(scene, target.value, readback)) {
        reason = "read_target_failed";
        return false;
    }
    return true;
}

bool GraphicsContext::ReadPresentation(rhi::RgbaImage& image, std::string& reason) {
    reason.clear();
    if (!windowMode_ || !windowBackend_.device) {
        reason = "window_mode_required";
        return false;
    }
    if (!WaitAndCollect(pendingToken_, 5000, reason))
        return false;
    if (!rhi::ReadBackendPresentation(backendType_, *windowBackend_.device, image)) {
        reason = "presentation_readback_failed";
        return false;
    }
    return true;
}

bool GraphicsContext::Resize(std::uint32_t width, std::uint32_t height, std::string& reason) {
    reason.clear();
    if (!windowMode_ || !windowBackend_.swapchain) {
        reason = "window_mode_required";
        return false;
    }
    if (!width || !height) {
        reason = "invalid_surface_extent";
        return false;
    }
    if (!WaitAndCollect(pendingToken_, 5000, reason))
        return false;
    auto next = windowDescription_;
    next.width = width;
    next.height = height;
    if (width == windowDescription_.width && height == windowDescription_.height)
        return true;
    const auto rebuilt = windowBackend_.swapchain->Rebuild(next, rhi::RebuildReason::Resize);
    if (rebuilt != rhi::RebuildResult::Success) {
        reason = "swapchain_resize_failed";
        return false;
    }
    windowDescription_ = next;
    return true;
}

bool GraphicsContext::UnloadScene(std::uint64_t scene, std::string& reason) {
    reason.clear();
    if (!renderer_) {
        reason = "graphics_not_initialized";
        return false;
    }
    if (!WaitAndCollect(pendingToken_, 5000, reason))
        return false;
    if (!renderer_->Unload(scene)) {
        reason = "scene_not_loaded";
        return false;
    }
    return true;
}

bool GraphicsContext::Present(std::string& reason) {
    reason.clear();
    if (!windowMode_ || !windowBackend_.device) {
        reason = "window_mode_required";
        return false;
    }
    if (!WaitAndCollect(pendingToken_, 5000, reason))
        return false;
    if (!windowBackend_.device->Present()) {
        reason = "present_failed";
        return false;
    }
    return true;
}

} // namespace mikudancestudio::graphics::detail
