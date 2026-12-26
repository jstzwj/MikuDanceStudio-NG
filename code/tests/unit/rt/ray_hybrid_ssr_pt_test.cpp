// M3 SSR Upgrade + Out-of-Screen / Hit-Miss PT Fallback + Reflection SVGF + Live Bridge Tests
// (D3D11 + D3D12 + Vulkan)
//
// Validates:
//   1. RayConfig M3 SSR-PT keys parse / clamp / serialize round-trip.
//   2. Full combined hybrid RenderGraph execution (RT Shadow + RTAO + SurfelGI + SSR/PT Fallback +
//      SVGF = 18 compute passes in one graph).
//   3. Off-screen mirror reflection recovery: a bright red emissive panel strictly above the
//      camera frustum (zero G-Buffer pixels) is invisible to raster-only SSR, while hybrid
//      SSR + PT fallback recovers vivid red reflections on the mirror floor (both HDR
//      outputReflection and final RGBA8 rtFinal).
//   4. On-screen SSR hit preservation: an on-screen blue emissive pillar reflects cleanly on the
//      left half of the mirror floor via upgraded 24-step + binary-refined SSR.
//   5. Roughness-aware Reflection SVGF denoising on glossy surfaces (smoothness = 0.72) across
//      multiple frames reduces spatial noise while preserving off-screen color.
//   6. Live BuildRaySceneFrame() hybrid execution bridge renders a SceneRenderList end-to-end
//      into a validated RenderFrame with off-screen red reflection recovery.

#include "mikudancestudio/ray_hybrid_passes.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include "ray_ab_test_common.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;
using namespace mikudancestudio::ray::test_util;

namespace {

int Fail(const char* label, int line, const char* what, const std::string& reason = {}) {
    std::printf("ray_hybrid_ssr_pt[%s] FAILED at line %d: %s%s%s\n", label, line, what,
                reason.empty() ? "" : " : ", reason.c_str());
    return line;
}

#define CHECK(label, expr)                                                                         \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(label, __LINE__, #expr, reason);                                           \
    } while (false)

int TestSsrPtConfigRoundTrip() {
    std::string reason;
    const char* text = R"(
hybrid_rt_enabled = true
hybrid_ssr_pt_fallback = true
hybrid_ssr_pt_samples = 3
hybrid_ssr_max_radiance = 24.5
)";
    RayConfig parsed;
    std::string warn;
    CHECK("config", ParseRayConfigText(text, parsed, &warn));
    CHECK("config", warn.empty());
    CHECK("config", parsed.hybridRtEnabled);
    CHECK("config", parsed.hybridSsrPtFallback);
    CHECK("config", parsed.hybridSsrPtSamples == 3u);
    CHECK("config", std::fabs(parsed.hybridSsrMaxRadiance - 24.5f) < 1e-3f);

    const std::string serialized = SerializeRayConfigText(parsed);
    RayConfig reparsed;
    CHECK("config", ParseRayConfigText(serialized, reparsed, &warn));
    CHECK("config", warn.empty());
    CHECK("config", reparsed.hybridSsrPtFallback == parsed.hybridSsrPtFallback);
    CHECK("config", reparsed.hybridSsrPtSamples == parsed.hybridSsrPtSamples);
    CHECK("config", std::fabs(reparsed.hybridSsrMaxRadiance - parsed.hybridSsrMaxRadiance) < 1e-3f);
    std::printf("ray_hybrid_ssr_pt[config]: PASS\n");
    return 0;
}

CpuMesh MakeOrientedQuad(std::array<float, 3> p00, std::array<float, 3> p10,
                         std::array<float, 3> p11, std::array<float, 3> p01,
                         std::array<float, 3> normal) {
    CpuMesh m;
    m.vertices = {
        {p00[0], p00[1], p00[2], normal[0], normal[1], normal[2], 0.0f, 1.0f},
        {p10[0], p10[1], p10[2], normal[0], normal[1], normal[2], 1.0f, 1.0f},
        {p11[0], p11[1], p11[2], normal[0], normal[1], normal[2], 1.0f, 0.0f},
        {p01[0], p01[1], p01[2], normal[0], normal[1], normal[2], 0.0f, 0.0f},
    };
    m.indices = {0, 2, 1, 0, 3, 2};
    return m;
}

