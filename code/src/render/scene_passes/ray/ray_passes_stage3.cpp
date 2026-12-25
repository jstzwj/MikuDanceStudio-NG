#include "mikudancestudio/ray_hybrid_passes.hpp"
#include "mikudancestudio/ray_render_passes.hpp"
#include "ray_pass_internal.hpp"

#include <algorithm>

namespace mikudancestudio::ray {

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray::detail;

// ============================================================================
// Pass 15: RayBokehDOFPass (CoC + Dual-Axis Hex Blur + Hex Gather)
// ============================================================================

RayBokehDOFPass::RayBokehDOFPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                 RayGraphHandles& handles, SubStage stage,
                                 RenderGraphTextureHandle inputA, RenderGraphTextureHandle inputB,
                                 RenderGraphTextureHandle inputC,
                                 RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), stage_(stage), inputA_(inputA), inputB_(inputB),
      inputC_(inputC), outputTarget_(outputTarget) {
}

void RayBokehDOFPass::Setup(RenderGraphPassBuilder& builder) {
    if (stage_ == SubStage::CoC) {
        builder.SetName("RayBokehCoCPass");
        builder.ReadTexture(inputA_);
        builder.ReadTexture(handles_.gbufferOpaque[3]);
        handles_.bokehOut = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                        GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(handles_.bokehOut, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else if (stage_ == SubStage::HexBlur1) {
        builder.SetName("RayBokehHexBlur1Pass");
        builder.ReadTexture(inputA_);
        handles_.bokehOut = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                        GraphicsFormat::Rgba16Float);
        handles_.shadingAfterSSR = builder.CreateTransientTexture(
            ColorDesc(scene_.width, scene_.height, GraphicsFormat::Rgba16Float));
        builder.UseColorBuffer(handles_.bokehOut, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
        builder.UseColorBuffer(handles_.shadingAfterSSR, 1, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else {
        builder.SetName("RayBokehHexGatherPass");
        builder.ReadTexture(inputA_);
        builder.ReadTexture(inputB_);
        builder.ReadTexture(inputC_);
        handles_.bokehOut = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                        GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(handles_.bokehOut, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    }
}

void RayBokehDOFPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);

    if (stage_ == SubStage::CoC) {
        SetVec4(c.param0, scene_.config.dofFocalDistance, scene_.config.dofFocalRegion,
                scene_.config.dofApertureScale, scene_.config.dofSkyDepth);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputA_));
        cmd.SetTexture(1, context.ResolveSampled(handles_.gbufferOpaque[3]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.BokehCoCMat());
    } else if (stage_ == SubStage::HexBlur1) {
        SetVec4(c.param0, 0.0f, 0.0f, scene_.config.dofBlurRadius, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputA_));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.BokehHexBlur1Mat());
    } else {
        SetVec4(c.param0, 0.0f, 0.0f, scene_.config.dofBlurRadius, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputA_));
        cmd.SetTexture(1, context.ResolveSampled(inputB_));
        cmd.SetTexture(2, context.ResolveSampled(inputC_));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.BokehHexGatherMat());
    }
}

void AddRayBokehDOFPasses(RenderGraph& graph, const RayProgramLibrary& lib,
                          const RaySceneInputs& scene, RayGraphHandles& handles,
                          RenderGraphTextureHandle outputTarget) {
    const auto src = handles.shadingMap;
    const auto savedSsr = handles.shadingAfterSSR;
    graph.AddPass<RayBokehDOFPass>("RayBokehCoCPass", lib, scene, handles,
                                   RayBokehDOFPass::SubStage::CoC, src);
    const auto coc = handles.bokehOut;
    graph.AddPass<RayBokehDOFPass>("RayBokehHexBlur1Pass", lib, scene, handles,
                                   RayBokehDOFPass::SubStage::HexBlur1, coc);
    const auto hex0 = handles.bokehOut;
    const auto hex1 = handles.shadingAfterSSR;
    handles.shadingAfterSSR = savedSsr;
    graph.AddPass<RayBokehDOFPass>("RayBokehHexGatherPass", lib, scene, handles,
                                   RayBokehDOFPass::SubStage::HexGather, coc, hex0, hex1,
                                   outputTarget);
}

// ============================================================================
// Pass 16: RayEyeAdaptationPass (16x16 LogLum + 1x1 Temporal Adapt R32F)
// ============================================================================

RayEyeAdaptationPass::RayEyeAdaptationPass(const RayProgramLibrary& lib,
                                           const RaySceneInputs& scene, RayGraphHandles& handles,
                                           SubStage stage, RenderGraphTextureHandle inputA,
                                           RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), stage_(stage), inputA_(inputA),
      outputTarget_(outputTarget) {
}

