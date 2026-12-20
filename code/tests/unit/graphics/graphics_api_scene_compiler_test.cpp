#include "scene_command_compiler.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;
using namespace mikudancestudio::graphics::detail;

int main() {
    rhi::RenderFrame frame;
    rhi::FrameTarget target;
    target.id = 1;
    target.description.width = 8;
    target.description.height = 8;
    target.description.format = rhi::TextureFormat::Rgba8;
    target.description.access = std::uint32_t(rhi::TextureAccess::ColorAttachment) |
                                std::uint32_t(rhi::TextureAccess::Sampled) |
                                std::uint32_t(rhi::TextureAccess::CopySource);
    frame.targets.push_back(target);
    frame.finalColor = 1;

    rhi::ModelReplayResource vertices;
    vertices.key = {10, 1};
    vertices.kind = rhi::ReplayResourceKind::Vertices;
    vertices.vertexLayout = rhi::VertexLayout::PositionNormalUv;
    vertices.bytes = rhi::SnapshotBytes::CopySealed(nullptr, 0);
    frame.resources.push_back(vertices);

    rhi::FramePass pass;
    pass.name = "main";
    rhi::FrameAttachment attachment;
    attachment.target = 1;
    attachment.load = rhi::AttachmentLoad::Clear;
    attachment.store = rhi::AttachmentStore::Store;
    pass.color = attachment;
    for (std::uint32_t index = 0; index < 2; ++index) {
        rhi::ModelReplayDraw draw;
        draw.vertices = {10, 1};
        draw.drawVertexCount = 0;
        pass.draws.push_back(draw);
    }
    frame.passes.push_back(pass);

    rhi::FramePass secondPass;
    secondPass.name = "second";
    rhi::FrameAttachment secondAttachment = attachment;
    secondAttachment.load = rhi::AttachmentLoad::Load;
    secondPass.color = secondAttachment;
    rhi::ModelReplayDraw secondDraw;
    secondDraw.vertices = {10, 1};
    secondPass.draws.push_back(secondDraw);
    frame.passes.push_back(secondPass);

    rhi::FramePass dead;
    dead.name = "dead";
    frame.passes.push_back(dead);
    OptimizeRenderFrame(frame);
    if (frame.passes.size() != 1) {
        std::printf("graphics_api_scene_compiler: dead pass not removed or merge failed\n");
        return 6;
    }
    if (frame.passes[0].draws.size() != 3) {
        std::printf("graphics_api_scene_compiler: passes not merged exactly once\n");
        return 7;
    }

    FrameCommandStream commands;
    ResourceRegistry registry;
    std::string reason;
    if (!CompileSceneCommands(frame, commands, registry, reason)) {
        std::printf("graphics_api_scene_compiler: %s\n", reason.c_str());
        return 1;
    }
    const auto* first = registry.FindProgram(1);
    const auto* secondProgram = registry.FindProgram(2);
    if (!first || !secondProgram || !first->resources || !secondProgram->resources) {
        std::printf("graphics_api_scene_compiler: missing programs\n");
        return 2;
    }
    if (first->resources.get() != secondProgram->resources.get()) {
        std::printf("graphics_api_scene_compiler: resources are not shared\n");
        return 3;
    }
    if (first->resources.use_count() < 2) {
        std::printf("graphics_api_scene_compiler: resource owners not shared\n");
        return 4;
    }
    if (commands.buffers.size() != 1 || commands.declaredTargets.size() != 1) {
        std::printf("graphics_api_scene_compiler: command stream incomplete\n");
        return 5;
    }
    std::printf("graphics_api_scene_compiler passed (programs share resources)\n");
    return 0;
}
