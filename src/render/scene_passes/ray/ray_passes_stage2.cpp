#include "mikudancestudio/ray_render_passes.hpp"
#include "ray_pass_internal.hpp"

#include <algorithm>

namespace mikudancestudio::ray {

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray::detail;

// ============================================================================
// Pass 9: RaySunShadowPass (Generate + Bilateral Blur X/Y -> ShadowMap R8Unorm)
// ============================================================================

RaySunShadowPass::RaySunShadowPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                   RayGraphHandles& handles, SubStage stage,
                                   RenderGraphTextureHandle inputTex,
                                   RenderGraphTextureHandle outputTarget)
    : lib_(lib),
      scene_(scene),
      handles_(handles),
      stage_(stage),
      inputTex_(inputTex),
      outputTarget_(outputTarget) {}

void RaySunShadowPass::Setup(RenderGraphPassBuilder& builder) {
    if (stage_ == SubStage::Generate) {
        builder.SetName("RaySunShadowGenPass");
        for (int c = 0; c < 4; ++c)
            builder.ReadTexture(handles_.pssm[c]);
        builder.ReadTexture(handles_.gbufferOpaque[1]);
        builder.ReadTexture(handles_.gbufferOpaque[3]);
        handles_.shadowMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                         GraphicsFormat::R8Unorm);
        builder.UseColorBuffer(handles_.shadowMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{1, 1, 1, 1});
    } else if (stage_ == SubStage::BlurX) {
        builder.SetName("RaySunShadowBlurXPass");
        builder.ReadTexture(inputTex_);
        builder.ReadTexture(handles_.gbufferOpaque[3]);
        builder.ReadTexture(handles_.gbufferOpaque[1]);
        handles_.shadowMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                         GraphicsFormat::R8Unorm);
        builder.UseColorBuffer(handles_.shadowMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{1, 1, 1, 1});
    } else {
        builder.SetName("RaySunShadowBlurYPass");
        builder.ReadTexture(inputTex_);
        builder.ReadTexture(handles_.gbufferOpaque[3]);
        builder.ReadTexture(handles_.gbufferOpaque[1]);
        handles_.shadowMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                         GraphicsFormat::R8Unorm);
        builder.UseColorBuffer(handles_.shadowMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{1, 1, 1, 1});
    }
}

void RaySunShadowPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);

    if (stage_ == SubStage::Generate) {
        Matrix4x4 lightView{};
        std::array<Matrix4x4, 4> cascProj{};
        std::array<Matrix4x4, 4> cascVP{};
        RayComputeSunCascades(scene_, lightView, cascProj, cascVP);

        const auto sunDirW = RayNormalize3(scene_.config.sunDirection);
        const auto sunDirV = RayNormalize3(RayTransformDir(sunDirW, scene_.camera.view));

        c.matAux0 = scene_.camera.viewInverse;
        c.matAux1 = cascVP[0];
        c.matAux2 = cascVP[1];
        c.matAux3 = cascVP[2];
        c.matAux4 = cascVP[3];
        SetVec4(c.param0, scene_.config.cascadeSplits[0], scene_.config.cascadeSplits[1],
                scene_.config.cascadeSplits[2], scene_.config.cascadeSplits[3]);
        SetVec4(c.param1, 1.0f / static_cast<float>(scene_.config.shadowMapSize),
                scene_.config.shadowBiasMin, scene_.config.shadowBiasMax,
                scene_.config.contactShadowStrength);
        SetVec4(c.param2, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY, 0.0f, 0.0f);
        SetVec4(c.param3, sunDirV[0], sunDirV[1], sunDirV[2], 0.0f);
        UploadConstants(cmd, c);

        cmd.SetTexture(0, context.ResolveSampled(handles_.pssm[0]));
        cmd.SetTexture(1, context.ResolveSampled(handles_.pssm[1]));
        cmd.SetTexture(2, context.ResolveSampled(handles_.pssm[2]));
        cmd.SetTexture(3, context.ResolveSampled(handles_.pssm[3]));
        cmd.SetTexture(4, context.ResolveSampled(handles_.gbufferOpaque[1]));
        cmd.SetTexture(5, context.ResolveSampled(handles_.gbufferOpaque[3]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SunShadowGenMat());
    } else {
        const float dx = (stage_ == SubStage::BlurX) ? (1.0f / static_cast<float>(scene_.width)) : 0.0f;
        const float dy = (stage_ == SubStage::BlurY) ? (1.0f / static_cast<float>(scene_.height)) : 0.0f;
        SetVec4(c.param0, dx, dy, scene_.config.shadowBlurDepthScale, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputTex_));
        cmd.SetTexture(1, context.ResolveSampled(handles_.gbufferOpaque[3]));
        cmd.SetTexture(2, context.ResolveSampled(handles_.gbufferOpaque[1]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.ShadowBlurMat());
    }
}