void RayEyeAdaptationPass::Setup(RenderGraphPassBuilder& builder) {
    if (stage_ == SubStage::LogLuminance) {
        builder.SetName("RayEyeLogLumPass");
        builder.ReadTexture(inputA_);
        handles_.eyeAdapt = EnsureColor(builder, outputTarget_, 16, 16, GraphicsFormat::R32Float);
        builder.UseColorBuffer(handles_.eyeAdapt, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 1});
    } else {
        builder.SetName("RayEyeAdaptPass");
        builder.ReadTexture(inputA_);
        if (handles_.eyePrev)
            builder.ReadTexture(handles_.eyePrev);
        handles_.eyeAdapt = EnsureColor(builder, outputTarget_, 1, 1, GraphicsFormat::R32Float);
        builder.UseColorBuffer(handles_.eyeAdapt, 0, LoadOp::Clear, StoreOp::Store,
                               Color{1, 1, 1, 1});
    }
}

void RayEyeAdaptationPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    if (stage_ == SubStage::LogLuminance) {
        cmd.SetViewport(Viewport{0, 0, 16, 16, 0.0f, 1.0f});
        cmd.SetTexture(0, context.ResolveSampled(inputA_));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.EyeLogLumMat());
    } else {
        cmd.SetViewport(Viewport{0, 0, 1, 1, 0.0f, 1.0f});
        RayPassConstants c{};
        SetViewportConstants(c, 1, 1);
        SetVec4(c.param0, scene_.config.eyeKeyValue, scene_.config.eyeMinExposure,
                scene_.config.eyeMaxExposure, scene_.config.eyeAdaptationSpeed);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputA_));
        cmd.SetTexture(1, handles_.eyePrev ? context.ResolveSampled(handles_.eyePrev)
                                           : context.ResolveSampled(inputA_));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.EyeAdaptMat());
    }
}

void AddRayEyeAdaptationPasses(RenderGraph& graph, const RayProgramLibrary& lib,
                               const RaySceneInputs& scene, RayGraphHandles& handles,
                               RenderGraphTextureHandle prevAdapt,
                               RenderGraphTextureHandle outputTarget) {
    if (prevAdapt) {
        handles.eyePrev = prevAdapt;
    } else if (!handles.eyePrev) {
        auto clr = graph.AddPass("RayEyePrevInit");
        handles.eyePrev = clr.CreateTransientTexture(ColorDesc(1, 1, GraphicsFormat::R32Float));
        clr.UseColorBuffer(handles.eyePrev, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 0});
    }
    graph.AddPass<RayEyeAdaptationPass>("RayEyeLogLumPass", lib, scene, handles,
                                        RayEyeAdaptationPass::SubStage::LogLuminance,
                                        handles.shadingMap);
    const auto lum16 = handles.eyeAdapt;
    graph.AddPass<RayEyeAdaptationPass>("RayEyeAdaptPass", lib, scene, handles,
                                        RayEyeAdaptationPass::SubStage::Adapt, lum16, outputTarget);
}

// ============================================================================
// Pass 17: RayBloomGlarePass (Glare + 3-Level Pyramid + Star Streaks + Ghost)
// ============================================================================

RayBloomGlarePass::RayBloomGlarePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                     RayGraphHandles& handles, SubStage stage,
                                     std::array<RenderGraphTextureHandle, 4> inputs,
                                     RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), stage_(stage), inputs_(inputs),
      outputTarget_(outputTarget) {
}

