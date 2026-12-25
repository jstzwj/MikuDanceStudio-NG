// M1 Hybrid Real-Time Ray Tracing GPU Tests (D3D11 + D3D12 + Vulkan)
//
// Validates:
//   1. RayConfig hybrid_* parse / clamp / serialize round-trip (all default OFF).
//   2. Full BuildRayPipelineGraph execution with user-layer RenderGraphPass
//      compute/ray-query passes (RayHybridShadowAoPass + RayHybridSvgfTemporalPass
//      + RayHybridSvgfAtrousPass) feeding RayDeferredOpaquePass directly on GPU.
//   3. Physical correctness of RT shadows (occluded under blocker vs sunlit floor),
//      RTAO (occluded cavity/crease vs open floor), and final RGBA8 shading.
//   4. Multi-frame SVGF temporal accumulation + variance reduction vs raw 1-spp.
//   5. Granular per-feature toggling (RT Shadow only with raster SSDO fallback).

#include "mikudancestudio/ray_hybrid_passes.hpp"
#include "ray_ab_test_common.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;
using namespace mikudancestudio::ray::test_util;

namespace {

int Fail(const char* label, int line, const char* what, const std::string& reason = {}) {
    std::printf("ray_hybrid_rt[%s] FAILED at line %d: %s%s%s\n", label, line, what,
                reason.empty() ? "" : " : ", reason.c_str());
    return line;
}

#define CHECK(label, expr)                                                                         \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(label, __LINE__, #expr, reason);                                           \
    } while (false)