void AddRaySunShadowPasses(RenderGraph& graph, const RayProgramLibrary& lib,
                           const RaySceneInputs& scene, RayGraphHandles& handles,
                           RenderGraphTextureHandle outputShadowMap) {
    graph.AddPass<RaySunShadowPass>("RaySunShadowGenPass", lib, scene, handles,
                                    RaySunShadowPass::SubStage::Generate);
    const auto rawShadow = handles.shadowMap;
    graph.AddPass<RaySunShadowPass>("RaySunShadowBlurXPass", lib, scene, handles,
                                    RaySunShadowPass::SubStage::BlurX, rawShadow);
    const auto blurX = handles.shadowMap;
    graph.AddPass<RaySunShadowPass>("RaySunShadowBlurYPass", lib, scene, handles,
                                    RaySunShadowPass::SubStage::BlurY, blurX, outputShadowMap);
}

// ============================================================================
// Pass 10: RaySSDOPass (Horizon Occlusion + Bilateral Blur X/Y -> SSDOMap RGBA8)
// ============================================================================

RaySSDOPass::RaySSDOPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                         RayGraphHandles& handles, SubStage stage,
                         RenderGraphTextureHandle inputTex, RenderGraphTextureHandle outputTarget)
    : lib_(lib),
      scene_(scene),
      handles_(handles),
      stage_(stage),
      inputTex_(inputTex),
      outputTarget_(outputTarget) {}

void RaySSDOPass::Setup(RenderGraphPassBuilder& builder) {
    if (stage_ == SubStage::Compute) {
        builder.SetName("RaySSDOComputePass");
        builder.ReadTexture(handles_.gbufferOpaque[1]);
        builder.ReadTexture(handles_.gbufferOpaque[3]);
        builder.ReadTexture(handles_.ssaoVisibility);
        handles_.ssdoMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                       GraphicsFormat::Rgba8Unorm);
        builder.UseColorBuffer(handles_.ssdoMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0.5f, 0.5f, 0.0f, 1.0f});
    } else {
        builder.SetName(stage_ == SubStage::BlurX ? "RaySSDOBlurXPass" : "RaySSDOBlurYPass");
        builder.ReadTexture(inputTex_);
        builder.ReadTexture(handles_.gbufferOpaque[3]);
        handles_.ssdoMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                       GraphicsFormat::Rgba8Unorm);
        builder.UseColorBuffer(handles_.ssdoMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0.5f, 0.5f, 0.0f, 1.0f});
    }
}

void RaySSDOPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);

    if (stage_ == SubStage::Compute) {
        SetVec4(c.param0, scene_.config.ssdoRadius, scene_.config.ssdoBias,
                scene_.config.ssdoIntensity, scene_.config.ssdoMaxDistance);
        SetVec4(c.param1, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY, 0.0f, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(handles_.gbufferOpaque[1]));
        cmd.SetTexture(1, context.ResolveSampled(handles_.gbufferOpaque[3]));
        cmd.SetTexture(2, context.ResolveSampled(handles_.ssaoVisibility));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SSDOMat());
    } else {
        const float dx = (stage_ == SubStage::BlurX) ? (1.0f / static_cast<float>(scene_.width)) : 0.0f;
        const float dy = (stage_ == SubStage::BlurY) ? (1.0f / static_cast<float>(scene_.height)) : 0.0f;
        SetVec4(c.param0, dx, dy, scene_.config.ssdoBlurDepthScale, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputTex_));
        cmd.SetTexture(1, context.ResolveSampled(handles_.gbufferOpaque[3]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SSDOBlurMat());
    }
}

