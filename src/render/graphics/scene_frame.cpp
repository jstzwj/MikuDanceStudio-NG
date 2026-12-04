#include "scene_frame_internal.hpp"
#include "mikudancestudio/graphics/command_buffer.hpp"
#include "command_buffer_internal.hpp"
#include "scene_command_compiler.hpp"
#include "graphics_runtime.hpp"

namespace mikudancestudio::graphics {

struct SceneFrame::Impl {
    std::uint64_t finalTarget = 0;
    std::uint32_t passCount = 0;
    std::uint64_t scene = 1;
    std::uint64_t renderScene = 1;
    std::shared_ptr<CommandBuffer> commands;
};

SceneFrame::SceneFrame() : impl_(std::make_unique<Impl>()) {}
SceneFrame::~SceneFrame() {
    if (!impl_ || impl_->renderScene == impl_->scene || impl_->renderScene == 0)
        return;
    if (auto* runtime = detail::ActiveRuntime()) {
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

SceneFrame::SceneFrame(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

bool SceneFrame::Empty() const {
    return !impl_ || impl_->passCount == 0;
}

RenderTextureHandle SceneFrame::FinalTarget() const {
    return impl_ ? RenderTextureHandle{impl_->finalTarget} : RenderTextureHandle{};
}

std::uint64_t SceneFrame::SceneId() const {
    return impl_ ? impl_->scene : 0;
}

namespace detail {

SceneFrame SceneFrameAccess::Make(rhi::RenderFrame frame, std::uint64_t scene,
                                  std::uint64_t renderScene) {
    auto impl = std::make_unique<SceneFrame::Impl>();
    impl->finalTarget = frame.finalColor;
    impl->passCount = static_cast<std::uint32_t>(frame.passes.size());
    impl->scene = scene ? scene : 1;
    impl->renderScene = renderScene ? renderScene : impl->scene;
    detail::OptimizeRenderFrame(frame);
    detail::FrameCommandStream stream;
    detail::ResourceRegistry registry;
    std::string reason;
    if (!detail::CompileSceneCommands(frame, stream, registry, reason))
        return SceneFrame();
    impl->commands = std::make_shared<CommandBuffer>();
    CommandBufferAccess::AttachCompiledCommands(*impl->commands, std::move(stream),
                                                std::move(registry), impl->scene,
                                                impl->renderScene,
                                                RenderTextureHandle{impl->finalTarget});
    return SceneFrame(std::move(impl));
}

std::uint64_t SceneFrameAccess::RenderScene(const SceneFrame& frame) {
    return frame.impl_ ? frame.impl_->renderScene : 0;
}

std::shared_ptr<CommandBuffer> SceneFrameAccess::Commands(const SceneFrame& frame) {
    return frame.impl_ ? frame.impl_->commands : nullptr;
}

} // namespace detail
} // namespace mikudancestudio::graphics