void AppendMeshWithMaterial(const CpuMesh& cpu, std::uint32_t matIdx, RayPTMesh& dst) {
    const std::uint32_t base = static_cast<std::uint32_t>(dst.positions.size() / 3u);
    for (const auto& v : cpu.vertices) {
        dst.positions.push_back(v.px);
        dst.positions.push_back(v.py);
        dst.positions.push_back(v.pz);
        dst.normals.push_back(v.nx);
        dst.normals.push_back(v.ny);
        dst.normals.push_back(v.nz);
        dst.uvs.push_back(v.u);
        dst.uvs.push_back(v.v);
    }
    for (std::size_t i = 0; i + 2u < cpu.indices.size(); i += 3u) {
        dst.indices.push_back(base + cpu.indices[i + 0u]);
        dst.indices.push_back(base + cpu.indices[i + 1u]);
        dst.indices.push_back(base + cpu.indices[i + 2u]);
        dst.triangleMaterial.push_back(matIdx);
    }
}

bool ProjectWorldToPixel(std::array<float, 3> worldPos, const RayCameraParams& cam, std::uint32_t w,
                         std::uint32_t h, int& outX, int& outY) {
    const Matrix4x4 vp = RayMultiplyMatrix(cam.view, cam.proj);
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
    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
        return false;
    outX = std::clamp(static_cast<int>(u * float(w)), 0, int(w) - 1);
    outY = std::clamp(static_cast<int>(v * float(h)), 0, int(h) - 1);
    return true;
}

std::array<float, 3> PatchMeanRgb(const std::vector<float>& rgba, std::uint32_t w, int cx, int cy,
                                  int radius) {
    std::array<float, 3> sum{0.0f, 0.0f, 0.0f};
    int count = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * w + std::size_t(cx + dx)) * 4u;
            sum[0] += rgba[idx + 0u];
            sum[1] += rgba[idx + 1u];
            sum[2] += rgba[idx + 2u];
            ++count;
        }
    }
    if (count > 0) {
        sum[0] /= float(count);
        sum[1] /= float(count);
        sum[2] /= float(count);
    }
    return sum;
}

std::array<float, 3> PatchMeanRgba8(const std::vector<std::uint8_t>& rgba, std::uint32_t w, int cx,
                                    int cy, int radius) {
    std::array<float, 3> sum{0.0f, 0.0f, 0.0f};
    int count = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * w + std::size_t(cx + dx)) * 4u;
            sum[0] += float(rgba[idx + 0u]);
            sum[1] += float(rgba[idx + 1u]);
            sum[2] += float(rgba[idx + 2u]);
            ++count;
        }
    }
    if (count > 0) {
        sum[0] /= float(count);
        sum[1] /= float(count);
        sum[2] /= float(count);
    }
    return sum;
}

float PatchLumaStdDev(const std::vector<float>& rgba, std::uint32_t w, int cx, int cy, int radius) {
    std::vector<float> vals;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const std::size_t idx = (std::size_t(cy + dy) * w + std::size_t(cx + dx)) * 4u;
            const float lum =
                0.2126f * rgba[idx + 0u] + 0.7152f * rgba[idx + 1u] + 0.0722f * rgba[idx + 2u];
            vals.push_back(lum);
        }
    }
    float mean = 0.0f;
    for (float v : vals)
        mean += v;
    mean /= float(vals.size());
    float var = 0.0f;
    for (float v : vals)
        var += (v - mean) * (v - mean);
    return std::sqrt(var / float(vals.size()));
}

