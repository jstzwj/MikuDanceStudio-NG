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
    : lib_(lib), scene_(scene), handles_(handles), stage_(stage), inputTex_(inputTex),
      outputTarget_(outputTarget) {
}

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
        const float dx =
            (stage_ == SubStage::BlurX) ? (1.0f / static_cast<float>(scene_.width)) : 0.0f;
        const float dy =
            (stage_ == SubStage::BlurY) ? (1.0f / static_cast<float>(scene_.height)) : 0.0f;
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
// Pass 10: GTAO or CORTAO (packed bent normal RGB + visibility A)
// ============================================================================

RayGTAOPass::RayGTAOPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                         RayGraphHandles& handles, SubStage stage,
                         RenderGraphTextureHandle inputTex, RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), stage_(stage), inputTex_(inputTex),
      outputTarget_(outputTarget) {
}

void RayGTAOPass::Setup(RenderGraphPassBuilder& builder) {
    builder.ReadTexture(handles_.gbufferOpaque[1]);
    if (stage_ != SubStage::Temporal)
        builder.ReadTexture(handles_.gbufferOpaque[3]);
    if (stage_ != SubStage::Compute)
        builder.ReadTexture(inputTex_);
    if (stage_ == SubStage::Temporal) {
        builder.ReadTexture(handles_.motionVectorMap);
        builder.ReadTexture(handles_.gtaoHistory);
    }
    if (stage_ == SubStage::Store) {
        builder.UseColorBuffer(handles_.gtaoHistory, 0, LoadOp::Clear, StoreOp::Store, Color{});
        builder.AllowPassCulling(false);
        return;
    }
    handles_.ssdoMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                   GraphicsFormat::Rgba8Unorm);
    builder.UseColorBuffer(handles_.ssdoMap, 0, LoadOp::Clear, StoreOp::Store,
                           Color{0.5f, 0.5f, 0.0f, 1.0f});
}

void RayGTAOPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);
    const auto normal = handles_.gbufferOpaque[1];
    const auto depth = handles_.gbufferOpaque[3];
    auto mat = lib_.GTAOMat();
    if (stage_ == SubStage::Compute) {
        SetVec4(c.param0, scene_.config.ssdoRadius, scene_.config.ssdoBias,
                scene_.config.ssdoIntensity, scene_.config.ssdoMaxDistance);
        SetVec4(c.param1, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY,
                static_cast<float>(scene_.gtaoFrameIndex % 64), 0.0f);
        cmd.SetTexture(0, context.ResolveSampled(normal));
        cmd.SetTexture(1, context.ResolveSampled(depth));
        if (scene_.config.useCortao) {
            mat = lib_.CORTAOMat();
            cmd.SetTexture(2, lib_.CortaoTable());
        }
    } else {
        cmd.SetTexture(0, context.ResolveSampled(inputTex_));
        cmd.SetTexture(2, context.ResolveSampled(normal));
        if (stage_ == SubStage::Temporal) {
            mat = lib_.GTAOTemporalMat();
            c.matAux0 = scene_.camera.viewInverse;
            c.param0[0] = scene_.hasPrevCamera && scene_.gtaoFrameIndex ? 1.0f : 0.0f;
            cmd.SetTexture(1, context.ResolveSampled(handles_.gtaoHistory));
            cmd.SetTexture(3, context.ResolveSampled(handles_.motionVectorMap));
        } else {
            cmd.SetTexture(1, context.ResolveSampled(depth));
            if (stage_ == SubStage::Store) {
                mat = lib_.GTAOHistoryMat();
                c.matAux0 = scene_.camera.viewInverse;
            } else {
                mat = lib_.GTAOBlurMat();
                SetVec4(c.param0, stage_ == SubStage::BlurX ? 1.0f / scene_.width : 0.0f,
                        stage_ == SubStage::BlurY ? 1.0f / scene_.height : 0.0f,
                        scene_.config.ssdoBlurDepthScale, 0.0f);
            }
        }
    }
    UploadConstants(cmd, c);
    cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), mat);
}