void RayBloomGlarePass::Setup(RenderGraphPassBuilder& builder) {
    const std::uint32_t halfW = scene_.width > 1 ? scene_.width / 2 : 1u;
    const std::uint32_t halfH = scene_.height > 1 ? scene_.height / 2 : 1u;
    const std::uint32_t qtrW = halfW > 1 ? halfW / 2 : 1u;
    const std::uint32_t qtrH = halfH > 1 ? halfH / 2 : 1u;

    std::uint32_t w = halfW, h = halfH;
    switch (stage_) {
    case SubStage::GlareDetect:
        builder.SetName("RayGlareDetectionPass");
        builder.ReadTexture(inputs_[0]);
        break;
    case SubStage::Blur1X:
        builder.SetName("RayBloomBlur1XPass");
        builder.ReadTexture(inputs_[0]);
        break;
    case SubStage::Blur1Y:
        builder.SetName("RayBloomBlur1YPass");
        builder.ReadTexture(inputs_[0]);
        break;
    case SubStage::Blur2X:
        builder.SetName("RayBloomBlur2XPass");
        w = qtrW;
        h = qtrH;
        builder.ReadTexture(inputs_[0]);
        break;
    case SubStage::Blur2Y:
        builder.SetName("RayBloomBlur2YPass");
        w = qtrW;
        h = qtrH;
        builder.ReadTexture(inputs_[0]);
        break;
    case SubStage::Blur3X:
        builder.SetName("RayBloomBlur3XPass");
        w = qtrW;
        h = qtrH;
        builder.ReadTexture(inputs_[0]);
        break;
    case SubStage::Blur3Y:
        builder.SetName("RayBloomBlur3YPass");
        w = qtrW;
        h = qtrH;
        builder.ReadTexture(inputs_[0]);
        break;
    case SubStage::StarStreak:
        builder.SetName("RayStarStreakPass");
        w = qtrW;
        h = qtrH;
        builder.ReadTexture(inputs_[0]);
        break;
    case SubStage::GhostGlareComp:
        builder.SetName("RayGhostGlareCompPass");
        for (int k = 0; k < 4; ++k)
            builder.ReadTexture(inputs_[k]);
        break;
    }
    handles_.bloomComp = EnsureColor(builder, outputTarget_, w, h, GraphicsFormat::Rgba16Float);
    builder.UseColorBuffer(handles_.bloomComp, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 0});
}

void RayBloomGlarePass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    const std::uint32_t halfW = scene_.width > 1 ? scene_.width / 2 : 1u;
    const std::uint32_t halfH = scene_.height > 1 ? scene_.height / 2 : 1u;
    const std::uint32_t qtrW = halfW > 1 ? halfW / 2 : 1u;
    const std::uint32_t qtrH = halfH > 1 ? halfH / 2 : 1u;

    RayPassConstants c{};
    switch (stage_) {
    case SubStage::GlareDetect:
        cmd.SetViewport(Viewport{0, 0, halfW, halfH, 0.0f, 1.0f});
        SetViewportConstants(c, halfW, halfH);
        SetVec4(c.param0, scene_.config.bloomThreshold, scene_.config.bloomExposure,
                scene_.config.bloomSoftKnee, 1.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputs_[0]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.GlareDetectMat());
        break;
    case SubStage::Blur1X:
    case SubStage::Blur1Y: {
        cmd.SetViewport(Viewport{0, 0, halfW, halfH, 0.0f, 1.0f});
        SetViewportConstants(c, halfW, halfH);
        SetVec4(c.param0, stage_ == SubStage::Blur1X ? 1.0f / float(halfW) : 0.0f,
                stage_ == SubStage::Blur1Y ? 1.0f / float(halfH) : 0.0f, 0.0f, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputs_[0]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.GaussianBlurMat());
        break;
    }
    case SubStage::Blur2X:
    case SubStage::Blur2Y:
    case SubStage::Blur3X:
    case SubStage::Blur3Y: {
        const bool isX = (stage_ == SubStage::Blur2X || stage_ == SubStage::Blur3X);
        cmd.SetViewport(Viewport{0, 0, qtrW, qtrH, 0.0f, 1.0f});
        SetViewportConstants(c, qtrW, qtrH);
        SetVec4(c.param0, isX ? 1.0f / float(qtrW) : 0.0f, !isX ? 1.0f / float(qtrH) : 0.0f, 0.0f,
                0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputs_[0]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.GaussianBlurMat());
        break;
    }
    case SubStage::StarStreak:
        cmd.SetViewport(Viewport{0, 0, qtrW, qtrH, 0.0f, 1.0f});
        SetViewportConstants(c, qtrW, qtrH);
        SetVec4(c.param0, 2.0f / float(qtrW), 0.0f, scene_.config.bloomStreakAttenuation, 0.0f);
        SetVec4(c.param1, 0.9f, 0.95f, 1.0f, 1.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, context.ResolveSampled(inputs_[0]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.StarStreakMat());
        break;
    case SubStage::GhostGlareComp:
        cmd.SetViewport(Viewport{0, 0, halfW, halfH, 0.0f, 1.0f});
        SetViewportConstants(c, halfW, halfH);
        SetVec4(c.param0, scene_.config.bloomStarStrength, scene_.config.bloomGhostStrength, 0.0f,
                0.0f);
        SetVec4(c.param1, scene_.config.bloomTint[0], scene_.config.bloomTint[1],
                scene_.config.bloomTint[2], 1.0f);
        UploadConstants(cmd, c);
        for (std::uint32_t k = 0; k < 4; ++k)
            cmd.SetTexture(k, context.ResolveSampled(inputs_[k]));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.GhostGlareCompMat());
        break;
    }
}

