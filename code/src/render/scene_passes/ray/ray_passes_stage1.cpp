#include "mikudancestudio/ray_render_passes.hpp"
#include "ray_pass_internal.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace mikudancestudio::ray {

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray::detail;

// ============================================================================
// Pass 1: RayForwardBasePass (ScnMap RGBA16F + DepthMain D24S8)
// ============================================================================

RayForwardBasePass::RayForwardBasePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                       RayGraphHandles& handles,
                                       RenderGraphTextureHandle outputScnMap)
    : lib_(lib), scene_(scene), handles_(handles), outputScnMap_(outputScnMap) {
}

void RayForwardBasePass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayForwardBasePass");
    handles_.scnMap = EnsureColor(builder, outputScnMap_, scene_.width, scene_.height,
                                  GraphicsFormat::Rgba16Float);
    if (!handles_.depthMain)
        handles_.depthMain = builder.CreateTransientTexture(DepthDesc(scene_.width, scene_.height));
    builder.UseColorBuffer(handles_.scnMap, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 0});
    builder.UseDepthBuffer(handles_.depthMain, LoadOp::Clear, StoreOp::Store, 1.0f, 0);
}

void RayForwardBasePass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});

    // 1a. Sky dome background (analytic dome or equirectangular RGBM HDR skybox)
    RayPassConstants skyC{};
    skyC.matAux0 = scene_.camera.viewInverse;
    SetViewportConstants(skyC, scene_.width, scene_.height);
    const auto skyBands = RayForwardSkyColors(scene_);
    SetVec4(skyC.param0, skyBands[0][0], skyBands[0][1], skyBands[0][2],
            scene_.displaySkyLinear ? 1.f : (std::max)(0.f, scene_.config.iblIntensity));
    SetVec4(skyC.param1, skyBands[1][0], skyBands[1][1], skyBands[1][2], 1.0f);
    SetVec4(skyC.param2, skyBands[2][0], skyBands[2][1], skyBands[2][2], 1.0f);
    const float skyMaxRange = scene_.skyboxTexture ? scene_.skyboxMaxRange : 0.0f;
    SetVec4(skyC.param3, skyMaxRange, scene_.config.skyboxRotation,
            scene_.config.SkyboxRadianceScale(), float(scene_.skyboxSourceHeight));
    SetVec4(skyC.param4, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY, 0.0f, 0.0f);
    UploadConstants(cmd, skyC);
    cmd.SetTexture(0, scene_.skyboxTexture ? scene_.skyboxTexture : lib_.WhiteTexture());
    cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.ForwardSkyMat());

    // 1b. Forward base matcap meshes (opaque draws)
    for (const auto& draw : scene_.draws) {
        if (!draw.cameraVisible || draw.transparent || !draw.mesh)
            continue;
        RayPassConstants mc{};
        mc.matWorld = draw.world;
        mc.matView = scene_.camera.view;
        mc.matProj = scene_.camera.proj;
        SetViewportConstants(mc, scene_.width, scene_.height);
        SetVec4(mc.param0, draw.material.albedo[0], draw.material.albedo[1],
                draw.material.albedo[2], draw.material.albedo[3]);
        SetVec4(mc.param1, draw.material.matcapIntensity, 0.0f, 0.0f, 0.0f);
        UploadConstants(cmd, mc);
        cmd.SetTexture(0, draw.albedoTexture ? draw.albedoTexture : lib_.WhiteTexture());
        cmd.SetTexture(1, draw.matcapTexture ? draw.matcapTexture : lib_.CheckerTexture());
        cmd.DrawMesh(draw.mesh, draw.world, lib_.ForwardMeshMat(draw.material.doubleSided));
    }
}

// ============================================================================
// Pass 2: RayGBufferOpaquePass (GB1..4) & RayGBufferAlphaPass (GB5..8)
// ============================================================================

RayGBufferOpaquePass::RayGBufferOpaquePass(const RayProgramLibrary& lib,
                                           const RaySceneInputs& scene, RayGraphHandles& handles,
                                           std::array<RenderGraphTextureHandle, 4> outputs)
    : lib_(lib), scene_(scene), handles_(handles), outputs_(outputs) {
}