void AddRayGTAOPasses(RenderGraph& graph, const RayProgramLibrary& lib, const RaySceneInputs& scene,
                      RayGraphHandles& handles, RenderGraphTextureHandle outputAO) {
    using Stage = RayGTAOPass::SubStage;
    const bool cortao = scene.config.useCortao;
    graph.AddPass<RayGTAOPass>(cortao ? "RayCORTAOMainPass" : "RayGTAOHorizonPass", lib, scene,
                               handles, Stage::Compute);
    const auto raw = handles.ssdoMap;
    graph.AddPass<RayGTAOPass>(cortao ? "RayCORTAOBlurXPass" : "RayGTAOBlurXPass", lib, scene,
                               handles, Stage::BlurX, raw);
    const auto blurX = handles.ssdoMap;
    graph.AddPass<RayGTAOPass>(cortao ? "RayCORTAOBlurYPass" : "RayGTAOBlurYPass", lib, scene,
                               handles, Stage::BlurY, blurX,
                               handles.gtaoHistory ? RenderGraphTextureHandle{} : outputAO);
    if (handles.gtaoHistory) {
        const auto filtered = handles.ssdoMap;
        graph.AddPass<RayGTAOPass>(cortao ? "RayCORTAOTemporalPass" : "RayGTAOTemporalPass", lib,
                                   scene, handles, Stage::Temporal, filtered, outputAO);
    }
}

// ============================================================================
// Pass 11: RayDeferredOpaquePass (ShadingTemp + ShadingSpec RGBA16F)
// ============================================================================

RayDeferredOpaquePass::RayDeferredOpaquePass(const RayProgramLibrary& lib,
                                             const RaySceneInputs& scene, RayGraphHandles& handles,
                                             RenderGraphTextureHandle outputDiff,
                                             RenderGraphTextureHandle outputSpec)
    : lib_(lib), scene_(scene), handles_(handles), outputDiff_(outputDiff),
      outputSpec_(outputSpec) {
}

void RayDeferredOpaquePass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayDeferredOpaquePass");
    for (int i = 0; i < 4; ++i)
        builder.ReadTexture(handles_.gbufferOpaque[i]);
    if (!handles_.hybridShadowTex)
        builder.ReadTexture(handles_.shadowMap);
    if (!handles_.hybridSsdoTex)
        builder.ReadTexture(handles_.ssdoMap);
    builder.ReadTexture(handles_.envLight);
    builder.ReadTexture(handles_.lightDiff);
    builder.ReadTexture(handles_.lightSpec);

    handles_.shadingTemp =
        EnsureColor(builder, outputDiff_, scene_.width, scene_.height, GraphicsFormat::Rgba16Float);
    handles_.shadingSpec =
        EnsureColor(builder, outputSpec_, scene_.width, scene_.height, GraphicsFormat::Rgba16Float);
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
            scene_.config.enableSSDO ? scene_.config.ssdoBouncePower : 0.0f,
            scene_.config.enableSSSS ? 1.0f : 0.0f);
    SetVec4(c.param3, scene_.config.shadowTint[0], scene_.config.shadowTint[1],
            scene_.config.shadowTint[2], handles_.hybridShadowTex ? 1.0f : 0.0f);
    SetVec4(c.param4, scene_.config.hybridSurfelGiIntensity, 0.0f,
            handles_.hybridGiTex ? 1.0f : 0.0f, 0.0f);
    UploadConstants(cmd, c);

    for (std::uint32_t i = 0; i < 4; ++i)
        cmd.SetTexture(i, context.ResolveSampled(handles_.gbufferOpaque[i]));
    if (handles_.hybridShadowTex)
        cmd.SetTexture(4, handles_.hybridShadowTex);
    else
        cmd.SetTexture(4, context.ResolveSampled(handles_.shadowMap));
    if (handles_.hybridSsdoTex)
        cmd.SetTexture(5, handles_.hybridSsdoTex);
    else
        cmd.SetTexture(5, context.ResolveSampled(handles_.ssdoMap));
    cmd.SetTexture(6, context.ResolveSampled(handles_.envLight));
    cmd.SetTexture(7, context.ResolveSampled(handles_.lightDiff));
    cmd.SetTexture(8, context.ResolveSampled(handles_.lightSpec));
    if (handles_.hybridGiTex)
        cmd.SetTexture(9, handles_.hybridGiTex);
    else
        cmd.SetTexture(9, lib_.WhiteTexture());
    cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.DeferredOpaqueMat());
}

// ============================================================================
// Pass 12: RaySSSSPass (StencilMark -> BlurX -> BlurY -> AlbedoMod -> SpecAdd)
// ============================================================================

RaySSSSPass::RaySSSSPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                         RayGraphHandles& handles, SubStage stage,
                         RenderGraphTextureHandle inputTex, RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), stage_(stage), inputTex_(inputTex),
      outputTarget_(outputTarget) {
}