void AddRayBloomGlarePasses(RenderGraph& graph, const RayProgramLibrary& lib,
                            const RaySceneInputs& scene, RayGraphHandles& handles,
                            RenderGraphTextureHandle outputTarget) {
    using S = RayBloomGlarePass::SubStage;
    const auto src = handles.shadingMap;
    graph.AddPass<RayBloomGlarePass>("RayGlareDetectionPass", lib, scene, handles, S::GlareDetect,
                                     std::array<RenderGraphTextureHandle, 4>{src});
    const auto glare = handles.bloomComp;
    graph.AddPass<RayBloomGlarePass>("RayBloomBlur1XPass", lib, scene, handles, S::Blur1X,
                                     std::array<RenderGraphTextureHandle, 4>{glare});
    const auto b1x = handles.bloomComp;
    graph.AddPass<RayBloomGlarePass>("RayBloomBlur1YPass", lib, scene, handles, S::Blur1Y,
                                     std::array<RenderGraphTextureHandle, 4>{b1x});
    const auto b1y = handles.bloomComp;

    graph.AddPass<RayBloomGlarePass>("RayBloomBlur2XPass", lib, scene, handles, S::Blur2X,
                                     std::array<RenderGraphTextureHandle, 4>{b1y});
    const auto b2x = handles.bloomComp;
    graph.AddPass<RayBloomGlarePass>("RayBloomBlur2YPass", lib, scene, handles, S::Blur2Y,
                                     std::array<RenderGraphTextureHandle, 4>{b2x});
    const auto b2y = handles.bloomComp;

    graph.AddPass<RayBloomGlarePass>("RayBloomBlur3XPass", lib, scene, handles, S::Blur3X,
                                     std::array<RenderGraphTextureHandle, 4>{b2y});
    const auto b3x = handles.bloomComp;
    graph.AddPass<RayBloomGlarePass>("RayBloomBlur3YPass", lib, scene, handles, S::Blur3Y,
                                     std::array<RenderGraphTextureHandle, 4>{b3x});
    const auto b3y = handles.bloomComp;

    graph.AddPass<RayBloomGlarePass>("RayStarStreakPass", lib, scene, handles, S::StarStreak,
                                     std::array<RenderGraphTextureHandle, 4>{b2y});
    const auto streak = handles.bloomComp;

    graph.AddPass<RayBloomGlarePass>(
        "RayGhostGlareCompPass", lib, scene, handles, S::GhostGlareComp,
        std::array<RenderGraphTextureHandle, 4>{b1y, b2y, b3y, streak}, outputTarget);
}

// ============================================================================
// Pass 18: RayTonemapColorGradingPass (HDR -> TonemapLdr RGBA8 with luma in A)
// ============================================================================

RayTonemapColorGradingPass::RayTonemapColorGradingPass(const RayProgramLibrary& lib,
                                                       const RaySceneInputs& scene,
                                                       RayGraphHandles& handles,
                                                       RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), outputTarget_(outputTarget) {
}

void RayTonemapColorGradingPass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayTonemapColorGradingPass");
    const auto hdrIn = (scene_.config.enableBokehDOF && handles_.bokehOut) ? handles_.bokehOut
                                                                           : handles_.shadingMap;
    builder.ReadTexture(hdrIn);
    builder.ReadTexture(handles_.bloomComp);
    builder.ReadTexture(handles_.eyeAdapt);
    handles_.tonemapLdr = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                      GraphicsFormat::Rgba8Unorm);
    builder.UseColorBuffer(handles_.tonemapLdr, 0, LoadOp::Clear, StoreOp::Store,
                           Color{0, 0, 0, 1});
}

void RayTonemapColorGradingPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    const auto hdrIn = (scene_.config.enableBokehDOF && handles_.bokehOut) ? handles_.bokehOut
                                                                           : handles_.shadingMap;

    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);
    SetVec4(c.param0, scene_.config.exposure,
            scene_.config.enableBloom ? scene_.config.bloomIntensity : 0.0f,
            scene_.config.dispersion, scene_.config.vignette);
    SetVec4(c.param1, scene_.config.contrast, scene_.config.saturation, scene_.config.gamma,
            static_cast<float>(static_cast<int>(scene_.config.tonemapOperator)));
    SetVec4(c.param2, scene_.config.colorTemperatureKelvin, 0.0f, 0.0f, 0.0f);
    SetVec4(c.param3, scene_.config.colorBalance[0], scene_.config.colorBalance[1],
            scene_.config.colorBalance[2], scene_.config.enableEyeAdaptation ? 1.0f : 0.0f);
    UploadConstants(cmd, c);

    cmd.SetTexture(0, context.ResolveSampled(hdrIn));
    cmd.SetTexture(1, context.ResolveSampled(handles_.bloomComp));
    cmd.SetTexture(2, context.ResolveSampled(handles_.eyeAdapt));
    cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.HDRTonemapMat());
}