void RayGBufferOpaquePass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayGBufferOpaquePass");
    if (handles_.aaHistory && std::any_of(scene_.draws.begin(), scene_.draws.end(),
                                          [](const auto& d) { return d.screenUv[0] > 0.f; }))
        builder.ReadTexture(handles_.aaHistory);
    const GraphicsFormat fmts[4] = {
        GraphicsFormat::Rgba8Unorm,
        GraphicsFormat::Rgba8Unorm,
        GraphicsFormat::Rgba8Unorm,
        GraphicsFormat::Rgba16Float,
    };
    for (std::uint32_t i = 0; i < 4; ++i) {
        handles_.gbufferOpaque[i] =
            EnsureColor(builder, outputs_[i], scene_.width, scene_.height, fmts[i]);
        builder.UseColorBuffer(handles_.gbufferOpaque[i], i, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    }
    if (!handles_.depthMain)
        handles_.depthMain = builder.CreateTransientTexture(DepthDesc(scene_.width, scene_.height));
    builder.UseDepthBuffer(handles_.depthMain, LoadOp::Clear, StoreOp::Store, 1.0f, 0);
}

void RayGBufferOpaquePass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    for (const auto& draw : scene_.draws) {
        if (!draw.cameraVisible || draw.transparent || !draw.mesh)
            continue;
        RayPassConstants c{};
        c.matWorld = draw.world;
        c.matView = scene_.camera.view;
        c.matProj = scene_.camera.proj;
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
                draw.heightTexture ? draw.material.parallaxScale : 0.0f, 0.0f, 0.0f);
        BindSphereMap(cmd, c, draw, lib_.WhiteTexture());
        if (handles_.aaHistory && draw.screenUv[0] > 0.f) {
            std::copy_n(draw.screenUv.data(), 4, c.matAux3.m);
            cmd.SetTexture(0, context.ResolveSampled(handles_.aaHistory));
        } else {
            cmd.SetTexture(0, draw.albedoTexture ? draw.albedoTexture : lib_.WhiteTexture());
        }
        UploadConstants(cmd, c);
        cmd.SetTexture(1, draw.normalTexture ? draw.normalTexture : lib_.FlatNormalTexture());
        cmd.SetTexture(2, draw.roughnessTexture ? draw.roughnessTexture : lib_.WhiteTexture());
        cmd.SetTexture(3, draw.metallicTexture ? draw.metallicTexture : lib_.WhiteTexture());
        cmd.SetTexture(4, draw.aoTexture ? draw.aoTexture : lib_.WhiteTexture());
        cmd.SetTexture(5, draw.emissiveTexture ? draw.emissiveTexture : lib_.WhiteTexture());
        cmd.SetTexture(6, draw.heightTexture ? draw.heightTexture : lib_.WhiteTexture());
        cmd.DrawMesh(draw.mesh, draw.world, lib_.GBufferOpaqueMat(draw.material.doubleSided));
    }
}

RayGBufferAlphaPass::RayGBufferAlphaPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                         RayGraphHandles& handles,
                                         std::array<RenderGraphTextureHandle, 4> outputs)
    : lib_(lib), scene_(scene), handles_(handles), outputs_(outputs) {
}

void RayGBufferAlphaPass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayGBufferAlphaPass");
    const GraphicsFormat fmts[4] = {
        GraphicsFormat::Rgba8Unorm,
        GraphicsFormat::Rgba8Unorm,
        GraphicsFormat::Rgba8Unorm,
        GraphicsFormat::Rgba16Float,
    };
    for (std::uint32_t i = 0; i < 4; ++i) {
        handles_.gbufferAlpha[i] =
            EnsureColor(builder, outputs_[i], scene_.width, scene_.height, fmts[i]);
        builder.UseColorBuffer(handles_.gbufferAlpha[i], i, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    }
    if (!handles_.depthMain) {
        handles_.depthMain = builder.CreateTransientTexture(DepthDesc(scene_.width, scene_.height));
        builder.UseDepthBuffer(handles_.depthMain, LoadOp::Clear, StoreOp::Store, 1.0f, 0);
    } else {
        builder.UseDepthBuffer(handles_.depthMain, LoadOp::Load, StoreOp::Store, 1.0f, 0);
    }
}

void RayGBufferAlphaPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    for (const auto& draw : scene_.draws) {
        if (!draw.cameraVisible || (!draw.transparent && !draw.albedoTexture) || !draw.mesh)
            continue;
        RayPassConstants c{};
        c.matWorld = draw.world;
        c.matView = scene_.camera.view;
        c.matProj = scene_.camera.proj;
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
                draw.heightTexture ? draw.material.parallaxScale : 0.0f, 0.0f, 0.0f);
        BindSphereMap(cmd, c, draw, lib_.WhiteTexture());
        UploadConstants(cmd, c);
        cmd.SetTexture(0, draw.albedoTexture ? draw.albedoTexture : lib_.WhiteTexture());
        cmd.SetTexture(1, draw.normalTexture ? draw.normalTexture : lib_.FlatNormalTexture());
        cmd.SetTexture(2, draw.roughnessTexture ? draw.roughnessTexture : lib_.WhiteTexture());
        cmd.SetTexture(3, draw.metallicTexture ? draw.metallicTexture : lib_.WhiteTexture());
        cmd.SetTexture(4, draw.aoTexture ? draw.aoTexture : lib_.WhiteTexture());
        cmd.SetTexture(5, draw.emissiveTexture ? draw.emissiveTexture : lib_.WhiteTexture());
        cmd.SetTexture(6, draw.heightTexture ? draw.heightTexture : lib_.WhiteTexture());
        cmd.DrawMesh(draw.mesh, draw.world, lib_.GBufferAlphaMat(draw.material.doubleSided));
    }
}

void AddRayGBufferPasses(RenderGraph& graph, const RayProgramLibrary& lib,
                         const RaySceneInputs& scene, RayGraphHandles& handles,
                         std::array<RenderGraphTextureHandle, 4> opaqueOutputs,
                         std::array<RenderGraphTextureHandle, 4> alphaOutputs) {
    graph.AddPass<RayGBufferOpaquePass>("RayGBufferOpaquePass", lib, scene, handles, opaqueOutputs);
    graph.AddPass<RayGBufferAlphaPass>("RayGBufferAlphaPass", lib, scene, handles, alphaOutputs);
}

// ============================================================================
// Pass 3: RayPSSMCascadePass (PSSM1..4 R32F)
// ============================================================================

RayPSSMCascadePass::RayPSSMCascadePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                       RayGraphHandles& handles, std::uint32_t cascadeIndex,
                                       RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles),
      cascadeIndex_(cascadeIndex < 4 ? cascadeIndex : 0), outputTarget_(outputTarget) {
}

void RayPSSMCascadePass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayPSSMCascadePass_" + std::to_string(cascadeIndex_));
    const std::uint32_t res = scene_.config.shadowMapSize;
    handles_.pssm[cascadeIndex_] =
        EnsureColor(builder, outputTarget_, res, res, GraphicsFormat::R32Float);
    // Dedicated depth per cascade pass (or shared transient cleared per cascade)
    if (!handles_.shadowDepth)
        handles_.shadowDepth = builder.CreateTransientTexture(DepthDesc(res, res));
    builder.UseColorBuffer(handles_.pssm[cascadeIndex_], 0, LoadOp::Clear, StoreOp::Store,
                           Color{0, 0, 0, 0});
    builder.UseDepthBuffer(handles_.shadowDepth, LoadOp::Clear, StoreOp::Store, 1.0f, 0);
}

