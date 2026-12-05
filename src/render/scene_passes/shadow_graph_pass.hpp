#pragma once

#include "mikudancestudio/graphics/render_graph.hpp"

namespace mikudancestudio::graphics {

// Owns the compiled SceneFrame self-shadow pass. It writes the shadow color
// and depth targets explicitly so a following MainGraphPass can consume the
// shadow map as a graph resource.
class ShadowGraphPass final : public RenderGraphPass {
public:
    ShadowGraphPass(const SceneFrame& frame, RenderGraphTextureHandle shadow,
                    RenderGraphTextureHandle depth);

    void Setup(RenderGraphPassBuilder& builder) override;
    void Execute(RenderGraphContext& context) override;

private:
    const SceneFrame& frame_;
    RenderGraphTextureHandle shadow_;
    RenderGraphTextureHandle depth_;
};

} // namespace mikudancestudio::graphics
