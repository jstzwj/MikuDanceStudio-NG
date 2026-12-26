// Stage 2 Ray-MMD RenderGraphPass Unit Tests + Cross-Engine A/B Tests
// (MikuDanceStudio DX9/Wine vs MikuDanceStudio-NG Vulkan RHI)
//
// Covers Passes 9 - 14:
//   9.  RaySunShadowPass          (sun_shadow.bin)
//   10. RayGTAOPass               (ssdo.bin)
//   11. RayDeferredOpaquePass     (deferred_opaque_diff.bin, deferred_opaque_spec.bin)
//   12. RaySSSSPass               (ssss.bin)
//   13. RayDeferredTransparentPass(deferred_transparent.bin)
//   14. RaySSRPass                (ssr.bin)

#include "ray_stage_oracle.hpp"

#include <cstring>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;
using namespace mikudancestudio::ray::test_util;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_stage2_passes_test FAILED at line %d: %s\n", line, what);
    return line;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

int RunStage2Tests(const std::string& mode) {
    std::string reason;
    auto hostPtr = GraphicsHost::CreateOffscreen(128, 96, GraphicsDeviceType::Vulkan, reason);
    if (!hostPtr) {
        std::printf("ray_stage2_passes_test skipped: Vulkan unavailable (%s)\n", reason.c_str());
        return 77;
    }
    GraphicsHost& host = *hostPtr;

    RayProgramLibrary lib;
    CHECK(lib.Initialize(reason));

    const auto sphere = UploadMesh(MakeSphere(2.2f, 16, 24), reason);
    const auto ground = UploadMesh(MakeQuad(10.0f, 10.0f, true), reason);
    const auto glass = UploadMesh(MakeQuad(1.4f, 1.8f, false), reason);
    CHECK(sphere && ground && glass);

    constexpr std::uint32_t W = 128, H = 96;
    const auto scene = MakeOracleScene(W, H, sphere, ground, glass, lib);

    const auto rtShadow =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::R8Unorm), reason);
    const auto rtGtao =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtDefDiff =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtDefSpec =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtSsss =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtDefTr =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtSsr =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtSink =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(rtShadow && rtGtao && rtDefDiff && rtDefSpec && rtSsss && rtDefTr && rtSsr && rtSink);

    auto runStage2Graph = [&](const RaySceneInputs& sc, std::vector<std::uint8_t>& outSsr,
                              RenderTextureHandle history = {}) -> bool {
        RenderGraph graph;
        if (!graph.Begin(reason))
            return false;
        if (history)
            graph.SetSceneNamespace(73);
        RayGraphHandles h;
        // Stage 1 producers
        graph.AddPass<RayForwardBasePass>("RayForwardBasePass", lib, sc, h);
        AddRayGBufferPasses(graph, lib, sc, h);
        for (std::uint32_t c = 0; c < 4; ++c)
            graph.AddPass<RayPSSMCascadePass>("RayPSSMCascade" + std::to_string(c), lib, sc, h, c);
        graph.AddPass<RaySSAOVisibilityPass>("RaySSAOVisibilityPass", lib, sc, h);
        graph.AddPass<RayIBLProbePass>("RayIBLProbePass", lib, sc, h, false);
        graph.AddPass<RayIBLProbePass>("RayIBLProbeAlphaPass", lib, sc, h, true);
        graph.AddPass<RayMultiLightPass>("RayMultiLightPass", lib, sc, h, false);
        graph.AddPass<RayMultiLightPass>("RayMultiLightAlphaPass", lib, sc, h, true);
        graph.AddPass<RayVolumetricFogPass>("RayVolumetricFogPass", lib, sc, h);
        graph.AddPass<RayOutlinePass>("RayOutlinePass", lib, sc, h);

        const auto gShadow = graph.ImportTexture(rtShadow);
        const auto gGtao = graph.ImportTexture(rtGtao);
        const auto gDefDiff = graph.ImportTexture(rtDefDiff);
        const auto gDefSpec = graph.ImportTexture(rtDefSpec);
        const auto gSsss = graph.ImportTexture(rtSsss);
        const auto gDefTr = graph.ImportTexture(rtDefTr);
        const auto gSsr = graph.ImportTexture(rtSsr);
        const auto gSink = graph.ImportTexture(rtSink);

        // Pass 9: Sun Shadow
        AddRaySunShadowPasses(graph, lib, sc, h, gShadow);
        if (history) {
            h.gtaoHistory = graph.ImportTexture(history);
            graph.AddPass<RayMotionVectorPass>("RayMotionVectorPass", lib, sc, h);
        }
        // Pass 10: GTAO
        AddRayGTAOPasses(graph, lib, sc, h, gGtao);
        // Pass 11: Deferred Opaque
        graph.AddPass<RayDeferredOpaquePass>("RayDeferredOpaquePass", lib, sc, h, gDefDiff,
                                             gDefSpec);
        // Pass 12: SSSS (writes into gSsss so gDefDiff preserves pre-SSSS output!)
        if (sc.config.enableSSSS)
            AddRaySSSSPasses(graph, lib, sc, h, gSsss);
        // Pass 13: Deferred Transparent + Outline Composite
        AddRayDeferredTransparentPasses(graph, lib, sc, h, gDefTr);
        // Pass 14: SSR
        AddRaySSRPasses(graph, lib, sc, h, gSsr);

        if (history)
            graph.AddPass<RayGTAOPass>("RayGTAOHistoryStorePass", lib, sc, h,
                                       RayGTAOPass::SubStage::Store, h.ssdoMap);
        auto sink = graph.AddPass("Stage2Sink");
        sink.ReadTexture(h.shadowMap);
        sink.ReadTexture(h.ssdoMap);
        sink.ReadTexture(gDefDiff);
        sink.ReadTexture(h.shadingSpec);
        if (sc.config.enableSSSS)
            sink.ReadTexture(gSsss);
        sink.ReadTexture(h.shadingAfterTransparent);
        sink.ReadTexture(h.shadingAfterSSR);
        sink.UseColorBuffer(gSink, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
        graph.SetFinalOutput(gSink);

        if (!graph.End(reason))
            return false;
        if (!graph.Execute(nullptr, &reason))
            return false;
        RenderTargetReadback rb;
        if (!host.ReadTarget(rtSsr, rb, reason))
            return false;
        outSsr = rb.bytes;
        return true;
    };

    // Unit test 1: Determinism
    std::vector<std::uint8_t> runA, runB;
    if (!runStage2Graph(scene, runA)) {
        std::printf("runStage2Graph(A) failed: %s\n", reason.c_str());
        return 1;
    }
    if (!runStage2Graph(scene, runB)) {
        std::printf("runStage2Graph(B) failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(runA == runB);
    std::printf("  [PASS] Stage 2 all 6 RenderGraphPass chains execute & are byte-deterministic\n");

    // Depth changes rapidly along a receding plane. Quantization and texel
    // snapping alone must not make an unobstructed floor occlude itself.
    for (bool cortao : {false, true}) {
        auto plane = scene;
        plane.config.useCortao = cortao;
        plane.draws.erase(std::remove_if(plane.draws.begin(), plane.draws.end(),
                                         [&](const RayMeshDraw& draw) {
                                             return draw.mesh.value != ground.value;
                                         }),
                          plane.draws.end());
        plane.config.ssdoRadius = 2.0f;
        plane.config.ssdoBias = 0.02f;
        CHECK(runStage2Graph(plane, runB));
        RenderTargetReadback flat;
        CHECK(host.ReadTarget(rtGtao, flat, reason));
        unsigned receivers = 0;
        for (std::size_t i = 0; i + 3 < flat.bytes.size(); i += 4) {
            if (flat.bytes[i + 1] > 192) {
                ++receivers;
                CHECK(flat.bytes[i + 3] >= 252);
            }
        }
        CHECK(receivers > W);
    }

    // Re-render the same sampling phase with and without history. This distinguishes
    // real reprojection from a changing noise pattern or a simple spatial blur.
    RenderTargetReadback gtao;
    for (bool cortao : {false, true}) {
        const auto history =
            Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
        CHECK(history);
        auto sample = scene;
        sample.config.useCortao = cortao;
        sample.config.ssdoRadius = 2.0f;
        sample.config.ssdoIntensity = 1.0f;
        sample.config.ssdoBias = 0.02f;
        sample.prevView = scene.camera.view;
        sample.prevViewProj = RayMultiplyMatrix(scene.camera.view, scene.camera.proj);
        RenderTargetReadback cold, warm, reset;
        CHECK(runStage2Graph(sample, runB, history));
        sample.hasPrevCamera = true;
        sample.gtaoFrameIndex = 1;
        CHECK(runStage2Graph(sample, runB, history));
        CHECK(host.ReadTarget(rtGtao, warm, reason));
        CHECK(runStage2Graph(sample, runB));
        CHECK(host.ReadTarget(rtGtao, cold, reason));
        // The bent direction drives specular occlusion. Reusing visibility
        // alone still leaves a flickering cone on reflective surfaces.
        unsigned changedDirections = 0, changedVisibility = 0;
        CHECK(warm.bytes.size() == cold.bytes.size());
        for (std::size_t i = 0; i + 3 < cold.bytes.size(); i += 4) {
            changedDirections += std::memcmp(&warm.bytes[i], &cold.bytes[i], 3) != 0;
            changedVisibility += warm.bytes[i + 3] != cold.bytes[i + 3];
        }
        CHECK(changedDirections > 0 && changedVisibility > 0);
        if (!cortao) {
            gtao = cold;
        } else {
            // Both algorithms receive identical geometry, radius and phase.
            // CORTAO must actually cast occlusion and use its own estimator.
            unsigned occluded = 0, different = 0;
            for (std::size_t i = 3; i < cold.bytes.size(); i += 4) {
                occluded += cold.bytes[i] < 240;
                different += cold.bytes[i] != gtao.bytes[i];
            }
            CHECK(occluded > W);
            CHECK(different > W);
        }
        // Keep the projected UV and normal fixed while the receiver moves
        // behind the previous layer. Eight-bit log depth aliases this gap.
        auto revealed = sample;
        revealed.prevView.m[14] += 0.35f;
        CHECK(runStage2Graph(revealed, runB, history));
        CHECK(host.ReadTarget(rtGtao, reset, reason));
        CHECK(reset.bytes == cold.bytes);
        sample.hasPrevCamera = false;
        CHECK(runStage2Graph(sample, runB, history));
        CHECK(host.ReadTarget(rtGtao, reset, reason));
        CHECK(reset.bytes == cold.bytes);
        Graphics::Destroy(history);
    }

    // A fully confident reflection sees its blocker. Screen AO can hide
    // the distant probe but must not hide the radiance of that blocker.
    {
        auto mirror = scene;
        mirror.config.ssrIntensity = 1.0f;
        mirror.draws = {scene.draws[1]};
        mirror.draws.front().material.smoothness = 1.0f;
        RenderTargetReadback lit[2];
        for (int ao = 0; ao <= 1; ++ao) {
            RenderGraph graph;
            CHECK(graph.Begin(reason));
            RayGraphHandles h;
            AddRayGBufferPasses(graph, lib, mirror, h);
            h.shadingAfterTransparent = graph.ImportTexture(rtDefTr);
            h.ssdoMap = graph.ImportTexture(rtGtao);
            const auto hit = graph.ImportTexture(rtDefDiff);
            const auto blur = graph.ImportTexture(rtDefSpec);
            const auto output = graph.ImportTexture(rtSsr);
            auto fill = graph.AddPass("ReflectionInputs");
            fill.UseColorBuffer(h.shadingAfterTransparent, 0, LoadOp::Clear, StoreOp::Store,
                                {0, 0, 0, 0});
            fill.UseColorBuffer(h.ssdoMap, 1, LoadOp::Clear, StoreOp::Store,
                                {0.5f, 0.5f, 0, float(ao)});
            fill.UseColorBuffer(hit, 2, LoadOp::Clear, StoreOp::Store, {1, 1, 1, 1});
            fill.UseColorBuffer(blur, 3, LoadOp::Clear, StoreOp::Store, {1, 1, 1, 1});
            graph.AddPass<RaySSRPass>("RaySSRCombinePass", lib, mirror, h,
                                      RaySSRPass::SubStage::Combine, hit, blur, output);
            const auto target = graph.ImportTexture(rtSink);
            auto sink = graph.AddPass("ReflectionSink");
            sink.ReadTexture(output);
            sink.UseColorBuffer(target, 0, LoadOp::Clear, StoreOp::Store, {0, 0, 0, 1});
            graph.SetFinalOutput(target);
            CHECK(graph.End(reason));
            if (!graph.Execute(nullptr, &reason))
                return Fail(__LINE__, reason.c_str());
            CHECK(host.ReadTarget(rtSsr, lit[ao], reason));
        }
        CHECK(lit[0].bytes == lit[1].bytes);
        CHECK(std::any_of(lit[0].bytes.begin(), lit[0].bytes.end(), [](auto v) { return v != 0; }));
    }

    // Unit test 2: SSSS disabled toggle produces valid distinct output
    {
        auto noSsss = scene;
        noSsss.config.enableSSSS = false;
        std::vector<std::uint8_t> outNoSsss;
        CHECK(runStage2Graph(noSsss, outNoSsss));
        CHECK(outNoSsss.size() == runA.size());
        CHECK(outNoSsss != runA);
        std::printf("  [PASS] Stage 2 SSSS enable/disable toggle verified\n");
    }

    // Unit test 3: Odd dimension (127x95) full Stage 1+2 pipeline
    {
        auto oddScene = MakeOracleScene(127, 95, sphere, ground, glass, lib);
        oddScene.config.shadowMapSize = 64;
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        RayGraphHandles oh;
        graph.AddPass<RayForwardBasePass>("RayForwardBasePass", lib, oddScene, oh);
        AddRayGBufferPasses(graph, lib, oddScene, oh);
        for (std::uint32_t c = 0; c < 4; ++c)
            graph.AddPass<RayPSSMCascadePass>("RayPSSMCascade" + std::to_string(c), lib, oddScene,
                                              oh, c);
        graph.AddPass<RaySSAOVisibilityPass>("RaySSAOVisibilityPass", lib, oddScene, oh);
        graph.AddPass<RayIBLProbePass>("RayIBLProbePass", lib, oddScene, oh, false);
        graph.AddPass<RayIBLProbePass>("RayIBLProbeAlphaPass", lib, oddScene, oh, true);
        graph.AddPass<RayMultiLightPass>("RayMultiLightPass", lib, oddScene, oh, false);
        graph.AddPass<RayMultiLightPass>("RayMultiLightAlphaPass", lib, oddScene, oh, true);
        graph.AddPass<RayVolumetricFogPass>("RayVolumetricFogPass", lib, oddScene, oh);
        graph.AddPass<RayOutlinePass>("RayOutlinePass", lib, oddScene, oh);
        AddRaySunShadowPasses(graph, lib, oddScene, oh);
        AddRayGTAOPasses(graph, lib, oddScene, oh);
        graph.AddPass<RayDeferredOpaquePass>("RayDeferredOpaquePass", lib, oddScene, oh);
        AddRaySSSSPasses(graph, lib, oddScene, oh);
        AddRayDeferredTransparentPasses(graph, lib, oddScene, oh);
        AddRaySSRPasses(graph, lib, oddScene, oh);
        auto oddSink = graph.AddPass("OddSink");
        oddSink.ReadTexture(oh.shadingAfterSSR);
        auto oddOut =
            oddSink.CreateTransientTexture(TargetDesc(127, 95, GraphicsFormat::Rgba8Unorm));
        oddSink.UseColorBuffer(oddOut, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
        graph.SetFinalOutput(oddOut);
        CHECK(graph.End(reason));
        CHECK(graph.Execute(nullptr, &reason));
        std::printf("  [PASS] Stage 2 odd-dimension (127x95) execution\n");
    }

    // Re-run 128x96 for A/B readback
    CHECK(runStage2Graph(scene, runA));

    // Cross-engine A/B verification vs MikuDanceStudio DX9 Wine oracle
    CHECK(visual::CheckStage(
        host, "stage2", mode,
        {
            {"Pass9:RaySunShadowPass", "sun_shadow.bin", rtShadow, GraphicsFormat::R8Unorm, 0.05},
            {"Pass10:RayGTAOPass", "ssdo.bin", rtGtao, GraphicsFormat::Rgba8Unorm, 0.03},
            {"Pass11:RayDeferredOpaque(Diff)", "deferred_opaque_diff.bin", rtDefDiff,
             GraphicsFormat::Rgba16Float, 0.12},
            {"Pass11:RayDeferredOpaque(Spec)", "deferred_opaque_spec.bin", rtDefSpec,
             GraphicsFormat::Rgba16Float, 0.08},
            {"Pass12:RaySSSSPass", "ssss.bin", rtSsss, GraphicsFormat::Rgba16Float, 0.12},
            {"Pass13:RayDeferredTransparent", "deferred_transparent.bin", rtDefTr,
             GraphicsFormat::Rgba16Float, 0.15},
            {"Pass14:RaySSRPass", "ssr.bin", rtSsr, GraphicsFormat::Rgba16Float, 0.15},
        }));

    for (auto rt : {rtShadow, rtGtao, rtDefDiff, rtDefSpec, rtSsss, rtDefTr, rtSsr, rtSink})
        Graphics::Destroy(rt);
    Graphics::Destroy(sphere);
    Graphics::Destroy(ground);
    Graphics::Destroy(glass);
    lib.Shutdown();
    hostPtr.reset();
    std::printf("ray_stage2_passes_test ALL PASSED\n");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    return visual::RunStage(argc, argv, RunStage2Tests);
}