void RayPSSMCascadePass::Execute(RenderGraphContext& context) {
    const std::uint32_t res = scene_.config.shadowMapSize;
    Matrix4x4 lightView{};
    std::array<Matrix4x4, 4> cascProj{};
    std::array<Matrix4x4, 4> cascVP{};
    RayComputeSunCascades(scene_, lightView, cascProj, cascVP);

    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, res, res, 0.0f, 1.0f});
    for (const auto& draw : scene_.draws) {
        const bool ditherTransparent = draw.transparent && scene_.config.shadowAlphaTransparent;
        if ((draw.transparent && !ditherTransparent) || !draw.material.castShadow || !draw.mesh)
            continue;
        RayPassConstants c{};
        c.matWorld = draw.world;
        c.matView = lightView;
        c.matProj = cascProj[cascadeIndex_];
        SetViewportConstants(c, res, res);
        const bool dither = scene_.config.shadowAlphaDither || ditherTransparent;
        SetVec4(c.param0, scene_.shadowNearZ, scene_.shadowFarZ, dither ? 1.0f : 0.0f,
                draw.material.albedo[3]);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, draw.albedoTexture ? draw.albedoTexture : lib_.WhiteTexture());
        cmd.DrawMesh(draw.mesh, draw.world, lib_.PSSMCascadeMat());
    }
}

// ============================================================================
// Pass 4: RaySSAOVisibilityPass (SSAOMap R8Unorm)
// ============================================================================

RaySSAOVisibilityPass::RaySSAOVisibilityPass(const RayProgramLibrary& lib,
                                             const RaySceneInputs& scene, RayGraphHandles& handles,
                                             RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), outputTarget_(outputTarget) {
}

void RaySSAOVisibilityPass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RaySSAOVisibilityPass");
    handles_.ssaoVisibility =
        EnsureColor(builder, outputTarget_, scene_.width, scene_.height, GraphicsFormat::R8Unorm);
    auto depthVis = builder.CreateTransientTexture(DepthDesc(scene_.width, scene_.height));
    builder.UseColorBuffer(handles_.ssaoVisibility, 0, LoadOp::Clear, StoreOp::Store,
                           Color{1, 1, 1, 1});
    builder.UseDepthBuffer(depthVis, LoadOp::Clear, StoreOp::Discard, 1.0f, 0);
}

void RaySSAOVisibilityPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    for (const auto& draw : scene_.draws) {
        if (!draw.cameraVisible || draw.transparent || !draw.mesh)
            continue;
        RayPassConstants c{};
        c.matWorld = draw.world;
        c.matView = scene_.camera.view;
        c.matProj = scene_.camera.proj;
        SetViewportConstants(c, scene_.width, scene_.height);
        SetVec4(c.param0, draw.material.ssaoVisibility, 0.0f, 0.0f, draw.material.albedo[3]);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, draw.albedoTexture ? draw.albedoTexture : lib_.WhiteTexture());
        cmd.DrawMesh(draw.mesh, draw.world, lib_.SSAOVisibilityMat());
    }
}

// ============================================================================
// Pass 5: RayIBLProbePass (EnvLightMap / EnvLightAlphaMap RGBA16F)
// ============================================================================

RayIBLProbePass::RayIBLProbePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                 RayGraphHandles& handles, bool alphaLayer,
                                 RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), alphaLayer_(alphaLayer),
      outputTarget_(outputTarget) {
}

void RayIBLProbePass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName(alphaLayer_ ? "RayIBLProbeAlphaPass" : "RayIBLProbePass");
    const auto& gb = alphaLayer_ ? handles_.gbufferAlpha : handles_.gbufferOpaque;
    for (std::uint32_t i = 0; i < 4; ++i)
        builder.ReadTexture(gb[i]);
    auto out = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                           GraphicsFormat::Rgba16Float);
    if (alphaLayer_)
        handles_.envLightAlpha = out;
    else
        handles_.envLight = out;
    builder.UseColorBuffer(out, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0.5f, 0, 0.5f});
}