int TestRayConfigRoundTrip() {
    std::string reason;
    RayConfig defaults;
    CHECK("config", !defaults.hybridRtEnabled);
    CHECK("config", !defaults.hybridRtShadows);
    CHECK("config", !defaults.hybridRtao);
    CHECK("config", !defaults.hybridSurfelGi);
    CHECK("config", !defaults.hybridSsrPtFallback);
    CHECK("config", defaults.hybridSvgf);
    CHECK("config", !defaults.hybridHalfRes);
    CHECK("config", defaults.hybridSurfelTimeSlice == 1u);

    const char* text = R"(
hybrid_rt_enabled = true
hybrid_rt_shadows = true
hybrid_rtao = true
hybrid_surfel_gi = true
hybrid_ssr_pt_fallback = true
hybrid_svgf = false
hybrid_half_res = true
hybrid_surfel_time_slice = 4
hybrid_sun_angular_radius = 0.035
hybrid_shadow_samples = 4
hybrid_rtao_radius = 3.5
hybrid_rtao_bias = 0.03
hybrid_rtao_intensity = 1.4
hybrid_rtao_samples = 6
hybrid_svgf_atrous_iterations = 4
hybrid_svgf_phi_color = 3.0
hybrid_svgf_phi_normal = 96.0
hybrid_svgf_phi_depth = 2.0
hybrid_svgf_temporal_alpha = 0.15
hybrid_svgf_max_history = 24
)";
    RayConfig parsed;
    std::string warn;
    CHECK("config", ParseRayConfigText(text, parsed, &warn));
    CHECK("config", warn.empty());
    CHECK("config", parsed.hybridRtEnabled);
    CHECK("config", parsed.hybridRtShadows);
    CHECK("config", parsed.hybridRtao);
    CHECK("config", parsed.hybridSurfelGi);
    CHECK("config", parsed.hybridSsrPtFallback);
    CHECK("config", !parsed.hybridSvgf);
    CHECK("config", std::fabs(parsed.hybridSunAngularRadius - 0.035f) < 1e-4f);
    CHECK("config", parsed.hybridShadowSamples == 4u);
    CHECK("config", std::fabs(parsed.hybridRtaoRadius - 3.5f) < 1e-4f);
    CHECK("config", std::fabs(parsed.hybridRtaoBias - 0.03f) < 1e-4f);
    CHECK("config", std::fabs(parsed.hybridRtaoIntensity - 1.4f) < 1e-4f);
    CHECK("config", parsed.hybridRtaoSamples == 6u);
    CHECK("config", parsed.hybridSvgfAtrousIterations == 4u);
    CHECK("config", std::fabs(parsed.hybridSvgfPhiColor - 3.0f) < 1e-4f);
    CHECK("config", std::fabs(parsed.hybridSvgfPhiNormal - 96.0f) < 1e-4f);
    CHECK("config", std::fabs(parsed.hybridSvgfPhiDepth - 2.0f) < 1e-4f);
    CHECK("config", std::fabs(parsed.hybridSvgfTemporalAlpha - 0.15f) < 1e-4f);
    CHECK("config", parsed.hybridSvgfMaxHistory == 24u);

    const std::string serialized = SerializeRayConfigText(parsed);
    RayConfig reparsed;
    CHECK("config", ParseRayConfigText(serialized, reparsed, &warn));
    CHECK("config", warn.empty());
    CHECK("config", reparsed.skyColorExplicit == parsed.skyColorExplicit);
    CHECK("config", reparsed.iblExplicit == parsed.iblExplicit);
    RayConfig light;
    CHECK("config", ParseRayConfigText("rt_env_map = stage.hdr\nrt_env_intensity = 0.8\n"
                                       "rt_emission_scale = 2.5\n",
                                       light, &warn));
    CHECK("config", light.skyboxTexturePath == "stage.hdr" && light.iblExplicit &&
                        light.iblIntensity == .8f && light.emissionScale == 2.5f);
    // An intensity-only override must not introduce a second sky on save/reload.
    RayConfig sky;
    CHECK("config",
          ParseRayConfigText("ibl_intensity = 0.6\nsky_zenith_color = 0.2,0.4,0.8\n", sky));
    RayConfig saved;
    CHECK("config", ParseRayConfigText(SerializeRayConfigText(sky), saved));
    CHECK("config", !saved.HasIblColors() && saved.LightingSkyColors()[0] == sky.skyZenithColor);
    CHECK("config", ParseRayConfigText("ibl_sky_color = 0.58,0.72,0.96\n", saved));
    CHECK("config", saved.HasIblColors() && saved.LightingSkyColors()[0] == saved.iblSkyColor);
    CHECK("config", reparsed.hybridRtEnabled == parsed.hybridRtEnabled);
    CHECK("config", reparsed.hybridRtShadows == parsed.hybridRtShadows);
    CHECK("config", reparsed.hybridRtao == parsed.hybridRtao);
    CHECK("config", reparsed.hybridSurfelGi == parsed.hybridSurfelGi);
    CHECK("config", reparsed.hybridSsrPtFallback == parsed.hybridSsrPtFallback);
    CHECK("config", reparsed.hybridSvgf == parsed.hybridSvgf);
    CHECK("config", reparsed.hybridHalfRes == parsed.hybridHalfRes);
    CHECK("config", reparsed.hybridSurfelTimeSlice == parsed.hybridSurfelTimeSlice);
    CHECK("config", reparsed.hybridShadowSamples == parsed.hybridShadowSamples);
    CHECK("config", reparsed.hybridRtaoSamples == parsed.hybridRtaoSamples);
    CHECK("config", reparsed.hybridSvgfAtrousIterations == parsed.hybridSvgfAtrousIterations);
    std::printf("ray_hybrid_rt[config]: PASS\n");
    return 0;
}

void AppendMeshToRayPT(const CpuMesh& cpu, const Matrix4x4& world, RayPTMesh& dst) {
    const std::uint32_t base = static_cast<std::uint32_t>(dst.positions.size() / 3u);
    for (const auto& v : cpu.vertices) {
        const auto wp = RayTransformPoint({v.px, v.py, v.pz}, world);
        const auto wn = RayNormalize3(RayTransformDir({v.nx, v.ny, v.nz}, world));
        dst.positions.insert(dst.positions.end(), wp.begin(), wp.end());
        dst.normals.insert(dst.normals.end(), wn.begin(), wn.end());
        dst.uvs.push_back(v.u);
        dst.uvs.push_back(v.v);
    }
    for (std::size_t i = 0; i + 2u < cpu.indices.size(); i += 3u) {
        dst.indices.push_back(base + cpu.indices[i + 0u]);
        dst.indices.push_back(base + cpu.indices[i + 1u]);
        dst.indices.push_back(base + cpu.indices[i + 2u]);
        dst.triangleMaterial.push_back(0u);
    }
}