void RaySSSSPass::Setup(RenderGraphPassBuilder& builder) {
    if (stage_ == SubStage::StencilMark) {
        builder.SetName("RaySSSSStencilMarkPass");
        builder.ReadTexture(inputTex_);
        auto dummyColor = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                      GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(dummyColor, 0, LoadOp::Discard, StoreOp::Discard, Color{0, 0, 0, 0});
        if (!handles_.depthMain) {
            handles_.depthMain =
                builder.CreateTransientTexture(DepthDesc(scene_.width, scene_.height));
            builder.UseDepthBuffer(handles_.depthMain, LoadOp::Clear, StoreOp::Store, 1.0f, 0);
        } else {
            // The stencil marker is a fullscreen, depth-test-disabled draw that
            // only needs the stencil ref. Load the scene depth the G-Buffer
            // wrote: clearing it here would make every later depth-tested pass
            // (the forward transparent layer, the editor ground grid) draw over
            // the opaque scene instead of being occluded by it.
            builder.UseDepthBuffer(handles_.depthMain, LoadOp::Load, StoreOp::Store, 1.0f, 0);
        }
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
        const float dx =
            (stage_ == SubStage::BlurX) ? (1.0f / static_cast<float>(scene_.width)) : 0.0f;
        const float dy =
            (stage_ == SubStage::BlurY) ? (1.0f / static_cast<float>(scene_.height)) : 0.0f;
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
    : lib_(lib), scene_(scene), handles_(handles), outlineCompositeStage_(outlineCompositeStage),
      inputShading_(inputShading), outputTarget_(outputTarget) {
}

void RayDeferredTransparentPass::Setup(RenderGraphPassBuilder& builder) {
    if (!outlineCompositeStage_) {
        builder.SetName("RayDeferredTransparentPass");
        for (int i = 0; i < 4; ++i)
            builder.ReadTexture(handles_.gbufferAlpha[i]);
        builder.ReadTexture(handles_.gbufferOpaque[2]);
        builder.ReadTexture(handles_.gbufferOpaque[3]);
        builder.ReadTexture(handles_.shadingTemp);
        builder.ReadTexture(handles_.scnMap);
        if (!handles_.hybridShadowTex)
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
        if (handles_.hybridShadowTex)
            cmd.SetTexture(8, handles_.hybridShadowTex);
        else
            cmd.SetTexture(8, context.ResolveSampled(handles_.shadowMap));
        cmd.SetTexture(9, context.ResolveSampled(handles_.envLightAlpha));
        cmd.SetTexture(10, context.ResolveSampled(handles_.lightAlpha));
        cmd.SetTexture(11, context.ResolveSampled(handles_.fogMap));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.DeferredTransparentMat());
    } else {
        const bool resolveCoverage =
            scene_.config.aaMode != RayAntiAliasingMode::Off &&
            std::any_of(scene_.draws.begin(), scene_.draws.end(), [](const auto& draw) {
                return draw.material.drawOutline && draw.outlineMesh;
            });
        SetVec4(c.param0, scene_.config.enableOutline ? 1.0f : 0.0f, resolveCoverage ? 1.0f : 0.0f,
                0.0f, 0.0f);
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
                       RenderGraphTextureHandle inputB, RenderGraphTextureHandle outputTarget,
                       bool hybridMode)
    : lib_(lib), scene_(scene), handles_(handles), stage_(stage), inputA_(inputA), inputB_(inputB),
      outputTarget_(outputTarget), hybridMode_(hybridMode) {
}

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
        if (handles_.glassMask)
            builder.ReadTexture(handles_.glassMask);
        if (hybridMode_ && handles_.hybridReflectionTex) {
            builder.ReadTexture(handles_.envLight);
            if (!handles_.hybridShadowTex)
                builder.ReadTexture(handles_.shadowMap);
            if (!handles_.hybridSsdoTex)
                builder.ReadTexture(handles_.ssdoMap);
        } else {
            if (inputA_)
                builder.ReadTexture(inputA_);
            if (inputB_)
                builder.ReadTexture(inputB_);
        }
        for (int i = 0; i < 4; ++i)
            builder.ReadTexture(handles_.gbufferOpaque[i]);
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
        SetVec4(c.param1, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY,
                hybridMode_ ? 1.0f : 0.0f, 0.0f);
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
        const bool useHybridRefl = hybridMode_ && static_cast<bool>(handles_.hybridReflectionTex);
        cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
        RayPassConstants c{};
        SetViewportConstants(c, scene_.width, scene_.height);
        SetVec4(c.param0, scene_.config.ssrIntensity, scene_.camera.tanHalfFovX,
                scene_.camera.tanHalfFovY, useHybridRefl ? 1.0f : 0.0f);
        const auto sunDirW = RayNormalize3(scene_.config.sunDirection);
        const auto sunDirV = RayNormalize3(RayTransformDir(sunDirW, scene_.camera.view));
        SetVec4(c.param1, sunDirV[0], sunDirV[1], sunDirV[2], scene_.config.ssrMinSmoothness);
        c.param2[0] = scene_.config.envShadowStrength;
        c.param2[1] = handles_.glassMask ? 1.f : 0.f;
        c.param2[2] = handles_.hybridShadowTex ? 1.f : 0.f;
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(handles_.shadingAfterTransparent));
        if (handles_.glassMask)
            cmd.SetTexture(9, context.ResolveSampled(handles_.glassMask));
        else
            cmd.SetTexture(9, lib_.WhiteTexture());
        if (useHybridRefl) {
            cmd.SetTexture(1, handles_.hybridReflectionTex);
            cmd.SetTexture(2, context.ResolveSampled(handles_.envLight));
            if (handles_.hybridShadowTex)
                cmd.SetTexture(7, handles_.hybridShadowTex);
            else
                cmd.SetTexture(7, context.ResolveSampled(handles_.shadowMap));
            if (handles_.hybridSsdoTex)
                cmd.SetTexture(8, handles_.hybridSsdoTex);
            else
                cmd.SetTexture(8, context.ResolveSampled(handles_.ssdoMap));
        } else {
            cmd.SetTexture(1, context.ResolveSampled(inputA_));
            cmd.SetTexture(2, context.ResolveSampled(inputB_));
            cmd.SetTexture(7, lib_.WhiteTexture());
            cmd.SetTexture(8, lib_.WhiteTexture());
        }
        for (std::uint32_t i = 0; i < 4; ++i)
            cmd.SetTexture(3 + i, context.ResolveSampled(handles_.gbufferOpaque[i]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SSRCombineMat());
    }
}