void AddRaySSDOPasses(RenderGraph& graph, const RayProgramLibrary& lib, const RaySceneInputs& scene,
                      RayGraphHandles& handles, RenderGraphTextureHandle outputSSDO) {
    graph.AddPass<RaySSDOPass>("RaySSDOComputePass", lib, scene, handles,
                               RaySSDOPass::SubStage::Compute);
    const auto raw = handles.ssdoMap;
    graph.AddPass<RaySSDOPass>("RaySSDOBlurXPass", lib, scene, handles,
                               RaySSDOPass::SubStage::BlurX, raw);
    const auto blurX = handles.ssdoMap;
    graph.AddPass<RaySSDOPass>("RaySSDOBlurYPass", lib, scene, handles,
                               RaySSDOPass::SubStage::BlurY, blurX, outputSSDO);
}

// ============================================================================
// Pass 11: RayDeferredOpaquePass (ShadingTemp + ShadingSpec RGBA16F)
// ============================================================================

RayDeferredOpaquePass::RayDeferredOpaquePass(const RayProgramLibrary& lib,
                                             const RaySceneInputs& scene, RayGraphHandles& handles,
                                             RenderGraphTextureHandle outputDiff,
                                             RenderGraphTextureHandle outputSpec)
    : lib_(lib),
      scene_(scene),
      handles_(handles),
      outputDiff_(outputDiff),
      outputSpec_(outputSpec) {}

void RayDeferredOpaquePass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayDeferredOpaquePass");
    for (int i = 0; i < 4; ++i)
        builder.ReadTexture(handles_.gbufferOpaque[i]);
    builder.ReadTexture(handles_.shadowMap);
    builder.ReadTexture(handles_.ssdoMap);
    builder.ReadTexture(handles_.envLight);
    builder.ReadTexture(handles_.lightDiff);
    builder.ReadTexture(handles_.lightSpec);

    handles_.shadingTemp = EnsureColor(builder, outputDiff_, scene_.width, scene_.height,
                                       GraphicsFormat::Rgba16Float);
    handles_.shadingSpec = EnsureColor(builder, outputSpec_, scene_.width, scene_.height,
                                       GraphicsFormat::Rgba16Float);
    builder.UseColorBuffer(handles_.shadingTemp, 0, LoadOp::Clear, StoreOp::Store,
                           Color{0, 0, 0, 0});
    builder.UseColorBuffer(handles_.shadingSpec, 1, LoadOp::Clear, StoreOp::Store,
                           Color{0, 0, 0, 0});
}

void RayDeferredOpaquePass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});

    const auto sunDirW = RayNormalize3(scene_.config.sunDirection);
    const auto sunDirV = RayNormalize3(RayTransformDir(sunDirW, scene_.camera.view));

    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);
    SetVec4(c.param0, sunDirV[0], sunDirV[1], sunDirV[2], scene_.config.sunIntensity);
    SetVec4(c.param1, scene_.config.sunColor[0], scene_.config.sunColor[1],
            scene_.config.sunColor[2], scene_.config.envShadowStrength);
    SetVec4(c.param2, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY,
            scene_.config.ssdoBouncePower, scene_.config.enableSSSS ? 1.0f : 0.0f);
    SetVec4(c.param3, scene_.config.shadowTint[0], scene_.config.shadowTint[1],
            scene_.config.shadowTint[2], 0.0f);
    UploadConstants(cmd, c);

    for (std::uint32_t i = 0; i < 4; ++i)
        cmd.SetTexture(i, context.ResolveSampled(handles_.gbufferOpaque[i]));
    cmd.SetTexture(4, context.ResolveSampled(handles_.shadowMap));
    cmd.SetTexture(5, context.ResolveSampled(handles_.ssdoMap));
    cmd.SetTexture(6, context.ResolveSampled(handles_.envLight));
    cmd.SetTexture(7, context.ResolveSampled(handles_.lightDiff));
    cmd.SetTexture(8, context.ResolveSampled(handles_.lightSpec));
    cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.DeferredOpaqueMat());
}