void RayIBLProbePass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    const auto& gb = alphaLayer_ ? handles_.gbufferAlpha : handles_.gbufferOpaque;
    for (std::uint32_t i = 0; i < 4; ++i)
        cmd.SetTexture(i, context.ResolveSampled(gb[i]));

    RayPassConstants c{};
    c.matAux0 = scene_.camera.viewInverse;
    SetViewportConstants(c, scene_.width, scene_.height);
    const auto sky = scene_.config.LightingSkyColors();
    SetVec4(c.param0, sky[0][0], sky[0][1], sky[0][2], (std::max)(0.f, scene_.config.iblIntensity));
    SetVec4(c.param1, sky[1][0], sky[1][1], sky[1][2], 0.0f);
    SetVec4(c.param2, sky[2][0], sky[2][1], sky[2][2], 0.0f);
    const float skyMaxRange = scene_.skyboxTexture ? scene_.skyboxMaxRange : 0.0f;
    SetVec4(c.param4, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY, skyMaxRange,
            scene_.config.skyboxRotation);
    SetVec4(c.param5, scene_.config.SkyboxRadianceScale(), float(scene_.skyboxSourceHeight), 0.0f,
            0.0f);
    UploadConstants(cmd, c);
    cmd.SetTexture(4, scene_.skyboxTexture ? scene_.skyboxTexture : lib_.WhiteTexture());
    cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.IBLProbeMat());
}

// ============================================================================
// Pass 6a: Optional RayLightShadowPass (Spot/Point Light Shadow Map R32Float)
// ============================================================================

RayLightShadowPass::RayLightShadowPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                       RayGraphHandles& handles,
                                       std::vector<RayAnalyticLight> casters)
    : lib_(lib), scene_(scene), handles_(handles), casters_(std::move(casters)) {
}

RayLightShadowPass::RayLightShadowPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                       RayGraphHandles& handles, const RayAnalyticLight& light,
                                       RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), casters_{light}, singleProjection_(true),
      outputTarget_(outputTarget) {
}

void RayLightShadowPass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayLightShadowPass");
    std::uint32_t tiles = 0;
    for (const auto& light : casters_)
        tiles += singleProjection_ ? 1u : ShadowFaceCount(light);
    columns_ = (std::max)(1u, static_cast<std::uint32_t>(std::ceil(std::sqrt(tiles))));
    const auto rows = (std::max)(1u, (tiles + columns_ - 1) / columns_);
    const auto requested = scene_.lightShadowMapSize ? scene_.lightShadowMapSize : 512u;
    const auto sz = singleProjection_ ? requested : (std::min)(requested, 4096u / columns_);
    handles_.lightShadowTileSize = singleProjection_ ? 0u : sz;
    handles_.lightShadowMap =
        EnsureColor(builder, outputTarget_, columns_ * sz, rows * sz, GraphicsFormat::R32Float);
    auto depth = builder.CreateTransientTexture(DepthDesc(columns_ * sz, rows * sz));
    builder.UseColorBuffer(handles_.lightShadowMap, 0, LoadOp::Clear, StoreOp::Store,
                           Color{0, 0, 0, 0});
    builder.UseDepthBuffer(depth, LoadOp::Clear, StoreOp::Discard, 1.0f, 0);
}

void RayLightShadowPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    const auto sz = singleProjection_
                        ? (scene_.lightShadowMapSize ? scene_.lightShadowMapSize : 512u)
                        : handles_.lightShadowTileSize;
    std::uint32_t tile = 0;
    for (auto light : casters_) {
        const auto faces = singleProjection_ ? 1u : ShadowFaceCount(light);
        const float farZ = (std::max)(light.range, 2.0f);
        for (std::uint32_t face = 0; face < faces; ++face, ++tile) {
            if (faces == 6) {
                light.worldDirection = {};
                light.worldDirection[face / 2] = face % 2 ? -1.0f : 1.0f;
            }
            Matrix4x4 lView{}, lProj{}, lVP{};
            if (!RayComputeAnalyticLightShadowMatrix(light, lView, lProj, lVP))
                continue;
            cmd.SetViewport(
                Viewport{(tile % columns_) * sz, (tile / columns_) * sz, sz, sz, 0.0f, 1.0f});
            for (const auto& draw : scene_.draws) {
                const bool ditherTransparent =
                    draw.transparent && scene_.config.shadowAlphaTransparent;
                if ((draw.transparent && !ditherTransparent) || !draw.material.castShadow ||
                    !draw.mesh)
                    continue;
                RayPassConstants c{};
                c.matWorld = draw.world;
                c.matView = lView;
                c.matProj = lProj;
                SetViewportConstants(c, sz, sz);
                const bool dither = scene_.config.shadowAlphaDither || ditherTransparent;
                SetVec4(c.param0, 0.25f, farZ, dither ? 1.0f : 0.0f, draw.material.albedo[3]);
                UploadConstants(cmd, c);
                cmd.SetTexture(0, draw.albedoTexture ? draw.albedoTexture : lib_.WhiteTexture());
                cmd.DrawMesh(draw.mesh, draw.world, lib_.PSSMCascadeMat());
            }
        }
    }
}

