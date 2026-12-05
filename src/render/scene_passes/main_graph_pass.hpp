#pragma once

#include "mikudancestudio/graphics/render_graph.hpp"

namespace mikudancestudio::graphics {

// Replays one post-shadow scene-pass group. Each instance reads the shared
// shadow map and writes the frame final color.
class MainGraphPass final : public RenderGraphPass {
public:
    MainGraphPass(const SceneFrame& frame, std::size_t scenePass,
                  RenderGraphTextureHandle finalTarget, RenderGraphTextureHandle shadow);

    void Setup(RenderGraphPassBuilder& builder) override;
    void Execute(RenderGraphContext& context) override;

private:
    const SceneFrame& frame_;
    std::size_t scenePass_;
    RenderGraphTextureHandle finalTarget_;
    RenderGraphTextureHandle shadow_;
};

} // namespace mikudancestudio::graphics