bool ProjectWorldToPixel(const std::array<float, 3>& worldPos, const RayCameraParams& cam,
                         std::uint32_t width, std::uint32_t height, int& outX, int& outY) {
    const auto vp = RayMultiplyMatrix(cam.view, cam.proj);
    const float cx =
        worldPos[0] * vp.m[0] + worldPos[1] * vp.m[4] + worldPos[2] * vp.m[8] + vp.m[12];
    const float cy =
        worldPos[0] * vp.m[1] + worldPos[1] * vp.m[5] + worldPos[2] * vp.m[9] + vp.m[13];
    const float cw =
        worldPos[0] * vp.m[3] + worldPos[1] * vp.m[7] + worldPos[2] * vp.m[11] + vp.m[15];
    if (cw <= 1e-4f)
        return false;
    const float u = (cx / cw) * 0.5f + 0.5f;
    const float v = 0.5f - (cy / cw) * 0.5f;
    outX = static_cast<int>(std::floor(u * float(width)));
    outY = static_cast<int>(std::floor(v * float(height)));
    return outX >= 1 && outY >= 1 && outX < int(width) - 1 && outY < int(height) - 1;
}

float PatchMeanChannel(const std::vector<float>& rgba, std::uint32_t width, int cx, int cy,
                       int radius, int channel) {
    float sum = 0.0f;
    int count = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * width + std::size_t(cx + dx)) * 4u;
            sum += rgba[idx + std::size_t(channel)];
            ++count;
        }
    }
    return count ? sum / float(count) : 0.0f;
}

float PatchLumaRgba8(const std::vector<std::uint8_t>& rgba, std::uint32_t width, int cx, int cy,
                     int radius) {
    float sum = 0.0f;
    int count = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * width + std::size_t(cx + dx)) * 4u;
            const float r = float(rgba[idx + 0u]) / 255.0f;
            const float g = float(rgba[idx + 1u]) / 255.0f;
            const float b = float(rgba[idx + 2u]) / 255.0f;
            sum += 0.2126f * r + 0.7152f * g + 0.0722f * b;
            ++count;
        }
    }
    return count ? sum / float(count) : 0.0f;
}

float PatchStdDevChannel(const std::vector<float>& rgba, std::uint32_t width, int cx, int cy,
                         int radius, int channel) {
    const float mean = PatchMeanChannel(rgba, width, cx, cy, radius, channel);
    float sq = 0.0f;
    int count = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * width + std::size_t(cx + dx)) * 4u;
            const float d = rgba[idx + std::size_t(channel)] - mean;
            sq += d * d;
            ++count;
        }
    }
    return count ? std::sqrt(sq / float(count)) : 0.0f;
}