// ============================================================================
// Pass 6: RayMultiLightPass (LightMap + LightSpecMap / LightAlphaMap RGBA16F)
// ============================================================================

RayMultiLightPass::RayMultiLightPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                     RayGraphHandles& handles, bool alphaLayer,
                                     RenderGraphTextureHandle outputDiffOrAlpha,
                                     RenderGraphTextureHandle outputSpec)
    : lib_(lib), scene_(scene), handles_(handles), alphaLayer_(alphaLayer),
      outputDiffOrAlpha_(outputDiffOrAlpha), outputSpec_(outputSpec) {
}

void RayMultiLightPass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName(alphaLayer_ ? "RayMultiLightAlphaPass" : "RayMultiLightPass");
    const auto& gb = alphaLayer_ ? handles_.gbufferAlpha : handles_.gbufferOpaque;
    for (std::uint32_t i = 0; i < 4; ++i)
        builder.ReadTexture(gb[i]);
    ao_ = handles_.ssdoMap;
    if (ao_ && !handles_.hybridSsdoTex)
        builder.ReadTexture(ao_);
    if (alphaLayer_)
        builder.ReadTexture(handles_.gbufferOpaque[3]);
    if (handles_.lightShadowMap)
        builder.ReadTexture(handles_.lightShadowMap);
    if (!alphaLayer_) {
        handles_.lightDiff = EnsureColor(builder, outputDiffOrAlpha_, scene_.width, scene_.height,
                                         GraphicsFormat::Rgba16Float);
        handles_.lightSpec = EnsureColor(builder, outputSpec_, scene_.width, scene_.height,
                                         GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(handles_.lightDiff, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
        builder.UseColorBuffer(handles_.lightSpec, 1, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    } else {
        handles_.lightAlpha = EnsureColor(builder, outputDiffOrAlpha_, scene_.width, scene_.height,
                                          GraphicsFormat::Rgba16Float);
        builder.UseColorBuffer(handles_.lightAlpha, 0, LoadOp::Clear, StoreOp::Store,
                               Color{0, 0, 0, 0});
    }
}

void RayMultiLightPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    const auto& gb = alphaLayer_ ? handles_.gbufferAlpha : handles_.gbufferOpaque;
    for (std::uint32_t i = 0; i < 4; ++i)
        cmd.SetTexture(i, context.ResolveSampled(gb[i]));

    BindVisibility(context, 4, ao_, handles_.hybridSsdoTex, lib_.WhiteTexture());
    if (alphaLayer_)
        cmd.SetTexture(7, context.ResolveSampled(handles_.gbufferOpaque[3]));
    cmd.SetTexture(15, lib_.LtcTable());
    const auto mat = alphaLayer_ ? lib_.MultiLightAlphaMat() : lib_.MultiLightOpaqueMat();
    ForEachActiveLight(scene_, [&](const auto& l, std::size_t index, std::uint32_t tile) {
        const auto ies = index < scene_.lightIesTextures.size() ? scene_.lightIesTextures[index]
                                                                : TextureHandle{};
        const auto posV = RayTransformPoint(l.worldPosition, scene_.camera.view);
        const auto dirV = RayNormalize3(RayTransformDir(l.worldDirection, scene_.camera.view));
        RayPassConstants c{};
        c.matAux0 = scene_.camera.viewInverse;
        const auto size = handles_.lightShadowTileSize;
        const bool useLightShadow = handles_.lightShadowMap && l.castShadow && (size || !tile);
        SetViewportConstants(c, scene_.width, scene_.height);
        SetVec4(c.param0, posV[0], posV[1], posV[2], l.range);
        SetVec4(c.param1, l.color[0] * l.intensity, l.color[1] * l.intensity,
                l.color[2] * l.intensity, static_cast<float>(static_cast<int>(l.type)));
        SetVec4(c.param2, dirV[0], dirV[1], dirV[2], l.outerConeCos);
        SetVec4(c.param3, l.areaRadius, l.rectHalfHeight, l.innerConeCos, l.iesStrength);
        SetVec4(c.param4, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY, float(tile), 0.0f);
        SetVec4(c.param5, useLightShadow ? 1.0f : 0.0f, ies ? 1.0f : 0.0f, l.shadowBias,
                float(size));
        UploadConstants(cmd, c);
        if (useLightShadow)
            cmd.SetTexture(5, context.ResolveSampled(handles_.lightShadowMap));
        else
            cmd.SetTexture(5, lib_.WhiteTexture());
        cmd.SetTexture(6, ies ? ies : lib_.WhiteTexture());
        cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), mat);
    });
}