void AddRaySSRPasses(RenderGraph& graph, const RayProgramLibrary& lib, const RaySceneInputs& scene,
                     RayGraphHandles& handles, RenderGraphTextureHandle outputTarget) {
    const auto baseShading =
        handles.shadingAfterTransparent ? handles.shadingAfterTransparent : handles.shadingMap;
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

// ============================================================================
// Hybrid transparency: RayTransparentForwardPass + RayTransparentCompositePass
// ============================================================================

RayTransparentForwardPass::RayTransparentForwardPass(const RayProgramLibrary& lib,
                                                     const RaySceneInputs& scene,
                                                     RayGraphHandles& handles,
                                                     RenderGraphTextureHandle outputTarget,
                                                     bool glassMaskOnly)
    : lib_(lib), scene_(scene), handles_(handles), outputTarget_(outputTarget),
      glassMaskOnly_(glassMaskOnly) {
}

void RayTransparentForwardPass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName(glassMaskOnly_ ? "RayGlassMaskPass" : "RayTransparentForwardPass");
    if (!glassMaskOnly_)
        builder.ReadTexture(handles_.shadingTemp);
    builder.ReadTexture(handles_.scnMap);
    if (handles_.pssm[0])
        for (int i = 0; i < 4; ++i)
            builder.ReadTexture(handles_.pssm[i]);
    if (handles_.lightShadowMap)
        builder.ReadTexture(handles_.lightShadowMap);
    if (handles_.depthMain)
        builder.UseDepthBuffer(handles_.depthMain, LoadOp::Load, StoreOp::Store, 1.0f, 0);

    auto& output = glassMaskOnly_ ? handles_.glassMask : handles_.transparentColor;
    output = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                         GraphicsFormat::Rgba16Float);
    builder.UseColorBuffer(output, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 0});
}

void RayTransparentForwardPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});

    RayFrameConstants fc{};
    Matrix4x4 lightView{};
    std::array<Matrix4x4, 4> cascProj{};
    std::array<Matrix4x4, 4> cascVP{};
    RayComputeSunCascades(scene_, lightView, cascProj, cascVP);
    for (int c = 0; c < 4; ++c) {
        fc.cascadeViewProj[c] = cascVP[c];
        fc.cascadeSplits[c] = scene_.config.cascadeSplits[c];
    }
    const auto sunDirW = RayNormalize3(scene_.config.sunDirection);
    const auto sunDirV = RayNormalize3(RayTransformDir(sunDirW, scene_.camera.view));
    SetVec4(fc.sunDirIntensity, sunDirV[0], sunDirV[1], sunDirV[2], scene_.config.sunIntensity);
    SetVec4(fc.sunColorParams, scene_.config.sunColor[0], scene_.config.sunColor[1],
            scene_.config.sunColor[2], scene_.config.envShadowStrength);
    const float shadowSize =
        static_cast<float>(scene_.config.shadowMapSize ? scene_.config.shadowMapSize : 1u);
    SetVec4(fc.shadowParams, 1.0f / shadowSize, scene_.config.shadowBiasMin,
            scene_.config.shadowBiasMax, 0.0f);

    SetVec4(fc.iblSky, scene_.config.iblSkyColor[0], scene_.config.iblSkyColor[1],
            scene_.config.iblSkyColor[2], scene_.config.iblIntensity);
    SetVec4(fc.iblGround, scene_.config.iblGroundColor[0], scene_.config.iblGroundColor[1],
            scene_.config.iblGroundColor[2], 0.0f);
    SetVec4(fc.skyZenith, scene_.config.skyZenithColor[0], scene_.config.skyZenithColor[1],
            scene_.config.skyZenithColor[2], 0.0f);
    SetVec4(fc.skyHorizon, scene_.config.skyHorizonColor[0], scene_.config.skyHorizonColor[1],
            scene_.config.skyHorizonColor[2], 0.0f);
    SetVec4(fc.skyGround, scene_.config.skyGroundColor[0], scene_.config.skyGroundColor[1],
            scene_.config.skyGroundColor[2], 0.0f);
    const float skyMaxRange = scene_.skyboxTexture ? scene_.skyboxMaxRange : 0.0f;
    SetVec4(fc.skyParams, skyMaxRange, scene_.config.skyboxRotation,
            scene_.config.SkyboxRadianceScale(), float(scene_.skyboxSourceHeight));
    SetVec4(fc.fogParams, scene_.config.fogDensity, scene_.config.fogHeightFalloff,
            scene_.config.fogBaseHeight, scene_.config.fogMaxDistance);
    SetVec4(fc.fogColor, scene_.config.fogColor[0], scene_.config.fogColor[1],
            scene_.config.fogColor[2], scene_.config.fogMieStrength);
    SetVec4(fc.fogSun, sunDirW[0], sunDirW[1], sunDirW[2], scene_.config.fogMieG);
    SetVec4(fc.transparentMisc, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY,
            scene_.config.enableFog ? 1.0f : 0.0f,
            glassMaskOnly_ ? 1.f : (handles_.hybridGlassTex ? 2.f : 0.f));

    struct ActiveLight {
        RayAnalyticLight light;
    };
    std::vector<ActiveLight> activeLights;
    if (!scene_.extraLights.empty()) {
        for (const auto& l : scene_.extraLights) {
            if (l.enabled && l.intensity > 0.0f && activeLights.size() < 4)
                activeLights.push_back({l});
        }
    } else {
        for (const auto& l : scene_.config.lights) {
            if (l.enabled && l.intensity > 0.0f && activeLights.size() < 4)
                activeLights.push_back({l});
        }
    }

    int shadowLight = -1;
    Matrix4x4 lightShadowVP{};
    if (handles_.lightShadowMap) {
        for (std::size_t i = 0; i < activeLights.size(); ++i) {
            const auto& l = activeLights[i].light;
            if (!l.castShadow)
                continue;
            Matrix4x4 lv{}, lp{}, lvp{};
            if (RayComputeAnalyticLightShadowMatrix(l, lv, lp, lvp)) {
                shadowLight = static_cast<int>(i);
                lightShadowVP = lvp;
                break;
            }
        }
    }

    const float lShSize =
        static_cast<float>(scene_.lightShadowMapSize ? scene_.lightShadowMapSize : 512u);
    for (std::size_t i = 0; i < activeLights.size(); ++i) {
        const auto& l = activeLights[i].light;
        const auto posV = RayTransformPoint(l.worldPosition, scene_.camera.view);
        const auto dirV = RayNormalize3(RayTransformDir(l.worldDirection, scene_.camera.view));
        SetVec4(fc.lightPosRange[i], posV[0], posV[1], posV[2], l.range);
        SetVec4(fc.lightColorType[i], l.color[0] * l.intensity, l.color[1] * l.intensity,
                l.color[2] * l.intensity, static_cast<float>(static_cast<int>(l.type)));
        SetVec4(fc.lightDirCone[i], dirV[0], dirV[1], dirV[2], l.outerConeCos);
        SetVec4(fc.lightParams[i], l.areaRadius, l.rectHalfHeight, l.innerConeCos, l.iesStrength);
        SetVec4(fc.lightFlags[i], 1.0f, (static_cast<int>(i) == shadowLight) ? 1.0f : 0.0f,
                l.shadowBias, 1.0f / lShSize);
    }
    fc.lightShadowViewProj = lightShadowVP;
    SetVec4(fc.lightShadowParams, shadowLight >= 0 ? 1.0f : 0.0f,
            shadowLight >= 0 ? activeLights[shadowLight].light.shadowBias : 0.0f, 1.0f / lShSize,
            0.0f);

    cmd.SetConstantBuffer(1, ByteView{&fc, sizeof(fc)});

    // Pass-level textures (per-draw material textures are rebound below).
    for (int i = 0; i < 4; ++i) {
        if (handles_.pssm[i])
            cmd.SetTexture(6 + i, context.ResolveSampled(handles_.pssm[i]));
        else
            cmd.SetTexture(6 + i, lib_.WhiteTexture());
    }
    if (handles_.lightShadowMap)
        cmd.SetTexture(10, context.ResolveSampled(handles_.lightShadowMap));
    else
        cmd.SetTexture(10, lib_.WhiteTexture());
    cmd.SetTexture(11, scene_.skyboxTexture ? scene_.skyboxTexture : lib_.WhiteTexture());
    cmd.SetTexture(12, context.ResolveSampled(handles_.scnMap));
    if (glassMaskOnly_)
        cmd.SetTexture(13, lib_.WhiteTexture());
    else
        cmd.SetTexture(13, context.ResolveSampled(handles_.shadingTemp));
    if (!glassMaskOnly_ && handles_.hybridGlassTex)
        cmd.SetTexture(15, handles_.hybridGlassTex);
    else
        cmd.SetTexture(15, lib_.WhiteTexture());

    // Back-to-front order so overlapping transparent layers composite over the
    // spans already written to the coverage target.
    std::vector<std::size_t> order;
    order.reserve(scene_.draws.size());
    for (std::size_t i = 0; i < scene_.draws.size(); ++i) {
        const auto& d = scene_.draws[i];
        if (glassMaskOnly_ && d.material.shadingModel != RayShadingModel::Glass)
            continue;
        if (!d.cameraVisible || (!d.transparent && !d.albedoTexture) || !d.mesh)
            continue;
        order.push_back(i);
    }
    const auto depthOf = [&](std::size_t index) {
        const auto& w = scene_.draws[index].world.m;
        const auto& v = scene_.camera.view.m;
        return v[2] * w[12] + v[6] * w[13] + v[10] * w[14] + v[14];
    };
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return depthOf(a) > depthOf(b); });

    for (std::size_t index : order) {
        const auto& draw = scene_.draws[index];
        RayPassConstants c{};
        c.matWorld = draw.world;
        c.matView = scene_.camera.view;
        c.matProj = scene_.camera.proj;
        c.matAux0 = scene_.camera.viewInverse;
        SetViewportConstants(c, scene_.width, scene_.height);
        SetVec4(c.param0, draw.material.albedo[0], draw.material.albedo[1], draw.material.albedo[2],
                draw.material.albedo[3]);
        SetVec4(c.param1, draw.material.smoothness, draw.material.metalness,
                draw.material.customDataA,
                static_cast<float>(static_cast<int>(draw.material.shadingModel)));
        SetVec4(c.param2, draw.material.specularF0[0], draw.material.specularF0[1],
                draw.material.specularF0[2], draw.material.emissiveIntensity);
        SetVec4(c.param3, draw.material.ssaoVisibility, draw.material.customDataB[0],
                draw.material.customDataB[1], draw.material.customDataB[2]);
        SetVec4(c.param4, draw.normalTexture ? draw.material.normalScale : 0.0f,
                draw.roughnessTexture ? 1.0f : 0.0f, draw.metallicTexture ? 1.0f : 0.0f,
                draw.aoTexture ? 1.0f : 0.0f);
        SetVec4(c.param5, draw.emissiveTexture ? 1.0f : 0.0f,
                draw.heightTexture ? draw.material.parallaxScale : 0.0f,
                draw.additive ? 1.0f : 0.0f, 0.0f);
        BindSphereMap(cmd, c, draw, lib_.WhiteTexture());
        UploadConstants(cmd, c);
        cmd.SetTexture(0, draw.albedoTexture ? draw.albedoTexture : lib_.WhiteTexture());
        cmd.SetTexture(1, draw.normalTexture ? draw.normalTexture : lib_.FlatNormalTexture());
        cmd.SetTexture(2, draw.roughnessTexture ? draw.roughnessTexture : lib_.WhiteTexture());
        cmd.SetTexture(3, draw.metallicTexture ? draw.metallicTexture : lib_.WhiteTexture());
        cmd.SetTexture(4, draw.aoTexture ? draw.aoTexture : lib_.WhiteTexture());
        cmd.SetTexture(5, draw.emissiveTexture ? draw.emissiveTexture : lib_.WhiteTexture());
        cmd.DrawMesh(draw.mesh, draw.world, lib_.TransparentForwardMat(draw.material.doubleSided));
    }
}

