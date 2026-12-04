#pragma once
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"
#include <memory>

namespace mikudancestudio::graphics::detail {

class SceneFrameAccess {
public:
    static SceneFrame Make(rhi::RenderFrame frame, std::uint64_t scene = 1,
                           std::uint64_t renderScene = 0);
    static std::uint64_t RenderScene(const SceneFrame& frame);
    static std::shared_ptr<CommandBuffer> Commands(const SceneFrame& frame);
};

} // namespace mikudancestudio::graphics::detail