// ============================================================================
// Pass 12: RaySSSSPass (StencilMark -> BlurX -> BlurY -> AlbedoMod -> SpecAdd)
// ============================================================================

RaySSSSPass::RaySSSSPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                         RayGraphHandles& handles, SubStage stage,
                         RenderGraphTextureHandle inputTex, RenderGraphTextureHandle outputTarget)
    : lib_(lib),
      scene_(scene),
      handles_(handles),
      stage_(stage),
      inputTex_(inputTex),
      outputTarget_(outputTarget) {}

void RaySSSSPass::Setup(RenderGraphPassBuilder& builder) {
    if (stage_ == SubStage::StencilMark) {
        builder.SetName("RaySSSSStencilMarkPass");
        builder.ReadTexture(inputTex_);
        auto dummyColor =
            EnsureColor(builder, outputTarget_, scene_.width, scene_.height, GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(dummyColor, 0, LoadOp::Discard, StoreOp::Discard, Color{0, 0, 0, 0});
        if (!handles_.depthMain)
            handles_.depthMain = builder.CreateTransientTexture(DepthDesc(scene_.width, scene_.height));
        builder.UseDepthBuffer(handles_.depthMain, LoadOp::Clear, StoreOp::Store, 1.0f, 0);
    } else if (stage_ == SubStage::BlurX) {
        builder.SetName("RaySSSSBlurXPass");
        builder.ReadTexture(inputTex_);
        handles_.shadingTemp = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                           GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(handles_.shadingTemp, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else if (stage_ == SubStage::BlurY) {
        builder.SetName("RaySSSSBlurYPass");
        builder.ReadTexture(inputTex_);
        handles_.shadingTemp = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                           GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(handles_.shadingTemp, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else if (stage_ == SubStage::AlbedoModulate) {
        builder.SetName("RaySSSSAlbedoModulatePass");
        builder.ReadTexture(handles_.gbufferOpaque[0]);
        builder.ReadTexture(handles_.gbufferOpaque[3]);
        // Load existing blurred diffuse irradiance and multiply by linear albedo in-place
        builder.UseColorBuffer(outputTarget_, 0, LoadOp::Load, StoreOp::Store, Color{0, 0, 0, 0});
    } else {
        builder.SetName("RaySSSSSpecularAddPass");
        builder.ReadTexture(handles_.shadingSpec);
        // Load albedo-modulated diffuse and add specular in-place
        builder.UseColorBuffer(outputTarget_, 0, LoadOp::Load, StoreOp::Store, Color{0, 0, 0, 0});
    }
}

void RaySSSSPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});

    if (stage_ == SubStage::StencilMark) {
        cmd.SetTexture(0, context.ResolveSampled(inputTex_));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SSSSStencilMat());
    } else if (stage_ == SubStage::BlurX || stage_ == SubStage::BlurY) {
        RayPassConstants c{};
        SetViewportConstants(c, scene_.width, scene_.height);
        const float dx = (stage_ == SubStage::BlurX) ? (1.0f / static_cast<float>(scene_.width)) : 0.0f;
        const float dy = (stage_ == SubStage::BlurY) ? (1.0f / static_cast<float>(scene_.height)) : 0.0f;
        SetVec4(c.param0, dx, dy, scene_.config.ssssWidth, scene_.config.ssssDepthFalloff);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputTex_));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SSSSBlurMat());
    } else if (stage_ == SubStage::AlbedoModulate) {
        cmd.SetTexture(0, context.ResolveSampled(handles_.gbufferOpaque[0]));
        cmd.SetTexture(1, context.ResolveSampled(handles_.gbufferOpaque[3]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SSSSAlbedoMat());
    } else {
        cmd.SetTexture(0, context.ResolveSampled(handles_.shadingSpec));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SSSSSpecAddMat());
    }
}