// ============================================================================
// Pass 7: RayVolumetricFogPass (FogMap RGBA16F)
// ============================================================================

RayVolumetricFogPass::RayVolumetricFogPass(const RayProgramLibrary& lib,
                                           const RaySceneInputs& scene, RayGraphHandles& handles,
                                           RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), outputTarget_(outputTarget) {
}

void RayVolumetricFogPass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayVolumetricFogPass");
    builder.ReadTexture(handles_.gbufferOpaque[3]);
    handles_.fogMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                  GraphicsFormat::Rgba16Float);
    builder.UseColorBuffer(handles_.fogMap, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 0});
}

void RayVolumetricFogPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    cmd.SetTexture(0, context.ResolveSampled(handles_.gbufferOpaque[3]));

    const auto sunDirW = RayNormalize3(scene_.config.sunDirection);
    RayPassConstants c{};
    c.matAux0 = scene_.camera.viewInverse;
    SetViewportConstants(c, scene_.width, scene_.height);
    SetVec4(c.param0, scene_.config.fogDensity, scene_.config.fogHeightFalloff,
            scene_.config.fogBaseHeight, scene_.config.fogMaxDistance);
    SetVec4(c.param1, scene_.config.fogColor[0], scene_.config.fogColor[1],
            scene_.config.fogColor[2], scene_.config.fogMieStrength);
    SetVec4(c.param2, sunDirW[0], sunDirW[1], sunDirW[2], scene_.config.fogMieG);
    SetVec4(c.param3, scene_.camera.tanHalfFovX, scene_.camera.tanHalfFovY, 0.0f, 0.0f);
    UploadConstants(cmd, c);
    cmd.DrawMesh(lib_.FullscreenMesh(), RayIdentityMatrix(), lib_.VolumetricFogMat());
}

// ============================================================================
// Pass 8: RayOutlinePass (OutlineMap RGBA8)
// ============================================================================

RayOutlinePass::RayOutlinePass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                               RayGraphHandles& handles, RenderGraphTextureHandle outputTarget)
    : lib_(lib), scene_(scene), handles_(handles), outputTarget_(outputTarget) {
}

void RayOutlinePass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayOutlinePass");
    handles_.outlineMap = EnsureColor(builder, outputTarget_, scene_.width, scene_.height,
                                      GraphicsFormat::Rgba8Unorm);
    builder.UseColorBuffer(handles_.outlineMap, 0, LoadOp::Clear, StoreOp::Store,
                           Color{0, 0, 0, 0});
    if (!handles_.depthMain) {
        handles_.depthMain = builder.CreateTransientTexture(DepthDesc(scene_.width, scene_.height));
        builder.UseDepthBuffer(handles_.depthMain, LoadOp::Clear, StoreOp::Store, 1.0f, 0);
    } else {
        builder.UseDepthBuffer(handles_.depthMain, LoadOp::Load, StoreOp::Store, 1.0f, 0);
    }
}