// ============================================================================
// Pass 19: RayAntiAliasingPass (Off / FXAA / SMAA-style / TAA -> FinalAa RGBA8)
// ============================================================================

RayAntiAliasingPass::RayAntiAliasingPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                         RayGraphHandles& handles,
                                         RenderGraphTextureHandle historyTex,
                                         RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), historyTex_(historyTex),
      outputTarget_(outputTarget) {
}

void RayAntiAliasingPass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayAntiAliasingPass");
    builder.ReadTexture(handles_.tonemapLdr);
    if (historyTex_)
        builder.ReadTexture(historyTex_);
    handles_.finalAa = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                   GraphicsFormat::Rgba8Unorm);
    builder.UseColorBuffer(handles_.finalAa, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
}

void RayAntiAliasingPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);
    SetVec4(c.param0, static_cast<float>(static_cast<int>(scene_.config.aaMode)),
            scene_.config.aaEdgeThreshold, scene_.config.aaEdgeThresholdMin,
            scene_.config.taaBlendWeight);
    SetVec4(c.param1, scene_.taaJitterUv[0], scene_.taaJitterUv[1], 0.0f, 0.0f);
    UploadConstants(cmd, c);
    cmd.SetTexture(0, context.ResolveSampled(handles_.tonemapLdr));
    cmd.SetTexture(1, historyTex_ ? context.ResolveSampled(historyTex_)
                                  : context.ResolveSampled(handles_.tonemapLdr));
    cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.AntiAliasingMat());
}

// ============================================================================
// Pass 19b: True 3-Pass LUT-based SMAA (EdgeDetect -> BlendWeight -> Blend)
// ============================================================================

RaySMAAPass::RaySMAAPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                         RayGraphHandles& handles, SubStage stage,
                         RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), stage_(stage), outputTarget_(outputTarget) {
}

void RaySMAAPass::Setup(RenderGraphPassBuilder& builder) {
    if (stage_ == SubStage::EdgeDetect) {
        builder.SetName("RaySMAAEdgeDetectPass");
        builder.ReadTexture(handles_.tonemapLdr);
        handles_.smaaEdges = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                         GraphicsFormat::Rgba8Unorm);
        builder.UseColorBuffer(handles_.smaaEdges, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else if (stage_ == SubStage::BlendWeight) {
        builder.SetName("RaySMAABlendWeightPass");
        builder.ReadTexture(handles_.smaaEdges);
        handles_.smaaWeights = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                           GraphicsFormat::Rgba8Unorm);
        builder.UseColorBuffer(handles_.smaaWeights, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else {
        builder.SetName("RaySMAANeighborhoodBlendPass");
        builder.ReadTexture(handles_.tonemapLdr);
        builder.ReadTexture(handles_.smaaWeights);
        handles_.finalAa = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                       GraphicsFormat::Rgba8Unorm);
        builder.UseColorBuffer(handles_.finalAa, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 1});
    }
}

void RaySMAAPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    RayPassConstants c{};
    SetViewportConstants(c, scene_.width, scene_.height);
    float edgeThresh = 0.10f;
    float maxSteps = 12.0f;
    switch (scene_.config.aaMode) {
    case RayAntiAliasingMode::SMAALow:
        edgeThresh = 0.15f;
        maxSteps = 6.0f;
        break;
    case RayAntiAliasingMode::SMAAMedium:
        edgeThresh = 0.10f;
        maxSteps = 10.0f;
        break;
    case RayAntiAliasingMode::SMAAHigh:
        edgeThresh = 0.08f;
        maxSteps = 16.0f;
        break;
    case RayAntiAliasingMode::SMAAUltra:
        edgeThresh = 0.05f;
        maxSteps = 24.0f;
        break;
    default:
        break;
    }
    SetVec4(c.param0, edgeThresh, maxSteps, 0.0f, 0.0f);
    UploadConstants(cmd, c);

    if (stage_ == SubStage::EdgeDetect) {
        cmd.SetTexture(0, context.ResolveSampled(handles_.tonemapLdr));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SmaaEdgeMat());
    } else if (stage_ == SubStage::BlendWeight) {
        cmd.SetTexture(0, context.ResolveSampled(handles_.smaaEdges));
        cmd.SetTexture(1, lib_.SmaaAreaTexture());
        cmd.SetTexture(2, lib_.SmaaSearchTexture());
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SmaaWeightMat());
    } else {
        cmd.SetTexture(0, context.ResolveSampled(handles_.tonemapLdr));
        cmd.SetTexture(1, context.ResolveSampled(handles_.smaaWeights));
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.SmaaBlendMat());
    }
}