int RunBackend(GraphicsDeviceType deviceType, const char* label) {
    constexpr std::uint32_t W = 128;
    constexpr std::uint32_t H = 96;

    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(W, H, deviceType, reason);
    if (!host) {
        std::printf("ray_hybrid_rt[%s]: skipped (%s)\n", label, reason.c_str());
        return 77;
    }
    GraphicsHost::BindScope bind(*host);
    const auto info = Graphics::Info();
    if (!info.features.compute ||
        !info.QueryFormat(GraphicsFormat::Rgba16Float, FormatUsage::Render).render) {
        std::printf("ray_hybrid_rt[%s]: skipped (compute/fp16 unavailable)\n", label);
        return 77;
    }

    RayProgramLibrary lib;
    CHECK(label, lib.Initialize(reason));

    // Scene geometry:
    //  1) Large flat ground plane at y = 0
    //  2) Floating blocker canopy at y = 2.0, x in [-1.5, 1.5], z in [-1.5, 1.5]
    //     (casts overhead sun shadow + strong RTAO occlusion onto ground center (0,0,0))
    //  3) Vertical back wall at z = 4.0, y in [0, 4] (adds horizon occlusion)
    const CpuMesh groundCpu = MakeQuad(10.0f, 10.0f, true);
    const CpuMesh blockerCpu = MakeQuad(1.6f, 1.6f, true);
    const CpuMesh wallCpu = MakeQuad(6.0f, 2.5f, false);
    const auto groundMesh = UploadMesh(groundCpu, reason);
    const auto blockerMesh = UploadMesh(blockerCpu, reason);
    const auto wallMesh = UploadMesh(wallCpu, reason);
    CHECK(label, groundMesh && blockerMesh && wallMesh);

    const Matrix4x4 groundWorld = RayIdentityMatrix();
    const Matrix4x4 blockerWorld = Translation(0.0f, 1.8f, 0.0f);
    const Matrix4x4 wallWorld = Translation(0.0f, 2.5f, 4.0f);

    RayPTMesh rtMesh;
    AppendMeshToRayPT(groundCpu, groundWorld, rtMesh);
    AppendMeshToRayPT(blockerCpu, blockerWorld, rtMesh);
    AppendMeshToRayPT(wallCpu, wallWorld, rtMesh);

    RayHybridRtResources hybrid;
    CHECK(label, hybrid.Build(rtMesh, W, H, reason, RayPTTraversal::Auto));
    CHECK(label, hybrid.Valid());

    // Build RaySceneInputs with an angled camera looking at the ground below the blocker.
    RaySceneInputs scene;
    scene.width = W;
    scene.height = H;
    const float fovY = 45.0f * kPi / 180.0f;
    const float aspect = float(W) / float(H);
    scene.camera.view = RayLookAtLH({0.0f, 3.6f, -9.5f}, {0.0f, 0.2f, 0.0f}, {0.0f, 1.0f, 0.0f});
    scene.camera.viewInverse = RayInverseRigid(scene.camera.view);
    scene.camera.proj = RayPerspectiveFovLH(fovY, aspect, 0.2f, 100.0f);
    scene.camera.tanHalfFovY = std::tan(fovY * 0.5f);
    scene.camera.tanHalfFovX = scene.camera.tanHalfFovY * aspect;
    scene.camera.nearZ = 0.2f;
    scene.camera.farZ = 100.0f;

    scene.config.sunDirection = {0.0f, 1.0f, 0.0f}; // straight overhead sun
    scene.config.sunIntensity = 3.5f;
    scene.config.iblIntensity = 1.2f;
    scene.config.enableShadows = true;
    scene.config.enableSSDO = true;
    scene.config.enableSSSS = false;
    scene.config.enableSSR = false;
    scene.config.enableBloom = false;
    scene.config.enableFog = false;
    scene.config.enableOutline = false;
    scene.config.aaMode = RayAntiAliasingMode::Off;

    auto addDraw = [&](MeshHandle mesh, const Matrix4x4& world, std::array<float, 3> albedo) {
        RayMeshDraw d;
        d.mesh = mesh;
        d.world = world;
        d.material.albedo = {albedo[0], albedo[1], albedo[2], 1.0f};
        d.material.smoothness = 0.25f;
        d.material.doubleSided = true;
        scene.draws.push_back(d);
    };
    addDraw(groundMesh, groundWorld, {0.82f, 0.82f, 0.82f});
    addDraw(blockerMesh, blockerWorld, {0.55f, 0.55f, 0.60f});
    addDraw(wallMesh, wallWorld, {0.75f, 0.72f, 0.68f});

    const auto rtFinal =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(label, rtFinal);

    int shadowedX = 0, shadowedY = 0;
    int sunlitX = 0, sunlitY = 0;
    CHECK(label, ProjectWorldToPixel({0.0f, 0.0f, 0.0f}, scene.camera, W, H, shadowedX, shadowedY));
    CHECK(label, ProjectWorldToPixel({-3.6f, 0.0f, -0.5f}, scene.camera, W, H, sunlitX, sunlitY));

    auto runFrame = [&](const RaySceneInputs& sc, RayHybridRtResources* hybridPtr,
                        RenderGraphStats& outStats, std::vector<std::uint8_t>& outRgba) -> bool {
        RenderGraphOptions opts;
        opts.allowPassCulling = true;
        opts.nativePassBatching = false;
        RenderGraph graph(*host, opts);
        if (!graph.Begin(reason))
            return false;
        RayGraphHandles h;
        RayPipelineImports imports;
        imports.finalOutput = rtFinal;
        imports.hybrid = hybridPtr;
        if (!BuildRayPipelineGraph(graph, lib, sc, h, imports))
            return false;
        if (!graph.End(reason))
            return false;
        GraphicsFence fence;
        const auto exec = graph.Execute(&fence, &reason);
        if (!exec)
            return false;
        if (fence.IsValid() && !fence.Wait(15000)) {
            reason = "fence_timeout";
            return false;
        }
        outStats = graph.Stats();
        RenderTargetReadback rb;
        if (!host->ReadTarget(rtFinal, rb, reason))
            return false;
        outRgba = std::move(rb.bytes);
        return true;
    };

    // --- Test 1: Raster baseline (hybridRtEnabled = false) ---
    {
        RenderGraphStats stats{};
        std::vector<std::uint8_t> rasterRgba;
        CHECK(label, runFrame(scene, &hybrid, stats, rasterRgba));
        CHECK(label, stats.computePasses == 0);
        CHECK(label, rasterRgba.size() == W * H * 4u);
    }

    // --- Test 2: Hybrid RT Shadows + RTAO + SVGF (physical correctness) ---
    {
        auto sc = scene;
        sc.config.hybridRtEnabled = true;
        sc.config.hybridRtShadows = true;
        sc.config.hybridRtao = true;
        sc.config.hybridSvgf = true;
        sc.config.hybridSunAngularRadius = 0.0f; // crisp overhead shadow for exact check
        sc.config.hybridShadowSamples = 1u;
        sc.config.hybridRtaoRadius = 3.5f;
        sc.config.hybridRtaoSamples = 4u;
        sc.config.hybridSvgfAtrousIterations = 3u;

        RenderGraphStats stats{};
        std::vector<std::uint8_t> hybridRgba;
        CHECK(label, runFrame(sc, &hybrid, stats, hybridRgba));
        hybrid.CommitFrame();
        // 1 ShadowAo + 1 SvgfTemporal + 3 SvgfAtrous = 5 compute passes.
        CHECK(label, stats.computePasses == 5u);

        std::vector<float> shadowOut, ssdoOut;
        CHECK(label, hybrid.ReadOutputShadow(shadowOut, reason));
        CHECK(label, hybrid.ReadOutputSsdo(ssdoOut, reason));
        for (float v : shadowOut)
            CHECK(label, std::isfinite(v));
        for (float v : ssdoOut)
            CHECK(label, std::isfinite(v));

        const float underShadow = PatchMeanChannel(shadowOut, W, shadowedX, shadowedY, 1, 0);
        const float openShadow = PatchMeanChannel(shadowOut, W, sunlitX, sunlitY, 1, 0);
        const float underAo = PatchMeanChannel(ssdoOut, W, shadowedX, shadowedY, 1, 3);
        const float openAo = PatchMeanChannel(ssdoOut, W, sunlitX, sunlitY, 1, 3);
        const float underLuma = PatchLumaRgba8(hybridRgba, W, shadowedX, shadowedY, 1);
        const float openLuma = PatchLumaRgba8(hybridRgba, W, sunlitX, sunlitY, 1);

        std::printf("ray_hybrid_rt[%s]: shadow(under=%.3f, open=%.3f) ao(under=%.3f, open=%.3f) "
                    "luma(under=%.3f, open=%.3f) mode=%s\n",
                    label, underShadow, openShadow, underAo, openAo, underLuma, openLuma,
                    hybrid.UsesRayQuery() ? "RayQuery" : "ComputeBVH");

        CHECK(label, underShadow < 0.15f);
        CHECK(label, openShadow > 0.85f);
        CHECK(label, openAo > 0.70f);
        CHECK(label, underAo < openAo - 0.12f);
        CHECK(label, underLuma < openLuma - 0.12f);
    }

    // --- Test 3: Multi-frame SVGF temporal convergence & variance reduction ---
    {
        hybrid.ResetHistory();
        auto sc = scene;
        sc.config.hybridRtEnabled = true;
        sc.config.hybridRtShadows = true;
        sc.config.hybridRtao = true;
        sc.config.hybridSvgf = true;
        sc.config.hybridSunAngularRadius = 0.06f; // soft sun penumbra
        sc.config.hybridShadowSamples = 1u;
        sc.config.hybridRtaoRadius = 3.5f;
        sc.config.hybridRtaoSamples = 1u; // intentionally noisy 1 spp RTAO
        sc.config.hybridSvgfAtrousIterations = 3u;

        RenderGraphStats stats{};
        std::vector<std::uint8_t> rgba;
        for (int f = 0; f < 4; ++f) {
            CHECK(label, runFrame(sc, &hybrid, stats, rgba));
            hybrid.CommitFrame();
        }
        CHECK(label, hybrid.HasHistory());
        CHECK(label, hybrid.FrameIndex() == 4u);

        std::vector<float> rawOut, denoisedSsdo;
        CHECK(label, hybrid.ReadRawShadowAo(rawOut, reason));
        CHECK(label, hybrid.ReadOutputSsdo(denoisedSsdo, reason));

        // Sample the noisy partially-occluded region under the canopy (radius 3).
        const float rawStd = PatchStdDevChannel(rawOut, W, shadowedX, shadowedY, 3, 1);
        const float denoisedStd = PatchStdDevChannel(denoisedSsdo, W, shadowedX, shadowedY, 3, 3);
        std::printf("ray_hybrid_rt[%s]: SVGF 4-frame 1spp RTAO std raw=%.4f -> denoised=%.4f\n",
                    label, rawStd, denoisedStd);
        CHECK(label, denoisedStd < rawStd);
    }

    // --- Test 4: Granular A/B toggle (RT Shadow only, raster SSDO kept) ---
    {
        hybrid.ResetHistory();
        auto sc = scene;
        sc.config.hybridRtEnabled = true;
        sc.config.hybridRtShadows = true;
        sc.config.hybridRtao = false;
        sc.config.hybridSvgf = false; // raw bypass mode
        sc.config.hybridSunAngularRadius = 0.0f;

        RenderGraphStats stats{};
        std::vector<std::uint8_t> rgba;
        CHECK(label, runFrame(sc, &hybrid, stats, rgba));
        // Bypass SVGF: 1 ShadowAo + 1 Temporal(bypass) + 1 Atrous(copy) = 3 compute passes.
        CHECK(label, stats.computePasses == 3u);
        const float underLuma = PatchLumaRgba8(rgba, W, shadowedX, shadowedY, 1);
        const float openLuma = PatchLumaRgba8(rgba, W, sunlitX, sunlitY, 1);
        CHECK(label, underLuma < openLuma - 0.10f);
    }

    // --- Test 5: Phase 2 alpha-cutout atlas traversal + motion vector pass ---
    {
        CpuMesh cutoutCanopyCpu;
        cutoutCanopyCpu.vertices = {
            {-2.4f, 1.8f, -1.5f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f},
            {2.4f, 1.8f, -1.5f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f},
            {2.4f, 1.8f, 1.5f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f},
            {-2.4f, 1.8f, 1.5f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f},
        };
        cutoutCanopyCpu.indices = {0, 2, 1, 0, 3, 2};
        const auto cutoutCanopyMesh = UploadMesh(cutoutCanopyCpu, reason);
        CHECK(label, cutoutCanopyMesh);

        // 4x4 RGBA8 atlas: left half (u < 0.5) transparent alpha=0, right half opaque alpha=255.
        std::vector<std::uint8_t> atlas(4u * 4u * 4u, 255u);
        for (std::uint32_t y = 0; y < 4u; ++y) {
            for (std::uint32_t x = 0; x < 2u; ++x) {
                const std::size_t off = (std::size_t(y) * 4u + x) * 4u;
                atlas[off + 3u] = 0u;
            }
        }

        RayPTMesh cutoutRtMesh;
        std::vector<RayPTMaterial> cutoutMats(2);
        cutoutMats[0].albedo = {0.8f, 0.8f, 0.8f};
        cutoutMats[1].albedo = {0.8f, 0.8f, 0.8f};
        cutoutMats[1].atlas = true;
        cutoutMats[1].alphaCutout = true;
        cutoutMats[1].atlasRect = {0.0f, 0.0f, 1.0f, 1.0f};
        AppendMeshToRayPT(groundCpu, groundWorld, cutoutRtMesh);
        const std::uint32_t baseV = static_cast<std::uint32_t>(cutoutRtMesh.positions.size() / 3u);
        for (const auto& v : cutoutCanopyCpu.vertices) {
            cutoutRtMesh.positions.insert(cutoutRtMesh.positions.end(), {v.px, v.py, v.pz});
            cutoutRtMesh.normals.insert(cutoutRtMesh.normals.end(), {v.nx, v.ny, v.nz});
            cutoutRtMesh.uvs.insert(cutoutRtMesh.uvs.end(), {v.u, v.v});
        }
        for (std::uint32_t idx : cutoutCanopyCpu.indices)
            cutoutRtMesh.indices.push_back(baseV + idx);
        cutoutRtMesh.triangleMaterial.push_back(1u);
        cutoutRtMesh.triangleMaterial.push_back(1u);

        RayHybridRtResources cutoutHybrid;
        cutoutHybrid.SetAlbedoAtlas(std::move(atlas), 4u, 4u);
        CHECK(label,
              cutoutHybrid.Build(cutoutRtMesh, W, H, reason, RayPTTraversal::Auto, &cutoutMats));
        CHECK(label, cutoutHybrid.HasAlbedoAtlas());
        CHECK(label, cutoutHybrid.HasAlphaCutout());

        // Dynamic motionMesh for ground: pack shifted previous-frame local positions in NORMAL.
        CpuMesh groundMvCpu = groundCpu;
        for (auto& v : groundMvCpu.vertices) {
            v.nx = v.px + 0.35f;
            v.ny = v.py;
            v.nz = v.pz;
        }
        const auto groundMvMesh = UploadMesh(groundMvCpu, reason);
        CHECK(label, groundMvMesh);

        auto sc = scene;
        sc.draws.clear();
        RayMeshDraw gd;
        gd.mesh = groundMesh;
        gd.motionMesh = groundMvMesh;
        gd.world = groundWorld;
        gd.prevWorld = groundWorld;
        gd.hasPrevWorld = true;
        gd.material.albedo = {0.82f, 0.82f, 0.82f, 1.0f};
        gd.material.smoothness = 0.25f;
        gd.material.doubleSided = true;
        sc.draws.push_back(gd);

        sc.config.hybridRtEnabled = true;
        sc.config.hybridRtShadows = true;
        sc.config.hybridRtao = false;
        sc.config.hybridSvgf = true;
        sc.config.hybridSunAngularRadius = 0.0f;
        sc.config.hybridShadowSamples = 1u;
        sc.config.hybridSvgfAtrousIterations = 3u;

        RenderGraphStats stats{};
        std::vector<std::uint8_t> rgba;
        CHECK(label, runFrame(sc, &cutoutHybrid, stats, rgba));
        cutoutHybrid.CommitFrame();
        sc.hasPrevCamera = true;
        sc.prevView = sc.camera.view;
        sc.prevViewProj = RayMultiplyMatrix(sc.camera.view, sc.camera.proj);
        CHECK(label, runFrame(sc, &cutoutHybrid, stats, rgba));
        cutoutHybrid.CommitFrame();
        CHECK(label, stats.computePasses == 5u);

        int holeX = 0, holeY = 0, solidX = 0, solidY = 0;
        CHECK(label, ProjectWorldToPixel({-1.2f, 0.0f, 0.0f}, sc.camera, W, H, holeX, holeY));
        CHECK(label, ProjectWorldToPixel({1.2f, 0.0f, 0.0f}, sc.camera, W, H, solidX, solidY));
        std::vector<float> shadowOut;
        CHECK(label, cutoutHybrid.ReadOutputShadow(shadowOut, reason));
        for (float v : shadowOut)
            CHECK(label, std::isfinite(v));
        const float holeShadow = PatchMeanChannel(shadowOut, W, holeX, holeY, 1, 0);
        const float solidShadow = PatchMeanChannel(shadowOut, W, solidX, solidY, 1, 0);
        std::printf("ray_hybrid_rt[%s]: cutout+mv shadow(hole=%.3f, solid=%.3f)\n", label,
                    holeShadow, solidShadow);
        CHECK(label, holeShadow > 0.85f);
        CHECK(label, solidShadow < 0.15f);
    }

    // --- Test 6: Phase 3 half-res RT + joint bilateral upsample ---
    {
        hybrid.ResetHistory();
        auto sc = scene;
        sc.config.hybridRtEnabled = true;
        sc.config.hybridRtShadows = true;
        sc.config.hybridRtao = true;
        sc.config.hybridSvgf = true;
        sc.config.hybridHalfRes = true;
        sc.config.hybridSunAngularRadius = 0.0f;
        sc.config.hybridShadowSamples = 1u;
        sc.config.hybridRtaoRadius = 3.5f;
        sc.config.hybridRtaoSamples = 4u;
        sc.config.hybridSvgfAtrousIterations = 3u;

        RenderGraphStats stats{};
        std::vector<std::uint8_t> rgba;
        CHECK(label, runFrame(sc, &hybrid, stats, rgba));
        hybrid.CommitFrame();
        CHECK(label, hybrid.HalfRes());
        CHECK(label, hybrid.TraceWidth() == (W + 1u) / 2u);
        CHECK(label, hybrid.TraceHeight() == (H + 1u) / 2u);
        CHECK(label, stats.computePasses == 5u);

        std::vector<float> shadowOut, ssdoOut;
        CHECK(label, hybrid.ReadOutputShadow(shadowOut, reason));
        CHECK(label, hybrid.ReadOutputSsdo(ssdoOut, reason));
        for (float v : shadowOut)
            CHECK(label, std::isfinite(v));
        for (float v : ssdoOut)
            CHECK(label, std::isfinite(v));
        const float underShadow = PatchMeanChannel(shadowOut, W, shadowedX, shadowedY, 1, 0);
        const float openShadow = PatchMeanChannel(shadowOut, W, sunlitX, sunlitY, 1, 0);
        std::printf("ray_hybrid_rt[%s]: half-res upsample shadow(under=%.3f, open=%.3f)\n", label,
                    underShadow, openShadow);
        CHECK(label, underShadow < 0.25f);
        CHECK(label, openShadow > 0.75f);
    }

    std::printf("ray_hybrid_rt[%s]: PASS\n", label);
    return 0;
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (const int r = TestRayConfigRoundTrip())
        return r;

    bool ranAny = false;
#if defined(_WIN32)
    for (const auto [dev, name] : {std::pair{GraphicsDeviceType::Direct3D11, "d3d11"},
                                   std::pair{GraphicsDeviceType::Direct3D12, "d3d12"}}) {
        const int r = RunBackend(dev, name);
        if (r == 77)
            continue;
        if (r != 0)
            return r;
        ranAny = true;
    }
#endif
    {
        const int r = RunBackend(GraphicsDeviceType::Vulkan, "vulkan");
        if (r != 77) {
            if (r != 0)
                return r;
            ranAny = true;
        }
    }
    if (!ranAny) {
        std::printf("ray_hybrid_rt: no GPU backend available\n");
        return 77;
    }
    return 0;
}
