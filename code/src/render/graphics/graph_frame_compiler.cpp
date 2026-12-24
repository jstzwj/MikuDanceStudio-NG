#include "mikudancestudio/graphics_frame_compiler.hpp"
#include "frame_compiler.hpp"
#include "graphics_runtime.hpp"

#include <unordered_map>

namespace mikudancestudio::graphics {

std::shared_ptr<const rhi::SharedRgbaBuffer>
ShareFrameTarget(RenderTextureHandle target, unsigned width, unsigned height,
                 const std::array<std::uint8_t, 16>& destinationDevice) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime || !runtime->context || !runtime->context->Renderer() || !runtime->lastScene)
        return {};
    auto& context = *runtime->context;
    auto& device = context.Device();
    if (device.SharedRgbaDeviceId() != destinationDevice)
        return {};
    const auto source = context.NativeRenderTexture(runtime->lastScene, target);
    return source ? device.ShareRgba(source, width, height, context.Pending()) : nullptr;
}

MeshHandle ImportFrameMesh(const rhi::ModelReplayDraw& draw,
                           std::shared_ptr<const rhi::ModelReplayResource> vertices,
                           std::shared_ptr<const rhi::ModelReplayResource> indices,
                           std::string& reason) {
    auto* runtime = detail::ActiveRuntime();
    if (!runtime || !runtime->context) {
        reason = "graphics_not_initialized";
        return {};
    }
    return runtime->context->ImportExternalMesh(draw, std::move(vertices), std::move(indices),
                                                reason);
}

struct OfflineRenderGraphCompiler::Impl {
    std::shared_ptr<detail::GraphicsRuntime> runtime;
    rhi::FrameGraphScheduleCache cache;
    std::uint64_t previousRuntimeId = 0;
    std::uint32_t activeDepth = 0;
};

OfflineRenderGraphCompiler::OfflineRenderGraphCompiler() : impl_(std::make_unique<Impl>()) {
    impl_->runtime = detail::CreateCompilerRuntime();
}

OfflineRenderGraphCompiler::~OfflineRenderGraphCompiler() {
    if (impl_ && impl_->runtime) {
        detail::ClearCurrentRuntimeIfMatches(impl_->runtime.get());
        impl_->runtime.reset();
    }
}

OfflineRenderGraphCompiler::Scope::Scope(OfflineRenderGraphCompiler& owner) : owner_(&owner) {
    if (owner_ && owner_->impl_ && owner_->impl_->runtime) {
        if (owner_->impl_->activeDepth == 0)
            owner_->impl_->previousRuntimeId = detail::CurrentRuntimeId();
        ++owner_->impl_->activeDepth;
        detail::SetCurrentRuntime(owner_->impl_->runtime);
    }
}

OfflineRenderGraphCompiler::Scope::~Scope() {
    if (owner_ && owner_->impl_ && owner_->impl_->activeDepth > 0) {
        --owner_->impl_->activeDepth;
        if (owner_->impl_->activeDepth == 0) {
            if (owner_->impl_->previousRuntimeId)
                detail::SetCurrentRuntime(detail::FindRuntime(owner_->impl_->previousRuntimeId));
            else
                detail::ClearCurrentRuntime();
            owner_->impl_->previousRuntimeId = 0;
        }
    }
}

MeshHandle OfflineRenderGraphCompiler::ImportExternalMesh(
    const rhi::ModelReplayDraw& draw, std::shared_ptr<const rhi::ModelReplayResource> vertices,
    std::shared_ptr<const rhi::ModelReplayResource> indices, std::string& reason) {
    if (!impl_ || !impl_->runtime || !impl_->runtime->context) {
        reason = "offline_compiler_not_active";
        return {};
    }
    return impl_->runtime->context->ImportExternalMesh(draw, std::move(vertices),
                                                       std::move(indices), reason);
}

TextureHandle OfflineRenderGraphCompiler::ImportExternalTexture(
    std::shared_ptr<const rhi::ModelReplayResource> texture, std::string& reason) {
    if (!impl_ || !impl_->runtime || !impl_->runtime->context) {
        reason = "offline_compiler_not_active";
        return {};
    }
    return impl_->runtime->context->ImportExternalTexture(std::move(texture), reason);
}

namespace {

void RemapTargetIds(rhi::RenderFrame& frame,
                    const std::unordered_map<std::uint64_t, std::uint64_t>& remap) {
    auto mapId = [&](std::uint64_t id) -> std::uint64_t {
        const auto it = remap.find(id);
        return it == remap.end() ? id : it->second;
    };
    frame.finalColor = mapId(frame.finalColor);
    for (auto& target : frame.targets)
        target.id = mapId(target.id);
    for (auto& pass : frame.passes) {
        const auto remapAttachment = [&](rhi::FrameAttachment& a) {
            a.target = mapId(a.target);
            a.resolve = mapId(a.resolve);
        };
        if (pass.color)
            remapAttachment(*pass.color);
        for (auto& c : pass.colors)
            remapAttachment(c);
        if (pass.depthStencil)
            remapAttachment(*pass.depthStencil);
        for (auto& s : pass.sampled)
            s = mapId(s);
        if (pass.copy)
            pass.copy->destination = mapId(pass.copy->destination);
        if (pass.generateMips)
            pass.generateMips = mapId(pass.generateMips);
        for (auto& d : pass.draws) {
            if (d.shadowTarget)
                d.shadowTarget = mapId(d.shadowTarget);
            for (auto& ref : d.targetTextures)
                if (ref.target)
                    ref.target = mapId(ref.target);
            if (d.shader) {
                for (auto& tb : d.shader->textures)
                    if (tb.target.target)
                        tb.target.target = mapId(tb.target.target);
            }
        }
    }
}

} // namespace

bool OfflineRenderGraphCompiler::CompileToRenderFrame(
    RenderGraph& graph, RenderTextureHandle mainDepthHandle, std::uint64_t finalTargetId,
    std::uint64_t depthTargetId, rhi::RenderFrame& outFrame, std::string& reason) {
    if (!impl_ || !impl_->runtime || !impl_->runtime->context) {
        reason = "offline_compiler_not_active";
        return false;
    }
    detail::RuntimeBindGuard guard(impl_->runtime);
    CommandBuffer commands;
    RenderTextureHandle finalHandle{};
    detail::OfflineGraphOutput output{impl_->cache};
    if (!graph.CompileImpl(commands, finalHandle, reason, &output))
        return false;
    if (output.frame.passes.empty()) {
        reason = "offline_graph_requires_graphics_passes";
        return false;
    }
    std::unordered_map<std::uint64_t, std::uint64_t> remap;
    if (finalTargetId && finalHandle.value && finalHandle.value != finalTargetId)
        remap[finalHandle.value] = finalTargetId;
    if (depthTargetId && mainDepthHandle.value && mainDepthHandle.value != depthTargetId)
        remap[mainDepthHandle.value] = depthTargetId;
    if (!remap.empty())
        RemapTargetIds(output.frame, remap);
    if (finalTargetId)
        output.frame.finalColor = finalTargetId;

    const auto check = rhi::ValidateRenderFrame(output.frame);
    if (!check) {
        reason = "compiled_graph_frame_invalid: " + check.reason;
        return false;
    }
    outFrame = std::move(output.frame);
    reason.clear();
    return true;
}

} // namespace mikudancestudio::graphics