void AddRaySSSSPasses(RenderGraph& graph, const RayProgramLibrary& lib, const RaySceneInputs& scene,
                      RayGraphHandles& handles, RenderGraphTextureHandle outputOut) {
    const auto preIrrad = handles.shadingTemp;
    graph.AddPass<RaySSSSPass>("RaySSSSStencilMarkPass", lib, scene, handles,
                               RaySSSSPass::SubStage::StencilMark, preIrrad);
    graph.AddPass<RaySSSSPass>("RaySSSSBlurXPass", lib, scene, handles,
                               RaySSSSPass::SubStage::BlurX, preIrrad);
    const auto blurX = handles.shadingTemp;
    graph.AddPass<RaySSSSPass>("RaySSSSBlurYPass", lib, scene, handles,
                               RaySSSSPass::SubStage::BlurY, blurX, outputOut);
    const auto ssssTarget = handles.shadingTemp;
    graph.AddPass<RaySSSSPass>("RaySSSSAlbedoModulatePass", lib, scene, handles,
                               RaySSSSPass::SubStage::AlbedoModulate, RenderGraphTextureHandle{},
                               ssssTarget);
    graph.AddPass<RaySSSSPass>("RaySSSSSpecularAddPass", lib, scene, handles,
                               RaySSSSPass::SubStage::SpecularAdd, RenderGraphTextureHandle{},
                               ssssTarget);
    handles.shadingTemp = ssssTarget;
}

// ============================================================================
// Pass 13: RayDeferredTransparentPass (+ Outline Composite -> ShadingMap RGBA16F)
// ============================================================================

RayDeferredTransparentPass::RayDeferredTransparentPass(const RayProgramLibrary& lib,
                                                       const RaySceneInputs& scene,
                                                       RayGraphHandles& handles,
                                                       bool outlineCompositeStage,
                                                       RenderGraphTextureHandle inputShading,
                                                       RenderGraphTextureHandle outputTarget)
    : lib_(lib),
      scene_(scene),
      handles_(handles),
      outlineCompositeStage_(outlineCompositeStage),
      inputShading_(inputShading),
      outputTarget_(outputTarget) {}

