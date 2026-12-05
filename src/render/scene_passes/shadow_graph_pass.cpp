#include "shadow_graph_pass.hpp"

namespace mikudancestudio::graphics {

ShadowGraphPass::ShadowGraphPass(const SceneFrame& frame, RenderGraphTextureHandle shadow,
                                 RenderGraphTextureHandle depth)
    : frame_(frame), shadow_(shadow), depth_(depth) {}

void ShadowGraphPass::Setup(RenderGraphPassBuilder& builder) {
    builder.UseColorBuffer(shadow_, 0, LoadOp::Load, StoreOp::Store);
    if (depth_)
        builder.UseDepthBuffer(depth_, LoadOp::Load, StoreOp::Store);
    builder.UseSceneFramePass(frame_, 0, shadow_);
}

void ShadowGraphPass::Execute(RenderGraphContext&) {}

} // namespace mikudancestudio::graphics
