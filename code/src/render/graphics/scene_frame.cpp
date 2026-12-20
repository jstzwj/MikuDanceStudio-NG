#include "scene_frame_internal.hpp"
#include <algorithm>
#include "mikudancestudio/graphics/command_buffer.hpp"
#include "command_buffer_internal.hpp"
#include "scene_command_compiler.hpp"
#include "resource_registry.hpp"
#include "graphics_runtime.hpp"

namespace mikudancestudio::graphics {

struct SceneFrame::Impl {
    std::uint64_t finalTarget = 0;
    std::uint32_t passCount = 0;
    std::uint64_t scene = 1;
    std::uint64_t renderScene = 1;
    struct ScenePass {
        std::string name;
        std::shared_ptr<CommandBuffer> commands;
    };
    std::unique_ptr<SceneFrame> shadowFrame;
    std::vector<rhi::FrameTarget> targets;
    std::vector<ScenePass> scenePasses;
    std::shared_ptr<CommandBuffer> commands;
    std::weak_ptr<detail::GraphicsRuntime> submittedRuntime;
};

SceneFrame::SceneFrame() : impl_(std::make_unique<Impl>()) {
}
SceneFrame::~SceneFrame() {
    if (!impl_ || impl_->renderScene == impl_->scene || impl_->renderScene == 0)
        return;
    auto runtime = impl_->submittedRuntime.lock();
    if (!runtime)
        runtime = detail::ActiveRuntimeShared();
    if (runtime && runtime->context) {
        std::string ignored;
        runtime->context->UnloadScene(impl_->renderScene, ignored);
        const auto found = runtime->sceneFrames.find(impl_->scene);
        if (found != runtime->sceneFrames.end()) {
            found->second.erase(impl_->renderScene);
            if (found->second.empty())
                runtime->sceneFrames.erase(found);
        }
        if (runtime->lastScene == impl_->renderScene)
            runtime->lastScene = 0;
    }
}
SceneFrame::SceneFrame(SceneFrame&&) noexcept = default;
SceneFrame& SceneFrame::operator=(SceneFrame&&) noexcept = default;

SceneFrame::SceneFrame(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {
}

bool SceneFrame::Empty() const {
    return !impl_ || impl_->passCount == 0;
}

RenderTextureHandle SceneFrame::FinalTarget() const {
    return impl_ ? RenderTextureHandle{impl_->finalTarget} : RenderTextureHandle{};
}

std::uint64_t SceneFrame::RenderSceneId() const {
    return impl_ ? impl_->renderScene : 0;
}

std::uint64_t SceneFrame::SceneId() const {
    return impl_ ? impl_->scene : 0;
}

const SceneFrame* SceneFrame::ShadowFrame() const {
    return impl_ ? impl_->shadowFrame.get() : nullptr;
}

void SceneFrame::AttachShadowFrame(SceneFrame shadowFrame) {
    if (impl_)
        impl_->shadowFrame = std::make_unique<SceneFrame>(std::move(shadowFrame));
}

namespace detail {

SceneFrame SceneFrameAccess::Make(rhi::RenderFrame frame, std::uint64_t scene,
                                  std::uint64_t renderScene) {
    auto impl = std::make_unique<SceneFrame::Impl>();
    impl->finalTarget = frame.finalColor;
    impl->passCount = static_cast<std::uint32_t>(frame.passes.size());
    impl->scene = scene ? scene : 1;
    impl->renderScene = renderScene ? renderScene : impl->scene;
    const auto declaredTargets = frame.targets;
    detail::OptimizeRenderFrame(frame);
    // Commands may still sample frame-entry targets (external ShadowGraph
    // outputs) that the optimizer does not need to keep as writes. Restore any
    // such target so the replay frame can validate and resolve it.
    for (const auto& target : declaredTargets)
        if (std::none_of(frame.targets.begin(), frame.targets.end(),
                         [&](const rhi::FrameTarget& current) { return current.id == target.id; }))
            frame.targets.push_back(target);
    std::string reason;
    detail::FrameCommandStream stream;
    detail::ResourceRegistry registry;
    if (!detail::CompileSceneCommands(frame, stream, registry, reason))
        return SceneFrame();
    impl->targets = declaredTargets;
    impl->commands = std::make_shared<CommandBuffer>();
    CommandBufferAccess::AttachCompiledCommands(*impl->commands, std::move(stream),
                                                std::move(registry), impl->scene, impl->renderScene,
                                                RenderTextureHandle{impl->finalTarget});
    // Split the compiled scene stream at target-boundary commands. Each group
    // starts with SetTargets, so per-pass replay preserves depth attachments.
    const auto* full = CommandBufferAccess::CompiledCommands(*impl->commands);
    const auto* fullRegistry = CommandBufferAccess::CompiledRegistry(*impl->commands);
    if (full && fullRegistry && !full->buffers.empty()) {
        std::size_t group = 0;
        detail::CommandBufferSnapshot current;
        const auto flush = [&]() {
            if (current.commands.empty())
                return;
            detail::FrameCommandStream groupStream;
            groupStream.buffers.push_back(std::move(current));
            groupStream.declaredTargets = full->declaredTargets;
            auto commands = std::make_shared<CommandBuffer>();
            CommandBufferAccess::AttachCompiledCommands(
                *commands, std::move(groupStream), *fullRegistry, impl->scene, impl->renderScene,
                RenderTextureHandle{impl->finalTarget});
            impl->scenePasses.push_back(
                {"scene_pass_" + std::to_string(group++), std::move(commands)});
            current = {};
        };
        for (const auto& command : full->buffers.front().commands) {
            if (command.op == detail::RecordedOp::SetTargets)
                flush();
            current.commands.push_back(command);
        }
        flush();
    }
    return SceneFrame(std::move(impl));
}

void SceneFrameAccess::AttachSubmittedRuntime(const SceneFrame& frame,
                                              const std::shared_ptr<GraphicsRuntime>& runtime) {
    if (frame.impl_)
        frame.impl_->submittedRuntime = runtime;
}

std::uint64_t SceneFrameAccess::RenderScene(const SceneFrame& frame) {
    return frame.impl_ ? frame.impl_->renderScene : 0;
}

std::shared_ptr<CommandBuffer> SceneFrameAccess::Commands(const SceneFrame& frame) {
    return frame.impl_ ? frame.impl_->commands : nullptr;
}

const std::vector<rhi::FrameTarget>& SceneFrameAccess::Targets(const SceneFrame& frame) {
    static const std::vector<rhi::FrameTarget> empty;
    return frame.impl_ ? frame.impl_->targets : empty;
}

const ResourceRegistry* SceneFrameAccess::Registry(const SceneFrame& frame) {
    return frame.impl_ && frame.impl_->commands
               ? CommandBufferAccess::CompiledRegistry(*frame.impl_->commands)
               : nullptr;
}

std::size_t SceneFrameAccess::ScenePassCount(const SceneFrame& frame) {
    return frame.impl_ ? frame.impl_->scenePasses.size() : 0;
}

std::string SceneFrameAccess::ScenePassName(const SceneFrame& frame, std::size_t index) {
    if (!frame.impl_ || index >= frame.impl_->scenePasses.size())
        return {};
    return frame.impl_->scenePasses[index].name;
}

const CommandBuffer* SceneFrameAccess::ScenePassCommands(const SceneFrame& frame,
                                                         std::size_t index) {
    if (!frame.impl_ || index >= frame.impl_->scenePasses.size())
        return nullptr;
    return frame.impl_->scenePasses[index].commands.get();
}

} // namespace detail
} // namespace mikudancestudio::graphics