void RayDeferredTransparentPass::Setup(RenderGraphPassBuilder& builder) {
    if (!outlineCompositeStage_) {
        builder.SetName("RayDeferredTransparentPass");
        for (int i = 0; i < 4; ++i)
            builder.ReadTexture(handles_.gbufferAlpha[i]);
        builder.ReadTexture(handles_.gbufferOpaque[2]);
        builder.ReadTexture(handles_.gbufferOpaque[3]);
        builder.ReadTexture(handles_.shadingTemp);
        builder.ReadTexture(handles_.scnMap);
        builder.ReadTexture(handles_.shadowMap);
        builder.ReadTexture(handles_.envLightAlpha);
        builder.ReadTexture(handles_.lightAlpha);
        builder.ReadTexture(handles_.fogMap);

        handles_.shadingMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                          GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(handles_.shadingMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else {
        builder.SetName("RayOutlineCompositePass");
        builder.ReadTexture(inputShading_);
        builder.ReadTexture(handles_.outlineMap);
        handles_.shadingAfterTransparent = EnsureColor(builder, outputTarget_, scene_.width,
                                                       scene_.height, GraphicsFormat::Rgba16Float);
        handles_.shadingMap = handles_.shadingAfterTransparent;
        builder.UseColorBuffer(handles_.shadingMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    }
}

void RayDeferredTransparentPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);

    if (!outlineCompositeStage_) {
        const auto sunDirW = RayNormalize3(scene_.config.sunDirection);
        const auto sunDirV = RayNormalize3(RayTransformDir(sunDirW, scene_.camera.view));
        SetVec4(c.param0, sunDirV[0], sunDirV[1], sunDirV[2], scene_.config.sunIntensity);
        SetVec4(c.param1, scene_.config.sunColor[0], scene_.config.sunColor[1],
                scene_.config.sunColor[2], 0.0f);
        SetVec4(c.param2, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY,
                scene_.config.enableFog ? 1.0f : 0.0f, 0.0f);
        UploadConstants(cmd, c);

        for (std::uint32_t i = 0; i < 4; ++i)
            cmd.SetTexture(i, context.ResolveSampled(handles_.gbufferAlpha[i]));
        cmd.SetTexture(4, context.ResolveSampled(handles_.gbufferOpaque[2]));
        cmd.SetTexture(5, context.ResolveSampled(handles_.gbufferOpaque[3]));
        cmd.SetTexture(6, context.ResolveSampled(handles_.shadingTemp));
        cmd.SetTexture(7, context.ResolveSampled(handles_.scnMap));
        cmd.SetTexture(8, context.ResolveSampled(handles_.shadowMap));
        cmd.SetTexture(9, context.ResolveSampled(handles_.envLightAlpha));
        cmd.SetTexture(10, context.ResolveSampled(handles_.lightAlpha));
        cmd.SetTexture(11, context.ResolveSampled(handles_.fogMap));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.DeferredTransparentMat());
    } else {
        SetVec4(c.param0, scene_.config.enableOutline ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputShading_));
        cmd.SetTexture(1, context.ResolveSampled(handles_.outlineMap));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.OutlineCompositeMat());
    }
}

void AddRayDeferredTransparentPasses(RenderGraph& graph, const RayProgramLibrary& lib,
                                     const RaySceneInputs& scene, RayGraphHandles& handles,
                                     RenderGraphTextureHandle outputTarget) {
    if (scene.config.enableOutline && handles.outlineMap) {
        graph.AddPass<RayDeferredTransparentPass>("RayDeferredTransparentPass", lib, scene, handles,
                                                  false);
        const auto preOutline = handles.shadingMap;
        graph.AddPass<RayDeferredTransparentPass>("RayOutlineCompositePass", lib, scene, handles,
                                                  true, preOutline, outputTarget);
    } else {
        graph.AddPass<RayDeferredTransparentPass>("RayDeferredTransparentPass", lib, scene, handles,
                                                  false, RenderGraphTextureHandle{}, outputTarget);
        handles.shadingAfterTransparent = handles.shadingMap;
    }
}

// ============================================================================
// Pass 14: RaySSRPass (ConeTrace -> Half-Res BlurX/Y -> Combine)
// ============================================================================

RaySSRPass::RaySSRPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                       RayGraphHandles& handles, SubStage stage, RenderGraphTextureHandle inputA,
                       RenderGraphTextureHandle inputB, RenderGraphTextureHandle outputTarget)
    : lib_(lib),
      scene_(scene),
      handles_(handles),
      stage_(stage),
      inputA_(inputA),
      inputB_(inputB),
      outputTarget_(outputTarget) {}

