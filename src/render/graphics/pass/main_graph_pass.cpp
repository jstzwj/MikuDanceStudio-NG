#include "main_graph_pass.hpp"

namespace mikudancestudio::graphics {

MainGraphPass::MainGraphPass(const SceneFrame& frame, std::size_t scenePass,
                             RenderGraphTextureHandle finalTarget, RenderGraphTextureHandle shadow)
    : frame_(frame), scenePass_(scenePass), finalTarget_(finalTarget), shadow_(shadow) {}

void MainGraphPass::Setup(RenderGraphPassBuilder& builder) {
    builder.UseColorBuffer(finalTarget_, 0, LoadOp::Load, StoreOp::Store);
    builder.ReadTexture(shadow_);
    builder.UseSceneFramePass(frame_, scenePass_, finalTarget_);
}

void MainGraphPass::Execute(RenderGraphContext&) {}

} // namespace mikudancestudio::graphics