RayTransparentCompositePass::RayTransparentCompositePass(const RayProgramLibrary& lib,
                                                         const RaySceneInputs& scene,
                                                         RayGraphHandles& handles,
                                                         RenderGraphTextureHandle inputTransparent,
                                                         RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), inputTransparent_(inputTransparent),
      outputTarget_(outputTarget) {
}

void RayTransparentCompositePass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayTransparentCompositePass");
    builder.ReadTexture(inputTransparent_ ? inputTransparent_ : handles_.transparentColor);
    builder.ReadTexture(handles_.shadingTemp);
    builder.ReadTexture(handles_.gbufferOpaque[2]);
    builder.ReadTexture(handles_.gbufferOpaque[3]);
    builder.ReadTexture(handles_.scnMap);
    if (handles_.fogMap)
        builder.ReadTexture(handles_.fogMap);

    handles_.shadingMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                      GraphicsFormat::Rgba16Float);
    handles_.shadingAfterTransparent = handles_.shadingMap;
    builder.UseColorBuffer(handles_.shadingMap, 0, LoadOp::Clear, StoreOp::Store,
                           Color{0, 0, 0, 0});
}

void RayTransparentCompositePass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);
    SetVec4(c.param2, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY,
            scene_.config.enableFog ? 1.0f : 0.0f, 0.0f);
    UploadConstants(cmd, c);

    const auto transparent = inputTransparent_ ? inputTransparent_ : handles_.transparentColor;
    cmd.SetTexture(0, context.ResolveSampled(transparent));
    cmd.SetTexture(1, context.ResolveSampled(handles_.shadingTemp));
    cmd.SetTexture(2, context.ResolveSampled(handles_.gbufferOpaque[2]));
    cmd.SetTexture(3, context.ResolveSampled(handles_.gbufferOpaque[3]));
    cmd.SetTexture(4, context.ResolveSampled(handles_.scnMap));
    if (handles_.fogMap)
        cmd.SetTexture(5, context.ResolveSampled(handles_.fogMap));
    else
        cmd.SetTexture(5, lib_.WhiteTexture());
    cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.TransparentCompositeMat());
}

void AddRayTransparentPasses(RenderGraph& graph, const RayProgramLibrary& lib,
                             const RaySceneInputs& scene, RayGraphHandles& handles,
                             RenderGraphTextureHandle outputTarget) {
    graph.AddPass<RayTransparentForwardPass>("RayTransparentForwardPass", lib, scene, handles);
    if (scene.config.enableOutline && handles.outlineMap) {
        graph.AddPass<RayTransparentCompositePass>("RayTransparentCompositePass", lib, scene,
                                                   handles);
        const auto preOutline = handles.shadingMap;
        graph.AddPass<RayDeferredTransparentPass>("RayOutlineCompositePass", lib, scene, handles,
                                                  true, preOutline, outputTarget);
    } else {
        graph.AddPass<RayTransparentCompositePass>("RayTransparentCompositePass", lib, scene,
                                                   handles, RenderGraphTextureHandle{},
                                                   outputTarget);
    }
}

} // namespace mikudancestudio::ray
