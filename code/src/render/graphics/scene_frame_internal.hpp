#pragma once
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"
#include <memory>
#include <vector>

namespace mikudancestudio::graphics::detail {
class ResourceRegistry;
struct GraphicsRuntime;

class SceneFrameAccess {
public:
    static SceneFrame Make(rhi::RenderFrame frame, std::uint64_t scene = 1,
                           std::uint64_t renderScene = 0);
    static void AttachSubmittedRuntime(const SceneFrame& frame,
                                       const std::shared_ptr<GraphicsRuntime>& runtime);
    static std::uint64_t RenderScene(const SceneFrame& frame);
    static std::shared_ptr<CommandBuffer> Commands(const SceneFrame& frame);
    static const std::vector<rhi::FrameTarget>& Targets(const SceneFrame& frame);
    static const ResourceRegistry* Registry(const SceneFrame& frame);
    static std::size_t ScenePassCount(const SceneFrame& frame);
    static std::string ScenePassName(const SceneFrame& frame, std::size_t index);
    static const CommandBuffer* ScenePassCommands(const SceneFrame& frame, std::size_t index);
};

} // namespace mikudancestudio::graphics::detail
