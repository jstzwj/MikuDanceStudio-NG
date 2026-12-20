#include "scene_command_compiler.hpp"
#include "mikudancestudio/graphics/command_buffer.hpp"
#include "mikudancestudio/rhi_render_graph.hpp"
#include <algorithm>

namespace mikudancestudio::graphics::detail {
namespace {

GraphicsFormat MapFormat(rhi::TextureFormat format) {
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

LoadOp MapLoad(rhi::AttachmentLoad load) {
    return load == rhi::AttachmentLoad::Load
               ? LoadOp::Load
               : (load == rhi::AttachmentLoad::Discard ? LoadOp::Discard : LoadOp::Clear);
}

StoreOp MapStore(rhi::AttachmentStore store) {
    return store == rhi::AttachmentStore::Discard ? StoreOp::Discard : StoreOp::Store;
}

Color MapClear(const rhi::ClearColor& clear) {
    return Color{clear.red, clear.green, clear.blue, clear.alpha};
}

RenderTextureDesc MapTarget(const rhi::RenderTextureDesc& source) {
    RenderTextureDesc target;
    target.width = source.width;
    target.height = source.height;
    target.format = MapFormat(source.format);
    target.access = source.access;
    target.mips = source.mips;
    target.layers = source.layers;
    target.samples = source.samples;
    return target;
}

} // namespace

namespace {
// Structural cleanup for callers that have not built a complete frame yet
// (for example the compiler unit test). Full frames use the graph compiler,
// which also validates before and after scheduling.
void ConservativelyOptimize(rhi::RenderFrame& frame) {
    frame.passes.erase(std::remove_if(frame.passes.begin(), frame.passes.end(),
                                      [](const rhi::FramePass& pass) {
                                          return pass.draws.empty() && pass.sampled.empty() &&
                                                 pass.generateMips == 0 && !pass.color &&
                                                 pass.colors.empty() && !pass.depthStencil;
                                      }),
                       frame.passes.end());
    for (std::size_t i = 1; i < frame.passes.size();) {
        auto& before = frame.passes[i - 1];
        auto& after = frame.passes[i];
        if (before.color && after.color && before.color->target == after.color->target &&
            before.color->store == rhi::AttachmentStore::Store &&
            after.color->load == rhi::AttachmentLoad::Load && before.depthStencil == std::nullopt &&
            after.depthStencil == std::nullopt && before.sampled.empty() && after.sampled.empty() &&
            !before.generateMips && !after.generateMips &&
            after.color->load != rhi::AttachmentLoad::Clear) {
            before.draws.insert(before.draws.end(), after.draws.begin(), after.draws.end());
            frame.passes.erase(frame.passes.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}
} // namespace

void OptimizeRenderFrame(rhi::RenderFrame& frame) {
    rhi::FrameGraphStats stats;
    if (!rhi::CompileRenderGraph(frame, rhi::FrameGraphOptions{}, &stats))
        ConservativelyOptimize(frame);
}

bool CompileSceneCommands(const rhi::RenderFrame& frame, FrameCommandStream& commands,
                          ResourceRegistry& registry, std::string& reason) {
    commands.declaredTargets = frame.targets;
    commands.shadowOnly = frame.shadowOnly;
    for (const auto& target : frame.targets) {
        if (!registry.AddRenderTexture(RenderTextureHandle{target.id},
                                       MapTarget(target.description), reason, target.initialized))
            return false;
    }

    auto sharedResources =
        std::make_shared<const std::vector<rhi::ModelReplayResource>>(frame.resources);
    CommandBuffer buffer;
    const bool embedsSelfShadow =
        std::any_of(frame.passes.begin(), frame.passes.end(),
                    [](const rhi::FramePass& pass) { return pass.name == "self_shadow"; });
    std::uint32_t nextProgram = 1;
    std::uint64_t nextMaterial = 0x700000000ull;
    for (const auto& pass : frame.passes) {
        if (pass.copy) {
            reason = "scene_copy_texture_not_supported";
            return false;
        }
        RenderTargetBinding colors[4]{};
        std::uint32_t colorCount = 0;
        const auto append = [&](const rhi::FrameAttachment& attachment) {
            if (colorCount >= 4)
                return;
            auto& binding = colors[colorCount++];
            binding.texture = RenderTextureHandle{attachment.target};
            binding.load = MapLoad(attachment.load);
            binding.store = MapStore(attachment.store);
            binding.clear = MapClear(attachment.clear);
            binding.clearDepth = attachment.clearDepth;
            binding.clearStencil = attachment.clearStencil;
            binding.resolve = RenderTextureHandle{attachment.resolve};
        };
        if (!pass.colors.empty()) {
            for (const auto& attachment : pass.colors)
                append(attachment);
        } else if (pass.color) {
            append(*pass.color);
        }
        RenderTargetBinding depth{};
        RenderTargetBinding* depthPtr = nullptr;
        if (pass.depthStencil) {
            depth.texture = RenderTextureHandle{pass.depthStencil->target};
            depth.load = MapLoad(pass.depthStencil->load);
            depth.store = MapStore(pass.depthStencil->store);
            depth.clear = MapClear(pass.depthStencil->clear);
            depth.clearDepth = pass.depthStencil->clearDepth;
            depth.clearStencil = pass.depthStencil->clearStencil;
            depth.resolve = RenderTextureHandle{pass.depthStencil->resolve};
            depthPtr = &depth;
        }
        if (colorCount || depthPtr)
            buffer.SetRenderTargets(colors, colorCount, depthPtr);
        for (const auto sampled : pass.sampled) {
            if (!sampled)
                continue;
            if (embedsSelfShadow)
                CommandBufferAccess::DeclareSampledTarget(buffer, RenderTextureHandle{sampled});
            else
                buffer.SetTexture(0, RenderTextureHandle{sampled});
        }

        for (const auto& source : pass.draws) {
            const std::uint32_t program = nextProgram++;
            if (!registry.AddProgram(program, source, sharedResources)) {
                reason = "scene_program_duplicate";
                return false;
            }
            MaterialDesc material;
            material.kind = MaterialKind::Program;
            material.program = program;
            const MaterialHandle handle{nextMaterial++};
            if (!registry.AddMaterial(handle, material, reason))
                return false;
            buffer.SetPipeline(handle);
            buffer.DrawMesh(MeshHandle{source.vertices.id}, Matrix4x4{}, handle);
        }
        if (pass.generateMips)
            buffer.GenerateMips(RenderTextureHandle{pass.generateMips});
    }

    auto snapshot = CommandBufferAccess::Capture(buffer);
    commands.buffers.push_back(std::move(snapshot));
    reason.clear();
    return true;
}

} // namespace mikudancestudio::graphics::detail