int RunBackend(GraphicsDeviceType devType, const char* label) {
    std::string reason;
    constexpr std::uint32_t W = 128, H = 96;
    auto host = GraphicsHost::CreateOffscreen(W, H, devType, reason);
    if (!host) {
        std::printf("ray_hybrid_ssr_pt[%s]: skipped (%s)\n", label, reason.c_str());
        return 77;
    }
    const auto info = host->Info();
    if (!info.features.compute ||
        !info.QueryFormat(GraphicsFormat::Rgba16Float, FormatUsage::Render).render) {
        std::printf("ray_hybrid_ssr_pt[%s]: skipped (compute or Rgba16Float unavailable)\n", label);
        return 77;
    }
    GraphicsHost::BindScope bind(*host);

    RayProgramLibrary lib;
    CHECK(label, lib.Initialize(reason));

    // Scene geometry:
    //   0. Metallic mirror floor at y=0 (x in [-6,6], z in [-4,10])
    //   1. On-screen bright blue pillar at z=4.5 (x in [-3.5,-1.2], y in [0,2.6]) -> SSR hit!
    //   2. Off-screen bright red ceiling slab at y=5.5 (x in [-1,10], z in [-4,20]) -> strictly
    //      above the camera frustum (zero G-Buffer pixels), recoverable ONLY via PT fallback!
    const CpuMesh floorCpu =
        MakeOrientedQuad({-6.0f, 0.0f, -4.0f}, {6.0f, 0.0f, -4.0f}, {6.0f, 0.0f, 10.0f},
                         {-6.0f, 0.0f, 10.0f}, {0.0f, 1.0f, 0.0f});
    const CpuMesh bluePillarCpu =
        MakeOrientedQuad({-3.5f, 0.0f, 4.5f}, {-1.2f, 0.0f, 4.5f}, {-1.2f, 2.6f, 4.5f},
                         {-3.5f, 2.6f, 4.5f}, {0.0f, 0.0f, -1.0f});
    const CpuMesh offscreenRedCpu =
        MakeOrientedQuad({-1.0f, 5.5f, 20.0f}, {10.0f, 5.5f, 20.0f}, {10.0f, 5.5f, -4.0f},
                         {-1.0f, 5.5f, -4.0f}, {0.0f, -1.0f, 0.0f});

    const auto floorMesh = UploadMesh(floorCpu, reason);
    const auto blueMesh = UploadMesh(bluePillarCpu, reason);
    const auto redMesh = UploadMesh(offscreenRedCpu, reason);
    CHECK(label, floorMesh && blueMesh && redMesh);

    RayPTMesh ptMesh;
    AppendMeshWithMaterial(floorCpu, 0u, ptMesh);
    AppendMeshWithMaterial(bluePillarCpu, 1u, ptMesh);
    AppendMeshWithMaterial(offscreenRedCpu, 2u, ptMesh);

    std::vector<RayPTMaterial> ptMaterials(3);
    ptMaterials[0].albedo = {0.90f, 0.90f, 0.90f};
    ptMaterials[1].albedo = {0.10f, 0.18f, 0.95f};
    ptMaterials[1].emission = {0.15f, 0.30f, 3.0f};
    ptMaterials[1].emissionScale = 1.0f;
    ptMaterials[2].albedo = {0.95f, 0.05f, 0.05f};
    ptMaterials[2].emission = {4.0f, 0.12f, 0.08f};
    ptMaterials[2].emissionScale = 1.0f;

    RayHybridRtResources hybrid;
    CHECK(label, hybrid.Build(ptMesh, W, H, reason, RayPTTraversal::Auto, &ptMaterials));

    RaySceneInputs scene;
    scene.width = W;
    scene.height = H;
    const float fovY = 35.0f * 3.14159265f / 180.0f;
    const float aspect = float(W) / float(H);
    scene.camera.view = RayLookAtLH({0.0f, 2.0f, -5.0f}, {0.0f, 0.6f, 2.5f}, {0.0f, 1.0f, 0.0f});
    scene.camera.viewInverse = RayInverseRigid(scene.camera.view);
    scene.camera.proj = RayPerspectiveFovLH(fovY, aspect, 0.2f, 120.0f);
    scene.camera.nearZ = 0.2f;
    scene.camera.farZ = 120.0f;
    scene.camera.tanHalfFovY = std::tan(fovY * 0.5f);
    scene.camera.tanHalfFovX = scene.camera.tanHalfFovY * aspect;

    // Dim neutral sky & sun so reflections dominate the mirror floor clearly.
    scene.config.sunDirection = RayNormalize3({0.3f, 0.8f, -0.4f});
    scene.config.sunIntensity = 0.2f;
    scene.config.iblIntensity = 0.08f;
    scene.config.skyZenithColor = {0.12f, 0.14f, 0.16f};
    scene.config.skyHorizonColor = {0.12f, 0.14f, 0.16f};
    scene.config.skyGroundColor = {0.08f, 0.08f, 0.08f};
    scene.config.enableShadows = true;
    scene.config.enableSSDO = true;
    scene.config.enableSSR = true;
    scene.config.ssrStepLength = 0.35f;
    scene.config.ssrThickness = 0.65f;
    scene.config.ssrMinSmoothness = 0.3f;
    scene.config.ssrIntensity = 1.0f;
    scene.config.enableSSSS = false;
    scene.config.enableBloom = false;
    scene.config.enableFog = false;
    scene.config.enableOutline = false;
    scene.config.aaMode = RayAntiAliasingMode::Off;
    scene.config.tonemapOperator = RayTonemapOperator::Reinhard;
    scene.config.exposure = 1.0f;
    scene.config.vignette = 0.0f;
    scene.config.dispersion = 0.0f;

    scene.config.hybridRtEnabled = true;
    scene.config.hybridRtShadows = true;
    scene.config.hybridRtao = true;
    scene.config.hybridSurfelGi = true;
    scene.config.hybridSsrPtFallback = true;
    scene.config.hybridSvgf = true;
    scene.config.hybridSvgfAtrousIterations = 3u;
    scene.config.hybridSsrPtSamples = 1u;

    RayMeshDraw floorDraw;
    floorDraw.mesh = floorMesh;
    floorDraw.world = RayIdentityMatrix();
    floorDraw.material.albedo = {0.95f, 0.95f, 0.95f, 1.0f};
    floorDraw.material.metalness = 1.0f;
    floorDraw.material.smoothness = 0.98f;
    floorDraw.material.doubleSided = true;

    RayMeshDraw blueDraw;
    blueDraw.mesh = blueMesh;
    blueDraw.world = RayIdentityMatrix();
    blueDraw.material.albedo = {0.15f, 0.25f, 0.95f, 1.0f};
    blueDraw.material.shadingModel = RayShadingModel::Emissive;
    blueDraw.material.customDataB = {0.15f, 0.30f, 3.0f};
    blueDraw.material.emissiveIntensity = 1.0f;
    blueDraw.material.smoothness = 0.1f;
    blueDraw.material.doubleSided = true;

    RayMeshDraw redDraw;
    redDraw.mesh = redMesh;
    redDraw.world = RayIdentityMatrix();
    redDraw.material.albedo = {0.95f, 0.10f, 0.10f, 1.0f};
    redDraw.material.shadingModel = RayShadingModel::Emissive;
    redDraw.material.customDataB = {4.0f, 0.12f, 0.08f};
    redDraw.material.emissiveIntensity = 1.0f;
    redDraw.material.smoothness = 0.1f;
    redDraw.material.doubleSided = true;

    scene.draws = {floorDraw, blueDraw, redDraw};

    // Confirm the off-screen red ceiling center is indeed OUTSIDE the camera frustum!
    int dummyX = 0, dummyY = 0;
    CHECK(label, !ProjectWorldToPixel({3.75f, 5.5f, 15.625f}, scene.camera, W, H, dummyX, dummyY));

    // Floor reflection probe pixels:
    //   leftFloor  (-1.5, 0, 0.5) -> reflects on-screen blue pillar (SSR hit)
    //   rightFloor ( 1.0, 0, 0.5) -> reflects off-screen red ceiling (PT fallback!)
    int leftX = 0, leftY = 0, rightX = 0, rightY = 0;
    CHECK(label, ProjectWorldToPixel({-1.5f, 0.0f, 0.5f}, scene.camera, W, H, leftX, leftY));
    CHECK(label, ProjectWorldToPixel({1.0f, 0.0f, 0.5f}, scene.camera, W, H, rightX, rightY));

    const auto rtFinal =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(label, rtFinal);

    auto runFrame = [&](const RaySceneInputs& sc, RayHybridRtResources* hyb,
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
        imports.hybrid = hyb;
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

    // 1. Raster-only SSR baseline (no hybrid SurfelGI / no PT fallback): off-screen red ceiling MUST miss.
    RenderGraphStats rasterStats{};
    std::vector<std::uint8_t> rasterRgba;
    auto rasterScene = scene;
    rasterScene.config.hybridSurfelGi = false;
    rasterScene.config.hybridSsrPtFallback = false;
    CHECK(label, runFrame(rasterScene, &hybrid, rasterStats, rasterRgba));
    const auto rasterRight = PatchMeanRgba8(rasterRgba, W, rightX, rightY, 2);
    const auto rasterLeft = PatchMeanRgba8(rasterRgba, W, leftX, leftY, 2);

    // 2. Full Hybrid Stack (RT Shadow + RTAO + SurfelGI + SSR + PT Fallback + Reflection SVGF).
    // First verify pure SSR+PT fallback vs raster SSR (without SurfelGI diffuse bounce confounding the floor),
    // then verify the full combined stack (Shadow + RTAO + SurfelGI + SSR/PT + SVGF).
    hybrid.ResetHistory();
    RenderGraphStats hybridStats{};
    std::vector<std::uint8_t> hybridRgba;
    auto ssrOnlyHybridScene = scene;
    ssrOnlyHybridScene.config.hybridSurfelGi = false;
    CHECK(label, runFrame(ssrOnlyHybridScene, &hybrid, hybridStats, hybridRgba));
    hybrid.CommitFrame();
    CHECK(label, hybrid.HasReflHistory());

    std::vector<float> mirrorRefl;
    CHECK(label, hybrid.ReadOutputReflection(mirrorRefl, reason));
    for (float v : mirrorRefl)
        CHECK(label, std::isfinite(v));

    const auto hybridReflRight = PatchMeanRgb(mirrorRefl, W, rightX, rightY, 2);
    const auto hybridReflLeft = PatchMeanRgb(mirrorRefl, W, leftX, leftY, 2);
    const auto hybridFinalRight = PatchMeanRgba8(hybridRgba, W, rightX, rightY, 2);
    const auto hybridFinalLeft = PatchMeanRgba8(hybridRgba, W, leftX, leftY, 2);

    int pilX = 0, pilY = 0;
    CHECK(label, ProjectWorldToPixel({-2.35f, 1.3f, 4.5f}, scene.camera, W, H, pilX, pilY));
    const auto pillarFinal = PatchMeanRgba8(hybridRgba, W, pilX, pilY, 2);

    // Run the full combined stack (Shadow + RTAO + SurfelGI + SSR/PT + SVGF).
    hybrid.ResetHistory();
    RenderGraphStats fullStats{};
    std::vector<std::uint8_t> fullRgba;
    CHECK(label, runFrame(scene, &hybrid, fullStats, fullRgba));
    // 5 shadow/AO, 9 SurfelGI (including resolve and scheduling) and 5 reflection passes.
    CHECK(label, fullStats.computePasses == 19u);
    hybrid.CommitFrame();

    // 3. Glossy reflection SVGF denoising (smoothness = 0.72, 1-spp GGX PT fallback, 4 frames).
    auto glossyScene = ssrOnlyHybridScene;
    glossyScene.draws[0].material.smoothness = 0.72f;
    hybrid.ResetHistory();
    std::vector<std::uint8_t> glossyRgba;
    for (int f = 0; f < 4; ++f) {
        CHECK(label, runFrame(glossyScene, &hybrid, hybridStats, glossyRgba));
        hybrid.CommitFrame();
    }
    std::vector<float> rawGlossy, svgfGlossy;
    CHECK(label, hybrid.ReadRawReflection(rawGlossy, reason));
    CHECK(label, hybrid.ReadOutputReflection(svgfGlossy, reason));
    const float rawGlossyStd = PatchLumaStdDev(rawGlossy, W, rightX, rightY, 4);
    const float svgfGlossyStd = PatchLumaStdDev(svgfGlossy, W, rightX, rightY, 4);
    const auto glossyRight = PatchMeanRgb(svgfGlossy, W, rightX, rightY, 2);

    std::printf("ray_hybrid_ssr_pt[%s]: rasterR=(%.1f,%.1f,%.1f) hybridR=(%.1f,%.1f,%.1f) "
                "rasterL=(%.1f,%.1f,%.1f) hybridL=(%.1f,%.1f,%.1f) pillar=(%.1f,%.1f,%.1f) "
                "reflR=(%.2f,%.2f,%.2f) reflL=(%.2f,%.2f,%.2f) "
                "glossyStd(raw=%.4f->svgf=%.4f) mode=%s\n",
                label, rasterRight[0], rasterRight[1], rasterRight[2], hybridFinalRight[0],
                hybridFinalRight[1], hybridFinalRight[2], rasterLeft[0], rasterLeft[1],
                rasterLeft[2], hybridFinalLeft[0], hybridFinalLeft[1], hybridFinalLeft[2],
                pillarFinal[0], pillarFinal[1], pillarFinal[2], hybridReflRight[0],
                hybridReflRight[1], hybridReflRight[2], hybridReflLeft[0], hybridReflLeft[1],
                hybridReflLeft[2], rawGlossyStd, svgfGlossyStd,
                hybrid.UsesRayQuery() ? "RayQuery" : "ComputeBVH");

    // Raster SSR must NOT see the off-screen red ceiling (neutral/dim pixels).
    CHECK(label, rasterRight[0] < rasterRight[1] + 20.0f);
    // Upgraded SSR reflects the on-screen blue pillar cleanly in both raster & hybrid modes.
    CHECK(label, rasterLeft[2] > rasterLeft[0] + 15.0f);
    CHECK(label, hybridReflLeft[2] > hybridReflLeft[0] * 1.5f);
    CHECK(label, hybridFinalLeft[2] > hybridFinalLeft[0] + 20.0f);
    // Hybrid PT fallback MUST recover the vivid off-screen red ceiling reflection!
    CHECK(label, hybridReflRight[0] > 1.5f);
    CHECK(label, hybridReflRight[0] > hybridReflRight[1] * 4.0f);
    CHECK(label, hybridFinalRight[0] > hybridFinalRight[1] + 60.0f);
    CHECK(label, hybridFinalRight[0] > rasterRight[0] + 60.0f);
    // Glossy SVGF reduces or preserves low variance while keeping red reflection dominant.
    CHECK(label, glossyRight[0] > glossyRight[1] * 2.0f);
    CHECK(label, svgfGlossyStd <= rawGlossyStd + 0.01f);

    // Half-resolution upsampling must not consume the only spatial filter
    // in the performance preset. Check both signal extents and the offscreen hit.
    ApplyHybridQuality(glossyScene.config, mikudancestudio::HybridRtQuality::Performance);
    hybrid.ResetHistory();
    CHECK(label, runFrame(glossyScene, &hybrid, hybridStats, glossyRgba));
    CHECK(label, hybrid.ActiveReflAtrousIterations() == 2u);
    CHECK(label, hybrid.ReadRawReflection(rawGlossy, reason));
    CHECK(label, rawGlossy.size() == ((W + 1) / 2) * ((H + 1) / 2) * 4);
    CHECK(label, hybrid.ReadOutputReflection(svgfGlossy, reason));
    CHECK(label, svgfGlossy.size() == W * H * 4);
    const auto halfRight = PatchMeanRgb(svgfGlossy, W, rightX, rightY, 2);
    CHECK(label, halfRight[0] > halfRight[1] * 2.0f);
    hybrid.CommitFrame();

    Graphics::Destroy(rtFinal);
    Graphics::Destroy(floorMesh);
    Graphics::Destroy(blueMesh);
    Graphics::Destroy(redMesh);
    hybrid.Release();
    lib.Shutdown();
    std::printf("ray_hybrid_ssr_pt[%s]: PASS\n", label);
    return 0;
}

int TestLiveHybridBridge() {
    std::string reason;
    constexpr std::uint32_t W = 128, H = 96;
    const float fovY = 35.0f * 3.14159265f / 180.0f;
    const float aspect = float(W) / float(H);

    mikudancestudio::render::SceneRenderList list;
    list.camera.width = W;
    list.camera.height = H;
    list.camera.nearZ = 0.2f;
    list.camera.farZ = 120.0f;
    const Matrix4x4 view = RayLookAtLH({0.0f, 2.0f, -5.0f}, {0.0f, 0.6f, 2.5f}, {0.0f, 1.0f, 0.0f});
    const Matrix4x4 proj = RayPerspectiveFovLH(fovY, aspect, 0.2f, 120.0f);
    std::memcpy(list.camera.view.data(), view.m, sizeof(view.m));
    std::memcpy(list.camera.projection.data(), proj.m, sizeof(proj.m));
    const Matrix4x4 ident = RayIdentityMatrix();
    std::memcpy(list.camera.world.data(), ident.m, sizeof(ident.m));

    auto addItem = [&](std::uint64_t resId, int subset, const CpuMesh& cpu,
                       std::array<float, 4> diffuse, std::array<float, 3> emissive) {
        auto vres = std::make_shared<mikudancestudio::rhi::ModelReplayResource>();
        vres->key = {resId, 1u};
        vres->kind = mikudancestudio::rhi::ReplayResourceKind::Vertices;
        vres->bytes.resize(cpu.vertices.size() * sizeof(VertexPNU));
        std::memcpy(vres->bytes.data(), cpu.vertices.data(), vres->bytes.size());

        auto ires = std::make_shared<mikudancestudio::rhi::ModelReplayResource>();
        ires->key = {resId + 100u, 1u};
        ires->kind = mikudancestudio::rhi::ReplayResourceKind::Indices;
        ires->indexFormat = mikudancestudio::rhi::IndexFormat::UInt32;
        std::vector<std::uint32_t> idx32(cpu.indices.begin(), cpu.indices.end());
        ires->bytes.resize(idx32.size() * sizeof(std::uint32_t));
        std::memcpy(ires->bytes.data(), idx32.data(), ires->bytes.size());

        mikudancestudio::render::SceneDrawItem item;
        item.sceneObject = 1u;
        item.sceneSubset = subset;
        std::memcpy(item.world.data(), ident.m, sizeof(ident.m));
        item.vertexLayout = mikudancestudio::rhi::VertexLayout::PositionNormalUv;
        item.vertices = vres;
        item.indices = ires;
        item.firstIndex = 0u;
        item.indexCount = static_cast<std::uint32_t>(cpu.indices.size());
        item.material.diffuse = diffuse;
        item.material.emissive = emissive;
        item.material.doubleSided = true;
        list.draws.push_back(std::move(item));
    };

    const CpuMesh floorCpu =
        MakeOrientedQuad({-6.0f, 0.0f, -4.0f}, {6.0f, 0.0f, -4.0f}, {6.0f, 0.0f, 10.0f},
                         {-6.0f, 0.0f, 10.0f}, {0.0f, 1.0f, 0.0f});
    const CpuMesh offscreenRedCpu =
        MakeOrientedQuad({-1.0f, 5.5f, 20.0f}, {10.0f, 5.5f, 20.0f}, {10.0f, 5.5f, -4.0f},
                         {-1.0f, 5.5f, -4.0f}, {0.0f, -1.0f, 0.0f});
    addItem(1001u, 0, floorCpu, {0.95f, 0.95f, 0.95f, 1.0f}, {0.0f, 0.0f, 0.0f});
    addItem(1002u, 1, offscreenRedCpu, {0.95f, 0.05f, 0.05f, 1.0f}, {1.0f, 0.05f, 0.05f});

    RayConfig cfg;
    cfg.sunIntensity = 0.2f;
    cfg.iblIntensity = 0.08f;
    cfg.skyZenithColor = {0.10f, 0.12f, 0.14f};
    cfg.skyHorizonColor = {0.10f, 0.12f, 0.14f};
    cfg.skyGroundColor = {0.06f, 0.06f, 0.06f};
    cfg.enableShadows = true;
    cfg.enableSSDO = true;
    cfg.enableSSR = true;
    cfg.enableSSSS = false;
    cfg.enableBloom = false;
    cfg.enableFog = false;
    cfg.enableOutline = false;
    cfg.aaMode = RayAntiAliasingMode::Off;
    cfg.tonemapOperator = RayTonemapOperator::Reinhard;
    cfg.exposure = 1.0f;
    cfg.vignette = 0.0f;
    cfg.dispersion = 0.0f;
    cfg.hybridRtEnabled = true;
    cfg.hybridRtShadows = true;
    cfg.hybridRtao = true;
    cfg.hybridSurfelGi = true;
    cfg.hybridSsrPtFallback = true;
    cfg.hybridSvgf = true;

    RayMaterialOverride mirrorOv;
    mirrorOv.metalness = 1.0f;
    mirrorOv.smoothness = 0.98f;
    cfg.materialOverrides["0"] = mirrorOv;

    RayMaterialOverride redOv;
    redOv.shadingModel = RayShadingModel::Emissive;
    redOv.albedo = {1.0f, 0.05f, 0.05f};
    redOv.emissiveIntensity = 4.0f;
    cfg.materialOverrides["1"] = redOv;

    mikudancestudio::rhi::RenderFrame outFrame;
    // Startup has a camera but no model. Hybrid RT falls back to the replay path,
    // where both screen-space AO modes need a sampleable half-float history.
    auto empty = list;
    empty.draws.clear();
    auto startup = cfg;
    startup.hybridRtao = false;
    const auto isAoHistory = [](const auto& target) {
        using mikudancestudio::rhi::TextureFormat;
        return target.history && target.description.format == TextureFormat::Rgba16Float;
    };
    for (bool cortao : {false, true}) {
        startup.useCortao = cortao;
        CHECK("startup", BuildRaySceneFrame(empty, startup, outFrame, reason));
        CHECK("startup", mikudancestudio::rhi::ValidateRenderFrame(outFrame));
        CHECK("startup",
              std::any_of(outFrame.targets.begin(), outFrame.targets.end(), isAoHistory));
    }
    // Run 2 consecutive frames to exercise geometry cache reuse + temporal history commit.
    CHECK("bridge", BuildRaySceneFrame(list, cfg, outFrame, reason));
    CHECK("bridge", BuildRaySceneFrame(list, cfg, outFrame, reason));
    CHECK("bridge", outFrame.passes.size() == 1u);
    CHECK("bridge", outFrame.passes[0].name == "ray_hybrid_rt");
    CHECK("bridge", outFrame.passes[0].copy.has_value());
    CHECK("bridge", !outFrame.resources.empty());
    CHECK("bridge", !outFrame.resources[0].texture.levels.empty());
    const auto& pixels = outFrame.resources[0].texture.levels[0].pixels;
    CHECK("bridge", pixels.size() == std::size_t(W) * H * 4u);

    RayCameraParams cam;
    cam.view = view;
    cam.proj = proj;
    int rx = 0, ry = 0;
    CHECK("bridge", ProjectWorldToPixel({1.0f, 0.0f, 0.5f}, cam, W, H, rx, ry));
    std::vector<std::uint8_t> pxCopy(pixels.begin(), pixels.end());
    const auto floorRight = PatchMeanRgba8(pxCopy, W, rx, ry, 2);
    std::printf("ray_hybrid_ssr_pt[bridge]: liveFrame floorRight=(%.1f,%.1f,%.1f)\n", floorRight[0],
                floorRight[1], floorRight[2]);
    CHECK("bridge", floorRight[0] > floorRight[1] + 50.0f);

    // Re-express exactly the same pose with the pivot folded into the
    // object matrices as in MMD. Atmospheric density must stay in world space.
    cfg.enableFog = true;
    cfg.fogDensity = .02f;
    cfg.fogHeightFalloff = .35f;
    // Use an axis-aligned camera so that folding and undoing the pivot
    // preserves the VP matrix exactly even at shadow boundaries.
    const auto fogView = RayLookAtLH({0, 2, -5}, {0, 2, 2}, {0, 1, 0});
    std::copy_n(fogView.m, 16, list.camera.view.begin());
    cfg.hybridSurfelGi = cfg.hybridSsrPtFallback = cfg.hybridRtao = false;
    cfg.enableSSR = false;
    const auto firstFilm = [&]() -> std::vector<std::uint8_t> {
        ResetRayHybridBridge();
        if (!BuildRaySceneFrame(list, cfg, outFrame, reason) || outFrame.resources.empty() ||
            outFrame.passes.front().name != "ray_hybrid_rt")
            return {};
        const auto& data = outFrame.resources.front().texture.levels.front().pixels;
        return {data.begin(), data.end()};
    };
    const auto worldFilm = firstFilm();
    CHECK("fog", !worldFilm.empty());
    list.camera.world[13] = -12.f;
    for (auto& draw : list.draws)
        draw.world = list.camera.world;
    auto undo = ident;
    undo.m[13] = 12.f;
    const auto folded = RayMultiplyMatrix(undo, fogView);
    std::copy_n(folded.m, 16, list.camera.view.begin());
    const auto foldedFilm = firstFilm();
    ResetRayHybridBridge();
    CHECK("fog", foldedFilm.size() == worldFilm.size());
    double error = 0;
    for (std::size_t i = 0; i < worldFilm.size(); ++i)
        error += std::abs(int(worldFilm[i]) - int(foldedFilm[i]));
    std::printf("ray_hybrid_ssr_pt[fog]: pivot MAE %.4f\n", error / worldFilm.size());
    CHECK("fog", error / worldFilm.size() < 1.0);
    std::printf("ray_hybrid_ssr_pt[bridge]: PASS\n");
    return 0;
}

} // namespace

int main() {
    if (int rc = TestSsrPtConfigRoundTrip(); rc != 0)
        return rc;

    int ran = 0;
    for (const auto [dev, name] : {std::pair{GraphicsDeviceType::Direct3D11, "d3d11"},
                                   std::pair{GraphicsDeviceType::Direct3D12, "d3d12"},
                                   std::pair{GraphicsDeviceType::Vulkan, "vulkan"}}) {
        const int rc = RunBackend(dev, name);
        if (rc == 77)
            continue;
        if (rc != 0)
            return rc;
        ++ran;
    }
    if (ran == 0) {
        std::printf("ray_hybrid_ssr_pt: skipped (no Compute + Rgba16Float GPU backend)\n");
        return 77;
    }
    if (int rc = TestLiveHybridBridge(); rc != 0)
        return rc;
    return 0;
}
