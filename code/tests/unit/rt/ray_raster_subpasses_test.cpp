// Capture the transient raster outputs between the 19 scene-level checkpoints.
#include "ray_stage_oracle.hpp"

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;
using namespace mikudancestudio::ray::test_util;

namespace {

constexpr unsigned Width = 128, Height = 96;

// The skin marker writes only stencil. Resolve stencil == 1 into a color
// attachment, then compare it to the unblurred skin-depth alpha channel.
bool CheckSkinStencil(GraphicsHost& host, const RayProgramLibrary& lib,
                      const RaySceneInputs& scene) {
    std::string reason;
    RenderGraph graph(host);
    RayGraphHandles h;
    if (!graph.Begin(reason))
        throw std::runtime_error(reason);
    graph.AddPass<RayForwardBasePass>("base", lib, scene, h);
    AddRayGBufferPasses(graph, lib, scene, h);
    for (unsigned i = 0; i < 4; ++i)
        graph.AddPass<RayPSSMCascadePass>("shadow", lib, scene, h, i);
    graph.AddPass<RaySSAOVisibilityPass>("visibility", lib, scene, h);
    graph.AddPass<RayIBLProbePass>("probe", lib, scene, h, false);
    graph.AddPass<RayMultiLightPass>("lights", lib, scene, h, false);
    AddRaySunShadowPasses(graph, lib, scene, h);
    AddRayGTAOPasses(graph, lib, scene, h);
    graph.AddPass<RayDeferredOpaquePass>("irradiance", lib, scene, h);
    const auto input = visual::Snapshot(graph, lib, h.shadingTemp, Width, Height);
    graph.AddPass<RaySSSSPass>("mark", lib, scene, h, RaySSSSPass::SubStage::StencilMark,
                               h.shadingTemp);
    MaterialDesc material;
    material.raster.depthTest = false;
    material.raster.depthWrite = false;
    material.raster.alphaBlend = false;
    material.raster.cull = CullMode::None;
    material.raster.stencilEnable = true;
    material.raster.stencilCompare = CompareOp::Equal;
    material.raster.stencilRef = 1;
    auto mask = Graphics::CreateMaterial(material, reason);
    auto quad = UploadMesh(MakeQuad(1, 1, false), reason);
    if (!mask || !quad)
        throw std::runtime_error("stencil probe: " + reason);
    auto target =
        graph.CreatePersistentTexture(TargetDesc(Width, Height, GraphicsFormat::Rgba8Unorm));
    auto probe = graph.AddPass("read skin stencil");
    probe.UseDepthBuffer(h.depthMain, LoadOp::Load, StoreOp::Store, 1, 0);
    probe.UseColorBuffer(target, 0, LoadOp::Clear, StoreOp::Store, {0, 0, 0, 1});
    probe.SetRenderFunc([&](RenderGraphContext& ctx) {
        auto& cmd = ctx.Commands();
        cmd.SetViewport({0, 0, Width, Height, 0, 1});
        cmd.SetTexture(0, lib.WhiteTexture());
        cmd.DrawMesh(quad, RayIdentityMatrix(), mask);
    });
    graph.SetFinalOutput(target);
    RenderTargetReadback src, dst;
    if (!graph.End(reason) || !graph.Execute(nullptr, &reason) ||
        !host.ReadTarget(input, src, reason) ||
        !host.ReadTarget(graph.ExportTexture(target), dst, reason))
        throw std::runtime_error("stencil readback: " + reason);
    Graphics::Destroy(mask);
    Graphics::Destroy(quad);
    auto expected = visual::Decode(src);
    std::size_t skin = 0;
    for (auto& p : expected) {
        const float bit = p[3] >= 1.e-4f ? 1.f : 0.f;
        if (bit > 0)
            ++skin;
        p = {bit, bit, bit, 1};
    }
    if (!skin || skin == expected.size())
        throw std::runtime_error("stencil fixture needs both skin and non-skin pixels");
    return visual::Compare("filtering/skin_stencil", Width, expected, visual::Decode(dst), 0, 0);
}

int Run(const std::string& mode) {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(Width, Height, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("[SKIP] Vulkan unavailable: %s\n", reason.c_str());
        return 77;
    }
    GraphicsHost::BindScope bind(*host);
    RayProgramLibrary lib;
    if (!lib.Initialize(reason))
        throw std::runtime_error(reason);
    auto sphere = UploadMesh(MakeSphere(2.2f, 16, 24), reason);
    auto ground = UploadMesh(MakeQuad(10.f, 10.f, true), reason);
    auto glass = UploadMesh(MakeQuad(1.4f, 1.8f, false), reason);
    if (!sphere || !ground || !glass)
        throw std::runtime_error("mesh upload failed: " + reason);
    auto scene = MakeOracleScene(Width, Height, sphere, ground, glass, lib);
    scene.config.transparentForward = false;
    scene.lightShadowMapSize = 128;
    auto& spot = scene.extraLights.front();
    spot.type = RayLightType::Spot;
    spot.worldPosition = {-2, 3.5f, -3.5f};
    spot.worldDirection = {0.3f, -0.5f, 0.8f};
    spot.castShadow = true;

    // Captures keep render targets alive. Batch by producer to respect
    // the 64-target limit of a single native frame.
    bool passed = CheckSkinStencil(*host, lib, scene);
    enum class Batch {
        Lighting,
        Filtering,
        Shading,
        Post,
        Bloom
    };
    for (auto batch :
         {Batch::Lighting, Batch::Filtering, Batch::Shading, Batch::Post, Batch::Bloom}) {
        scene.config.enableBloom = false;
        scene.config.enableSSR = false;
        scene.config.enableSSSS = batch == Batch::Shading;
        scene.config.aaMode =
            batch == Batch::Lighting ? RayAntiAliasingMode::SMAAHigh : RayAntiAliasingMode::Off;
        RenderGraph graph(*host);
        RayGraphHandles sceneTargets;
        if (!graph.Begin(reason) || !BuildRayPipelineGraph(graph, lib, scene, sceneTargets, {}))
            throw std::runtime_error("raster fixture setup: " + reason);

        std::vector<visual::StageOutput> outputs;
        auto capture = [&](const char* name, RenderGraphTextureHandle texture, unsigned w = Width,
                           unsigned h = Height) {
            if (!texture)
                throw std::runtime_error(std::string("missing ") + name);
            const auto snapshot = visual::Snapshot(graph, lib, texture, w, h);
            outputs.push_back({name, name, snapshot, GraphicsFormat::Rgba16Float});
        };
        // Replay intermediate steps on copies. Production passes retain
        // their original handle references until Execute().
        auto h = sceneTargets;
        auto forward = sceneTargets;
        auto forwardScene = scene;
        const char* group = nullptr;
        if (batch == Batch::Lighting) {
            group = "lighting";
            capture("gbuffer6", sceneTargets.gbufferAlpha[1]);
            capture("gbuffer7", sceneTargets.gbufferAlpha[2]);
            capture("pssm2", sceneTargets.pssm[1], 128, 128);
            capture("pssm3", sceneTargets.pssm[2], 128, 128);
            capture("pssm4", sceneTargets.pssm[3], 128, 128);
            capture("ibl_alpha", sceneTargets.envLightAlpha);
            capture("light_alpha", sceneTargets.lightAlpha);
            capture("spot_shadow", sceneTargets.lightShadowMap, 128, 128);
            capture("smaa_edges", sceneTargets.smaaEdges);
            capture("smaa_weights", sceneTargets.smaaWeights);
            capture("smaa_blend", sceneTargets.finalAa);

        } else if (batch == Batch::Filtering) {
            group = "filtering";
            using Shadow = RaySunShadowPass::SubStage;
            graph.AddPass<RaySunShadowPass>("shadow", lib, scene, h, Shadow::Generate);
            capture("shadow_generated", h.shadowMap);
            graph.AddPass<RaySunShadowPass>("blur x", lib, scene, h, Shadow::BlurX, h.shadowMap);
            capture("shadow_x", h.shadowMap);
            h.shadowMap = sceneTargets.shadowMap;

            using Gtao = RayGTAOPass::SubStage;
            graph.AddPass<RayGTAOPass>("gtao", lib, scene, h, Gtao::Compute);
            capture("ssdo_raw", h.ssdoMap);
            graph.AddPass<RayGTAOPass>("blur x", lib, scene, h, Gtao::BlurX, h.ssdoMap);
            capture("ssdo_x", h.ssdoMap);
            h.ssdoMap = sceneTargets.ssdoMap;

            using Skin = RaySSSSPass::SubStage;
            graph.AddPass<RayDeferredOpaquePass>("irradiance", lib, scene, h);
            graph.AddPass<RaySSSSPass>("skin x", lib, scene, h, Skin::BlurX, h.shadingTemp);
            capture("skin_x", h.shadingTemp);
            graph.AddPass<RaySSSSPass>("skin y", lib, scene, h, Skin::BlurY, h.shadingTemp);
            capture("skin_y", h.shadingTemp);
            graph.AddPass<RaySSSSPass>("skin albedo", lib, scene, h, Skin::AlbedoModulate,
                                       RenderGraphTextureHandle{}, h.shadingTemp);
            capture("skin_albedo", h.shadingTemp);
        } else if (batch == Batch::Shading) {
            group = "shading";
            graph.AddPass<RayDeferredTransparentPass>("transparent", lib, scene, h);
            capture("transparent_deferred", h.shadingMap);

            forwardScene.config.transparentForward = true;
            graph.AddPass<RayTransparentForwardPass>("forward", lib, forwardScene, forward);
            capture("transparent_forward", forward.transparentColor);
            graph.AddPass<RayTransparentCompositePass>("composite", lib, forwardScene, forward);
            capture("transparent_composite", forward.shadingMap);

            using Ssr = RaySSRPass::SubStage;
            graph.AddPass<RaySSRPass>("trace", lib, scene, h, Ssr::ConeTrace,
                                      h.shadingAfterTransparent);
            capture("ssr_trace", h.shadingAfterSSR);
            graph.AddPass<RaySSRPass>("blur x", lib, scene, h, Ssr::BlurX, h.shadingAfterSSR);
            capture("ssr_x", h.shadingAfterSSR, Width / 2, Height / 2);
            graph.AddPass<RaySSRPass>("blur y", lib, scene, h, Ssr::BlurY, h.shadingAfterSSR);
            capture("ssr_y", h.shadingAfterSSR, Width / 2, Height / 2);

        } else if (batch == Batch::Post) {
            group = "post";
            using Bokeh = RayBokehDOFPass::SubStage;
            graph.AddPass<RayBokehDOFPass>("coc", lib, scene, h, Bokeh::CoC,
                                           sceneTargets.shadingMap);
            capture("bokeh_coc", h.bokehOut);
            graph.AddPass<RayBokehDOFPass>("hex blur", lib, scene, h, Bokeh::HexBlur1, h.bokehOut);
            capture("bokeh_hex0", h.bokehOut);
            capture("bokeh_hex1", h.shadingAfterSSR);
            graph.AddPass<RayEyeAdaptationPass>("luminance", lib, scene, h,
                                                RayEyeAdaptationPass::SubStage::LogLuminance,
                                                sceneTargets.shadingMap);
            capture("log_luminance", h.eyeAdapt, 16, 16);

        } else {
            group = "bloom";
            using Bloom = RayBloomGlarePass::SubStage;
            auto bloom = [&](const char* name, Bloom stage, RenderGraphTextureHandle source,
                             unsigned scale) {
                graph.AddPass<RayBloomGlarePass>(name, lib, scene, h, stage,
                                                 std::array<RenderGraphTextureHandle, 4>{source});
                capture(name, h.bloomComp, Width / scale, Height / scale);
                return h.bloomComp;
            };
            auto glare = bloom("glare", Bloom::GlareDetect, sceneTargets.shadingMap, 2);
            auto x1 = bloom("bloom_x1", Bloom::Blur1X, glare, 2);
            auto y1 = bloom("bloom_y1", Bloom::Blur1Y, x1, 2);
            auto x2 = bloom("bloom_x2", Bloom::Blur2X, y1, 4);
            auto y2 = bloom("bloom_y2", Bloom::Blur2Y, x2, 4);
            auto x3 = bloom("bloom_x3", Bloom::Blur3X, y2, 4);
            bloom("bloom_y3", Bloom::Blur3Y, x3, 4);
            bloom("star_streak", Bloom::StarStreak, y2, 4);
        }
        {
            auto sink = graph.AddPass("readback output");
            const auto output = graph.CreatePersistentTexture(
                TargetDesc(Width, Height, GraphicsFormat::Rgba8Unorm));
            sink.UseColorBuffer(output, 0, LoadOp::Clear, StoreOp::Store, {0, 0, 0, 1});
            graph.SetFinalOutput(output);
        }
        if (!graph.End(reason) || !graph.Execute(nullptr, &reason))
            throw std::runtime_error(std::string(group) + ": " + reason);
        passed &= visual::CheckStage(*host, group, mode, outputs);
    }
    Graphics::Destroy(sphere);
    Graphics::Destroy(ground);
    Graphics::Destroy(glass);
    lib.Shutdown();
    return passed ? 0 : 1;
}
} // namespace

int main(int argc, char** argv) {
    return visual::RunStage(argc, argv, Run, false);
}