void RaySSRPass::Setup(RenderGraphPassBuilder& builder) {
    const std::uint32_t halfW = scene_.width > 1 ? scene_.width / 2 : 1u;
    const std::uint32_t halfH = scene_.height > 1 ? scene_.height / 2 : 1u;
    if (stage_ == SubStage::ConeTrace) {
        builder.SetName("RaySSRConeTracePass");
        builder.ReadTexture(inputA_);
        for (int i = 0; i < 4; ++i)
            builder.ReadTexture(handles_.gbufferOpaque[i]);
        handles_.shadingAfterSSR = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                               GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(handles_.shadingAfterSSR, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else if (stage_ == SubStage::BlurX || stage_ == SubStage::BlurY) {
        builder.SetName(stage_ == SubStage::BlurX ? "RaySSRBlurXPass" : "RaySSRBlurYPass");
        builder.ReadTexture(inputA_);
        handles_.shadingAfterSSR =
            EnsureColor(builder, outputTarget_, halfW, halfH, GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(handles_.shadingAfterSSR, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else {
        builder.SetName("RaySSRCombinePass");
        builder.ReadTexture(handles_.shadingAfterTransparent);
        builder.ReadTexture(inputA_);
        builder.ReadTexture(inputB_);
        builder.ReadTexture(handles_.gbufferOpaque[0]);
        handles_.shadingAfterSSR = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                               GraphicsFormat::Rgba16Float);
        handles_.shadingMap = handles_.shadingAfterSSR;
        builder.UseColorBuffer(handles_.shadingMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    }
}

void RaySSRPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    const std::uint32_t halfW = scene_.width > 1 ? scene_.width / 2 : 1u;
    const std::uint32_t halfH = scene_.height > 1 ? scene_.height / 2 : 1u;

    if (stage_ == SubStage::ConeTrace) {
        cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
        RayPassConstants c{};
        c.matAux0 = scene_.camera.proj;
        SetViewportConstants(c, scene_.width, scene_.height);
        SetVec4(c.param0, scene_.config.ssrStepLength, scene_.config.ssrThickness,
                scene_.config.ssrMinSmoothness, scene_.config.ssrIntensity);
        SetVec4(c.param1, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY, 0.0f, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputA_));
        for (std::uint32_t i = 0; i < 4; ++i)
            cmd.SetTexture(i + 1, context.ResolveSampled(handles_.gbufferOpaque[i]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SSRTraceMat());
    } else if (stage_ == SubStage::BlurX || stage_ == SubStage::BlurY) {
        cmd.SetViewport(Viewport{0, 0, halfW, halfH, 0.0f, 1.0f});
        RayPassConstants c{};
        SetViewportConstants(c, halfW, halfH);
        const float dx = (stage_ == SubStage::BlurX) ? (1.0f / static_cast<float>(halfW)) : 0.0f;
        const float dy = (stage_ == SubStage::BlurY) ? (1.0f / static_cast<float>(halfH)) : 0.0f;
        SetVec4(c.param0, dx, dy, 0.0f, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputA_));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.GaussianBlurMat());
    } else {
        cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
        cmd.SetTexture(0, context.ResolveSampled(handles_.shadingAfterTransparent));
        cmd.SetTexture(1, context.ResolveSampled(inputA_));
        cmd.SetTexture(2, context.ResolveSampled(inputB_));
        cmd.SetTexture(3, context.ResolveSampled(handles_.gbufferOpaque[0]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SSRCombineMat());
    }
}

void AddRaySSRPasses(RenderGraph& graph, const RayProgramLibrary& lib, const RaySceneInputs& scene,
                     RayGraphHandles& handles, RenderGraphTextureHandle outputTarget) {
    const auto baseShading = handles.shadingAfterTransparent ? handles.shadingAfterTransparent
                                                             : handles.shadingMap;
    handles.shadingAfterTransparent = baseShading;
    graph.AddPass<RaySSRPass>("RaySSRConeTracePass", lib, scene, handles,
                              RaySSRPass::SubStage::ConeTrace, baseShading);
    const auto ssrRaw = handles.shadingAfterSSR;
    graph.AddPass<RaySSRPass>("RaySSRBlurXPass", lib, scene, handles, RaySSRPass::SubStage::BlurX,
                              ssrRaw);
    const auto ssrBlurX = handles.shadingAfterSSR;
    graph.AddPass<RaySSRPass>("RaySSRBlurYPass", lib, scene, handles, RaySSRPass::SubStage::BlurY,
                              ssrBlurX);
    const auto ssrBlurY = handles.shadingAfterSSR;
    graph.AddPass<RaySSRPass>("RaySSRCombinePass", lib, scene, handles,
                              RaySSRPass::SubStage::Combine, ssrRaw, ssrBlurY, outputTarget);
}

} // namespace mikudancestudio::ray
