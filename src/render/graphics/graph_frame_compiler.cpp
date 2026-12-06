#include "mikudancestudio/graphics_frame_compiler.hpp"
#include "command_buffer_internal.hpp"
#include "frame_compiler.hpp"
#include "graphics_runtime.hpp"

#include <algorithm>
#include <unordered_map>

namespace mikudancestudio::graphics {

struct OfflineRenderGraphCompiler::Impl {
    std::shared_ptr<detail::GraphicsRuntime> runtime;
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
        if (pass.color)
            pass.color->target = mapId(pass.color->target);
        for (auto& c : pass.colors)
            c.target = mapId(c.target);
        if (pass.depthStencil)
            pass.depthStencil->target = mapId(pass.depthStencil->target);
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

bool OfflineRenderGraphCompiler::CompileToRenderFrame(RenderGraph& graph,
                                                      RenderTextureHandle mainDepthHandle,
                                                      std::uint64_t finalTargetId,
                                                      std::uint64_t depthTargetId,
                                                      rhi::RenderFrame& outFrame,
                                                      std::string& reason) {
    if (!impl_ || !impl_->runtime || !impl_->runtime->context) {
        reason = "offline_compiler_not_active";
        return false;
    }
    detail::RuntimeBindGuard guard(impl_->runtime);
    auto* rt = impl_->runtime.get();
    CommandBuffer commands;
    RenderTextureHandle finalHandle{};
    if (!graph.Compile(commands, finalHandle, reason))
        return false;

    const auto* compiledCommands = detail::CommandBufferAccess::CompiledCommands(commands);
    const auto* compiledRegistry = detail::CommandBufferAccess::CompiledRegistry(commands);
    detail::FrameCommandStream stream;
    const detail::FrameCommandStream* streamPtr = compiledCommands;
    const detail::ResourceRegistry* regPtr = compiledRegistry;
    if (!streamPtr) {
        stream.buffers.push_back(detail::CommandBufferAccess::Capture(commands));
        streamPtr = &stream;
        regPtr = &rt->context->Registry();
    }

    detail::CompiledFrame compiled;
    if (!detail::CompileFrame(*streamPtr, *regPtr, compiled, reason))
        return false;

    std::unordered_map<std::uint64_t, std::uint64_t> remap;
    if (finalTargetId && finalHandle.value && finalHandle.value != finalTargetId)
        remap[finalHandle.value] = finalTargetId;
    if (depthTargetId && mainDepthHandle.value && mainDepthHandle.value != depthTargetId)
        remap[mainDepthHandle.value] = depthTargetId;
    if (!remap.empty())
        RemapTargetIds(compiled.frame, remap);
    if (finalTargetId)
        compiled.frame.finalColor = finalTargetId;

    const auto check = rhi::ValidateRenderFrame(compiled.frame);
    if (!check) {
        reason = "compiled_graph_frame_invalid: " + check.reason;
        return false;
    }
    outFrame = std::move(compiled.frame);
    reason.clear();
    return true;
}

} // namespace mikudancestudio::graphics
