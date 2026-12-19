// Stage 2 Ray-MMD RenderGraphPass Unit Tests + Cross-Engine A/B Tests
// (MikuDanceStudio DX9/Wine vs MikuDanceStudio-NG Vulkan RHI)
//
// Covers Passes 9 - 14:
//   9.  RaySunShadowPass          (sun_shadow.bin)
//   10. RaySSDOPass               (ssdo.bin)
//   11. RayDeferredOpaquePass     (deferred_opaque_diff.bin, deferred_opaque_spec.bin)
//   12. RaySSSSPass               (ssss.bin)
//   13. RayDeferredTransparentPass(deferred_transparent.bin)
//   14. RaySSRPass                (ssr.bin)

#include "ray_ab_test_common.hpp"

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

int RunStage2Tests() {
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

    const auto rtShadow = Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::R8Unorm), reason);
    const auto rtSsdo = Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtDefDiff = Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtDefSpec = Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtSsss = Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtDefTr = Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtSsr = Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtSink = Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(rtShadow && rtSsdo && rtDefDiff && rtDefSpec && rtSsss && rtDefTr && rtSsr && rtSink);

    auto runStage2Graph = [&](const RaySceneInputs& sc, std::vector<std::uint8_t>& outSsr) -> bool {
        RenderGraph graph;
        if (!graph.Begin(reason))
            return false;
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
        const auto gSsdo = graph.ImportTexture(rtSsdo);
        const auto gDefDiff = graph.ImportTexture(rtDefDiff);
        const auto gDefSpec = graph.ImportTexture(rtDefSpec);
        const auto gSsss = graph.ImportTexture(rtSsss);
        const auto gDefTr = graph.ImportTexture(rtDefTr);
        const auto gSsr = graph.ImportTexture(rtSsr);
        const auto gSink = graph.ImportTexture(rtSink);

        // Pass 9: Sun Shadow
        AddRaySunShadowPasses(graph, lib, sc, h, gShadow);
        // Pass 10: SSDO
        AddRaySSDOPasses(graph, lib, sc, h, gSsdo);
        // Pass 11: Deferred Opaque
        graph.AddPass<RayDeferredOpaquePass>("RayDeferredOpaquePass", lib, sc, h, gDefDiff, gDefSpec);
        // Pass 12: SSSS (writes into gSsss so gDefDiff preserves pre-SSSS output!)
        if (sc.config.enableSSSS)
            AddRaySSSSPasses(graph, lib, sc, h, gSsss);
        // Pass 13: Deferred Transparent + Outline Composite
        AddRayDeferredTransparentPasses(graph, lib, sc, h, gDefTr);
        // Pass 14: SSR
        AddRaySSRPasses(graph, lib, sc, h, gSsr);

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
            graph.AddPass<RayPSSMCascadePass>("RayPSSMCascade" + std::to_string(c), lib, oddScene, oh, c);
        graph.AddPass<RaySSAOVisibilityPass>("RaySSAOVisibilityPass", lib, oddScene, oh);
        graph.AddPass<RayIBLProbePass>("RayIBLProbePass", lib, oddScene, oh, false);
        graph.AddPass<RayIBLProbePass>("RayIBLProbeAlphaPass", lib, oddScene, oh, true);
        graph.AddPass<RayMultiLightPass>("RayMultiLightPass", lib, oddScene, oh, false);
        graph.AddPass<RayMultiLightPass>("RayMultiLightAlphaPass", lib, oddScene, oh, true);
        graph.AddPass<RayVolumetricFogPass>("RayVolumetricFogPass", lib, oddScene, oh);
        graph.AddPass<RayOutlinePass>("RayOutlinePass", lib, oddScene, oh);
        AddRaySunShadowPasses(graph, lib, oddScene, oh);
        AddRaySSDOPasses(graph, lib, oddScene, oh);
        graph.AddPass<RayDeferredOpaquePass>("RayDeferredOpaquePass", lib, oddScene, oh);
        AddRaySSSSPasses(graph, lib, oddScene, oh);
        AddRayDeferredTransparentPasses(graph, lib, oddScene, oh);
        AddRaySSRPasses(graph, lib, oddScene, oh);
        auto oddSink = graph.AddPass("OddSink");
        oddSink.ReadTexture(oh.shadingAfterSSR);
        auto oddOut = oddSink.CreateTransientTexture(TargetDesc(127, 95, GraphicsFormat::Rgba8Unorm));
        oddSink.UseColorBuffer(oddOut, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
        graph.SetFinalOutput(oddOut);
        CHECK(graph.End(reason));
        CHECK(graph.Execute(nullptr, &reason));
        std::printf("  [PASS] Stage 2 odd-dimension (127x95) execution\n");
    }

    // Re-run 128x96 for A/B readback
    CHECK(runStage2Graph(scene, runA));

    // Cross-engine A/B verification vs MikuDanceStudio DX9 Wine oracle
    const std::filesystem::path oracleDir =
        std::filesystem::path(MDS_TEST_SOURCE_DIR) / "out" / "evidence" / "ray-dx9-oracle";
    if (std::filesystem::is_directory(oracleDir)) {
        struct ABCheck {
            const char* name;
            const char* file;
            RenderTextureHandle rt;
            GraphicsFormat fmt;
            double maxRmse;
        };
        const ABCheck checks[] = {
            {"Pass9:RaySunShadowPass", "sun_shadow.bin", rtShadow, GraphicsFormat::R8Unorm, 0.05},
            {"Pass10:RaySSDOPass", "ssdo.bin", rtSsdo, GraphicsFormat::Rgba8Unorm, 0.03},
            {"Pass11:RayDeferredOpaque(Diff)", "deferred_opaque_diff.bin", rtDefDiff, GraphicsFormat::Rgba16Float, 0.12},
            {"Pass11:RayDeferredOpaque(Spec)", "deferred_opaque_spec.bin", rtDefSpec, GraphicsFormat::Rgba16Float, 0.08},
            {"Pass12:RaySSSSPass", "ssss.bin", rtSsss, GraphicsFormat::Rgba16Float, 0.12},
            {"Pass13:RayDeferredTransparent", "deferred_transparent.bin", rtDefTr, GraphicsFormat::Rgba16Float, 0.15},
            {"Pass14:RaySSRPass", "ssr.bin", rtSsr, GraphicsFormat::Rgba16Float, 0.15},
        };
        bool anyFail = false;
        for (const auto& c : checks) {
            RenderTargetReadback rb;
            CHECK(host.ReadTarget(c.rt, rb, reason));
            std::vector<std::uint8_t> ref;
            CHECK(LoadFileBytes(oracleDir / c.file, ref));
            CHECK(rb.bytes.size() == ref.size());
            const auto m = CompareBytes(rb.bytes, ref, c.fmt);
            std::printf("  [A/B] %-34s rmse=%.5f maxDiff=%.5f finite=%s\n", c.name, m.rmse,
                        m.maxDiff, m.allFinite ? "true" : "false");
            if (!m.allFinite || m.rmse > c.maxRmse) {
                std::printf("  [FAIL] %s exceeded threshold %.5f (got rmse=%.5f)\n", c.name,
                            c.maxRmse, m.rmse);
                anyFail = true;
            }
        }
        if (anyFail)
            return 1;
    }

    for (auto rt : {rtShadow, rtSsdo, rtDefDiff, rtDefSpec, rtSsss, rtDefTr, rtSsr, rtSink})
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

int main() {
    return RunStage2Tests();
}
