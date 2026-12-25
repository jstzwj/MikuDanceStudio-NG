#pragma once

#include "mikudancestudio/ray_render_passes.hpp"

#include <cstring>

namespace mikudancestudio::ray::detail {

inline graphics::RenderTextureDesc ColorDesc(std::uint32_t w, std::uint32_t h,
                                             graphics::GraphicsFormat fmt) {
    graphics::RenderTextureDesc d;
    d.width = w ? w : 1u;
    d.height = h ? h : 1u;
    d.format = fmt;
    d.access = graphics::TextureAccess::ColorAttachment | graphics::TextureAccess::Sampled |
               graphics::TextureAccess::CopySource;
    d.mips = 1;
    d.layers = 1;
    d.samples = 1;
    return d;
}

inline graphics::RenderTextureDesc DepthDesc(std::uint32_t w, std::uint32_t h) {
    graphics::RenderTextureDesc d;
    d.width = w ? w : 1u;
    d.height = h ? h : 1u;
    const auto d32 = graphics::Graphics::Info().QueryFormat(
        graphics::GraphicsFormat::Depth32FloatStencil8, graphics::FormatUsage::Render);
    d.format = d32.render ? graphics::GraphicsFormat::Depth32FloatStencil8
                          : graphics::GraphicsFormat::Depth24Stencil8;
    d.access = static_cast<std::uint32_t>(graphics::TextureAccess::DepthStencilAttachment);
    d.mips = 1;
    d.layers = 1;
    d.samples = 1;
    return d;
}

inline graphics::RenderGraphTextureHandle
EnsureColor(graphics::RenderGraphPassBuilder& builder,
            graphics::RenderGraphTextureHandle overrideOut, std::uint32_t w, std::uint32_t h,
            graphics::GraphicsFormat fmt) {
    return overrideOut ? overrideOut : builder.CreateTransientTexture(ColorDesc(w, h, fmt));
}

// Both lighting paths and the shadow atlas must assign the same tile to each
// caster. The source index stays uncompressed for the per-light IES table.
inline std::uint32_t ShadowFaceCount(const RayAnalyticLight& light) {
    return light.type == RayLightType::Spot ? 1u : 6u;
}

template <typename F> void ForEachActiveLight(const RaySceneInputs& scene, F visitor) {
    const bool extra = !scene.extraLights.empty();
    const auto count = extra ? scene.extraLights.size() : scene.config.lights.size();
    std::uint32_t tile = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& light = extra ? scene.extraLights[i] : scene.config.lights[i];
        if (!light.enabled || light.intensity <= 0.0f)
            continue;
        visitor(light, i, tile);
        if (light.castShadow)
            tile += ShadowFaceCount(light);
    }
}

// A standalone lighting pass can run without a preceding AO pass.
// Its neutral fallback still allows baked material occlusion.
inline void BindVisibility(graphics::RenderGraphContext& context, std::uint32_t slot,
                           graphics::RenderGraphTextureHandle ao,
                           graphics::ComputeTextureHandle traced, graphics::TextureHandle white) {
    auto& cmd = context.Commands();
    if (traced)
        cmd.SetTexture(slot, traced);
    else if (ao)
        cmd.SetTexture(slot, context.ResolveSampled(ao));
    else
        cmd.SetTexture(slot, white);
}

inline void SetViewportConstants(RayPassConstants& c, std::uint32_t w, std::uint32_t h) {
    const float fw = static_cast<float>(w ? w : 1u);
    const float fh = static_cast<float>(h ? h : 1u);
    c.viewportParams[0] = 1.0f / fw;
    c.viewportParams[1] = 1.0f / fh;
    c.viewportParams[2] = fw;
    c.viewportParams[3] = fh;
}

inline void SetVec4(float (&dst)[4], float x, float y, float z, float w) {
    dst[0] = x;
    dst[1] = y;
    dst[2] = z;
    dst[3] = w;
}

inline void BindSphereMap(graphics::CommandBuffer& cmd, RayPassConstants& c,
                          const RayMeshDraw& draw, graphics::TextureHandle white) {
    cmd.SetTexture(14, draw.sphereTexture ? draw.sphereTexture : white);
    if (!draw.sphereTexture)
        return;
    c.param5[3] = static_cast<float>(draw.material.sphereMode);
    // SampleSurface uses the first two rows of MatAux4 for the evaluated PMX tint.
    std::memcpy(c.matAux4.m, draw.material.sphereMultiply.data(), 4 * sizeof(float));
    std::memcpy(c.matAux4.m + 4, draw.material.sphereAdd.data(), 4 * sizeof(float));
}

inline void UploadConstants(graphics::CommandBuffer& cmd, const RayPassConstants& c) {
    cmd.SetConstantBuffer(0, graphics::ByteView{&c, sizeof(c)});
}

} // namespace mikudancestudio::ray::detail