void AddRaySMAAPasses(RenderGraph& graph, const RayProgramLibrary& lib, const RaySceneInputs& scene,
                      RayGraphHandles& handles, RenderGraphTextureHandle outputTarget) {
    graph.AddPass<RaySMAAPass>("RaySMAAEdgeDetectPass", lib, scene, handles,
                               RaySMAAPass::SubStage::EdgeDetect);
    graph.AddPass<RaySMAAPass>("RaySMAABlendWeightPass", lib, scene, handles,
                               RaySMAAPass::SubStage::BlendWeight);
    graph.AddPass<RaySMAAPass>("RaySMAANeighborhoodBlendPass", lib, scene, handles,
                               RaySMAAPass::SubStage::NeighborhoodBlend, outputTarget);
}

// ============================================================================
// Full 19-Pass Ray-MMD RenderGraph Orchestration (User Layer)
// ============================================================================

bool BuildRayPipelineGraph(RenderGraph& graph, const RayProgramLibrary& lib,
                           const RaySceneInputs& scene, RayGraphHandles& handles,
                           const RayPipelineImports& imports) {
    if (!lib.Ready() || !scene.width || !scene.height)
        return false;

    auto imp = [&](RenderTextureHandle h) -> RenderGraphTextureHandle {
        return h ? graph.ImportTexture(h) : RenderGraphTextureHandle{};
    };

    // TAA and screen.bmp consume the same previous final colour.
    handles.aaHistory = imp(imports.aaHistory);
    // === STAGE 1 (Passes 1 - 8) ===
    if (imports.mainDepth)
        handles.depthMain = imp(imports.mainDepth);
    graph.AddPass<RayForwardBasePass>("RayForwardBasePass", lib, scene, handles,
                                      imp(imports.scnMap));

    std::array<RenderGraphTextureHandle, 4> gOp{}, gAl{};
    for (int i = 0; i < 4; ++i) {
        gOp[i] = imp(imports.gbufferOpaque[i]);
        if (!scene.config.transparentForward)
            gAl[i] = imp(imports.gbufferAlpha[i]);
    }
    if (scene.config.transparentForward) {
        // Hybrid path: the opaque G-Buffer is the only deferred material layer.
        // Transparent draws are shaded by RayTransparentForwardPass later.
        graph.AddPass<RayGBufferOpaquePass>("RayGBufferOpaquePass", lib, scene, handles, gOp);
    } else {
        AddRayGBufferPasses(graph, lib, scene, handles, gOp, gAl);
    }

    const bool hybridAvailable = imports.hybrid && imports.hybrid->HasGeometry() &&
                                 scene.config.hybridRtEnabled &&
                                 graphics::SystemInfo::Current().features.compute;
    const bool useHybridShadow =
        hybridAvailable && scene.config.hybridRtShadows && scene.config.enableShadows;
    const bool useHybridRtao =
        hybridAvailable && scene.config.hybridRtao && scene.config.enableSSDO;
    const bool useHybridSurfelGi = hybridAvailable && scene.config.hybridSurfelGi;
    const bool useHybridSsrPtPre =
        hybridAvailable && scene.config.hybridSsrPtFallback && scene.config.enableSSR;
    if (scene.config.enableSSDO && !useHybridRtao)
        handles.gtaoHistory = imp(imports.gtaoHistory);
    if (useHybridShadow || useHybridRtao || useHybridSurfelGi || useHybridSsrPtPre ||
        handles.gtaoHistory) {
        graph.AddPass<RayMotionVectorPass>("RayMotionVectorPass", lib, scene, handles);
    }

    if (scene.config.enableShadows && !useHybridShadow) {
        for (std::uint32_t c = 0; c < 4; ++c)
            graph.AddPass<RayPSSMCascadePass>("RayPSSMCascade" + std::to_string(c), lib, scene,
                                              handles, c, imp(imports.pssm[c]));
    }

    // Screen-space AO reads material visibility from GBuffer4. Only redraw the dedicated
    // mask when a caller explicitly requests that diagnostic output.
    if (imports.ssaoVisibility && scene.config.enableSSDO && !useHybridRtao) {
        graph.AddPass<RaySSAOVisibilityPass>("RaySSAOVisibilityPass", lib, scene, handles,
                                             imp(imports.ssaoVisibility));
    }

    graph.AddPass<RayIBLProbePass>("RayIBLProbePass", lib, scene, handles, false,
                                   imp(imports.envLight));
    if (!scene.config.transparentForward)
        graph.AddPass<RayIBLProbePass>("RayIBLProbeAlphaPass", lib, scene, handles, true);

    // Optional spot/point shadow map for the primary shadow-casting analytic light
    const RayAnalyticLight* shadowCasterLight = nullptr;
    if (!scene.extraLights.empty()) {
        for (const auto& l : scene.extraLights) {
            if (l.enabled && l.castShadow && l.intensity > 0.0f) {
                shadowCasterLight = &l;
                break;
            }
        }
    } else {
        for (const auto& l : scene.config.lights) {
            if (l.enabled && l.castShadow && l.intensity > 0.0f) {
                shadowCasterLight = &l;
                break;
            }
        }
    }
    if (shadowCasterLight) {
        graph.AddPass<RayLightShadowPass>("RayLightShadowPass", lib, scene, handles,
                                          *shadowCasterLight);
    }

    graph.AddPass<RayMultiLightPass>("RayMultiLightPass", lib, scene, handles, false,
                                     imp(imports.lightDiff), imp(imports.lightSpec));
    if (!scene.config.transparentForward)
        graph.AddPass<RayMultiLightPass>("RayMultiLightAlphaPass", lib, scene, handles, true);

    if (scene.config.enableFog) {
        graph.AddPass<RayVolumetricFogPass>("RayVolumetricFogPass", lib, scene, handles,
                                            imp(imports.fogMap));
    } else {
        auto clr = graph.AddPass("RayFogClear");
        handles.fogMap = clr.CreateTransientTexture(
            ColorDesc(scene.width, scene.height, GraphicsFormat::Rgba16Float));
        clr.UseColorBuffer(handles.fogMap, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 0});
    }

    if (scene.config.enableOutline) {
        graph.AddPass<RayOutlinePass>("RayOutlinePass", lib, scene, handles,
                                      imp(imports.outlineMap));
    }

    // === STAGE 2 (Passes 9 - 14) ===
    // Depth-tested coverage is also needed when projecting caustic receivers.
    const bool glass = scene.config.transparentForward && hybridAvailable &&
                       std::any_of(scene.draws.begin(), scene.draws.end(), [](const auto& draw) {
                           return draw.cameraVisible && draw.transparent && !draw.additive &&
                                  draw.mesh && draw.material.shadingModel == RayShadingModel::Glass;
                       });
    if (glass)
        graph.AddPass<RayTransparentForwardPass>("RayGlassMaskPass", lib, scene, handles,
                                                 RenderGraphTextureHandle{}, true);
    if (useHybridShadow || useHybridRtao) {
        if (!AddRayHybridShadowAoPasses(graph, *imports.hybrid, scene, handles, useHybridShadow,
                                        useHybridRtao))
            return false;
    }
    if (useHybridSurfelGi) {
        if (!AddRayHybridSurfelGiPasses(graph, *imports.hybrid, scene, handles))
            return false;
    }

    if (!useHybridShadow) {
        if (scene.config.enableShadows) {
            AddRaySunShadowPasses(graph, lib, scene, handles, imp(imports.shadowMap));
        } else {
            auto clr = graph.AddPass("RayShadowDefaultWhite");
            handles.shadowMap = clr.CreateTransientTexture(
                ColorDesc(scene.width, scene.height, GraphicsFormat::R8Unorm));
            clr.UseColorBuffer(handles.shadowMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{1, 1, 1, 1});
        }
    }

    if (!useHybridRtao) {
        if (scene.config.enableSSDO) {
            AddRayGTAOPasses(graph, lib, scene, handles, imp(imports.ssdoMap));
        } else {
            auto clr = graph.AddPass("RayAODefaultNeutral");
            handles.ssdoMap = clr.CreateTransientTexture(
                ColorDesc(scene.width, scene.height, GraphicsFormat::Rgba8Unorm));
            clr.UseColorBuffer(handles.ssdoMap, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0.5f, 0.5f, 1.0f, 1.0f});
        }
    }

    graph.AddPass<RayDeferredOpaquePass>("RayDeferredOpaquePass", lib, scene, handles,
                                         imp(imports.shadingTemp), imp(imports.shadingSpec));

    if (scene.config.enableSSSS) {
        AddRaySSSSPasses(graph, lib, scene, handles, imp(imports.ssssOut));
    }

    if (scene.config.transparentForward) {
        if (glass &&
            !AddRayHybridGlassPass(graph, *imports.hybrid, scene, handles, useHybridSurfelGi))
            return false;
        AddRayTransparentPasses(graph, lib, scene, handles, imp(imports.deferredTransparentOut));
    } else {
        AddRayDeferredTransparentPasses(graph, lib, scene, handles,
                                        imp(imports.deferredTransparentOut));
    }

    const bool useHybridSsrPt =
        hybridAvailable && scene.config.hybridSsrPtFallback && scene.config.enableSSR;
    if (scene.config.enableSSR) {
        if (useHybridSsrPt) {
            const auto baseShading = handles.shadingAfterTransparent
                                         ? handles.shadingAfterTransparent
                                         : handles.shadingMap;
            handles.shadingAfterTransparent = baseShading;
            // The cone tests opaque depth. Reusing foreground glass radiance
            // at the wall behind it duplicates the silhouette in reflections.
            const auto traceInput = handles.glassMask ? handles.shadingTemp : baseShading;
            graph.AddPass<RaySSRPass>("RaySSRConeTracePass", lib, scene, handles,
                                      RaySSRPass::SubStage::ConeTrace, traceInput,
                                      RenderGraphTextureHandle{}, RenderGraphTextureHandle{}, true);
            const auto ssrRaw = handles.shadingAfterSSR;
            if (!AddRayHybridSsrPtPasses(graph, *imports.hybrid, scene, handles, ssrRaw,
                                         useHybridSurfelGi))
                return false;
            graph.AddPass<RaySSRPass>("RaySSRCombinePass", lib, scene, handles,
                                      RaySSRPass::SubStage::Combine, ssrRaw,
                                      RenderGraphTextureHandle{}, imp(imports.ssrOut), true);
        } else {
            AddRaySSRPasses(graph, lib, scene, handles, imp(imports.ssrOut));
        }
    }

    // === STAGE 3 (Passes 15 - 19) ===
    if (scene.config.enableBokehDOF || imports.bokehOut) {
        AddRayBokehDOFPasses(graph, lib, scene, handles, imp(imports.bokehOut));
    }

    if (scene.config.enableEyeAdaptation || imports.eyeAdaptOut) {
        AddRayEyeAdaptationPasses(graph, lib, scene, handles, imp(imports.eyeAdaptPrev),
                                  imp(imports.eyeAdaptOut));
    } else {
        auto clr = graph.AddPass("RayEyeAdaptDefault");
        handles.eyeAdapt = clr.CreateTransientTexture(ColorDesc(1, 1, GraphicsFormat::R32Float));
        clr.UseColorBuffer(handles.eyeAdapt, 0, LoadOp::Clear, StoreOp::Store, Color{1, 1, 1, 1});
    }

    if (scene.config.enableBloom) {
        AddRayBloomGlarePasses(graph, lib, scene, handles, imp(imports.bloomComp));
    } else {
        const std::uint32_t hw = scene.width > 1 ? scene.width / 2 : 1u;
        const std::uint32_t hh = scene.height > 1 ? scene.height / 2 : 1u;
        auto clr = graph.AddPass("RayBloomDefaultBlack");
        handles.bloomComp =
            clr.CreateTransientTexture(ColorDesc(hw, hh, GraphicsFormat::Rgba16Float));
        clr.UseColorBuffer(handles.bloomComp, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 0});
    }

    graph.AddPass<RayTonemapColorGradingPass>("RayTonemapColorGradingPass", lib, scene, handles,
                                              imp(imports.tonemapLdr));

    const bool isSmaa = scene.config.aaMode == RayAntiAliasingMode::SMAALow ||
                        scene.config.aaMode == RayAntiAliasingMode::SMAAMedium ||
                        scene.config.aaMode == RayAntiAliasingMode::SMAAHigh ||
                        scene.config.aaMode == RayAntiAliasingMode::SMAAUltra;
    if (isSmaa) {
        AddRaySMAAPasses(graph, lib, scene, handles, imp(imports.finalOutput));
    } else {
        graph.AddPass<RayAntiAliasingPass>("RayAntiAliasingPass", lib, scene, handles,
                                           handles.aaHistory, imp(imports.finalOutput));
    }

    if (handles.gtaoHistory) {
        const char* name =
            scene.config.useCortao ? "RayCORTAOHistoryStorePass" : "RayGTAOHistoryStorePass";
        graph.AddPass<RayGTAOPass>(name, lib, scene, handles, RayGTAOPass::SubStage::Store,
                                   handles.ssdoMap);
    }
    graph.SetFinalOutput(handles.finalAa);
    return true;
}

} // namespace mikudancestudio::ray