void RayOutlinePass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    for (const auto& draw : scene_.draws) {
        if (draw.transparent || !draw.material.drawOutline || !draw.mesh)
            continue;
        // A pre-expanded MMD edge mesh already contains the exact vertex
        // offsets (including PMX per-vertex scales); otherwise extrude the
        // regular mesh by the material width.
        const auto mesh = draw.outlineMesh ? draw.outlineMesh : draw.mesh;
        const float extrusion = draw.outlineMesh ? 0.0f : draw.material.outlineWidth;
        RayPassConstants c{};
        c.matWorld = draw.world;
        c.matView = scene_.camera.view;
        c.matProj = scene_.camera.proj;
        SetViewportConstants(c, scene_.width, scene_.height);
        SetVec4(c.param0, draw.material.outlineColor[0], draw.material.outlineColor[1],
                draw.material.outlineColor[2], extrusion);
        SetVec4(c.param1, draw.material.outlineOpacity, 0.0f, 0.0f, 0.0f);
        UploadConstants(cmd, c);
        cmd.DrawMesh(mesh, draw.world, lib_.OutlineMat());
    }
}

// ============================================================================
// RayMotionVectorPass (MotionVectorMap RGBA16F: prevUv-currUv, prevViewZ, valid)
// ============================================================================

RayMotionVectorPass::RayMotionVectorPass(const RayProgramLibrary& lib, const RaySceneInputs& scene,
                                         RayGraphHandles& handles)
    : lib_(lib), scene_(scene), handles_(handles) {
}

void RayMotionVectorPass::Setup(RenderGraphPassBuilder& builder) {
    builder.SetName("RayMotionVectorPass");
    handles_.motionVectorMap = builder.CreateTransientTexture(
        ColorDesc(scene_.width, scene_.height, GraphicsFormat::Rgba16Float));
    builder.UseColorBuffer(handles_.motionVectorMap, 0, LoadOp::Clear, StoreOp::Store,
                           Color{0, 0, 0, 0});
    if (!handles_.depthMain) {
        handles_.depthMain = builder.CreateTransientTexture(DepthDesc(scene_.width, scene_.height));
        builder.UseDepthBuffer(handles_.depthMain, LoadOp::Clear, StoreOp::Store, 1.0f, 0);
    } else {
        builder.UseDepthBuffer(handles_.depthMain, LoadOp::Load, StoreOp::Store, 1.0f, 0);
    }
}

void RayMotionVectorPass::Execute(RenderGraphContext& context) {
    auto& cmd = context.Commands();
    cmd.SetViewport(Viewport{0, 0, scene_.width, scene_.height, 0.0f, 1.0f});
    const Matrix4x4 prevView = scene_.hasPrevCamera ? scene_.prevView : scene_.camera.view;
    const Matrix4x4 prevViewProj = scene_.hasPrevCamera
                                       ? scene_.prevViewProj
                                       : RayMultiplyMatrix(scene_.camera.view, scene_.camera.proj);
    for (const auto& draw : scene_.draws) {
        if (!draw.cameraVisible || draw.transparent || !draw.mesh)
            continue;
        const bool useMotionMesh = scene_.hasPrevCamera && bool(draw.motionMesh);
        RayPassConstants c{};
        c.matWorld = draw.world;
        c.matView = scene_.camera.view;
        c.matProj = scene_.camera.proj;
        c.matAux0 = (scene_.hasPrevCamera && draw.hasPrevWorld) ? draw.prevWorld : draw.world;
        c.matAux1 = prevViewProj;
        c.matAux2 = prevView;
        SetViewportConstants(c, scene_.width, scene_.height);
        SetVec4(c.param0, 0.0f, 0.0f, 0.0f, draw.material.albedo[3]);
        SetVec4(c.param5, 0.0f, 0.0f, useMotionMesh ? 1.0f : 0.0f, 0.0f);
        UploadConstants(cmd, c);
        cmd.SetTexture(0, draw.albedoTexture ? draw.albedoTexture : lib_.WhiteTexture());
        cmd.DrawMesh(useMotionMesh ? draw.motionMesh : draw.mesh, draw.world,
                     lib_.MotionVectorMat(draw.material.doubleSided));
    }
}

} // namespace mikudancestudio::ray
