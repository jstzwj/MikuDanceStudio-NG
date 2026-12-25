// Stage 3 Ray-MMD RenderGraphPass Unit Tests + Full 19-Pass End-to-End A/B Tests
// (MikuDanceStudio DX9/Wine vs MikuDanceStudio-NG Vulkan RHI)
//
// Covers Passes 15 - 19 & BuildRayPipelineGraph:
//   15. RayBokehDOFPass            (bokeh_dof.bin)
//   16. RayEyeAdaptationPass       (eye_adaptation.bin)
//   17. RayBloomGlarePass          (bloom_glare.bin)
//   18. RayTonemapColorGradingPass (tonemap_grading.bin)
//   19. RayAntiAliasingPass        (anti_aliasing.bin)

#include "ray_stage_oracle.hpp"
#include "ray/ray_texture_io.hpp"

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;
using namespace mikudancestudio::ray::test_util;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_stage3_passes_test FAILED at line %d: %s\n", line, what);
    return line;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

// RGBM multipliers are independent of color. The same radiance encoded
// two ways must remain constant even at the seam and the two poles.
int CheckEnvironmentLevels() {
    LoadedRayImage map;
    map.width = 128;
    map.height = 64;
    map.rgbmMaxRange = 8.f;
    map.rgba8.resize(map.width * map.height * 4);
    for (unsigned i = 0; i < map.width * map.height; ++i) {
        const unsigned m = i % 2 ? 1 : 2;
        map.rgba8[i * 4] = std::uint8_t(96 * m);
        map.rgba8[i * 4 + 1] = std::uint8_t(48 * m);
        map.rgba8[i * 4 + 2] = std::uint8_t(24 * m);
        map.rgba8[i * 4 + 3] = std::uint8_t(160 / m);
    }
    const auto original = map;
    CHECK(PrefilterRayEnvironment(map) == original.height);
    CHECK(map.height == original.height + 160);
    CHECK(std::equal(original.rgba8.begin(), original.rgba8.end(), map.rgba8.begin()));
    const auto decode = [&](unsigned row, unsigned x, unsigned c) {
        const auto* pixel = &map.rgba8[4 * (row * map.width + x)];
        return float(pixel[c] * pixel[3]) * map.rgbmMaxRange / (255.f * 255.f);
    };
    unsigned offset = original.height;
    for (unsigned h : {64u, 32u, 16u, 16u, 16u, 16u}) {
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < 2 * h; ++x)
                for (unsigned c = 0; c < 3; ++c)
                    CHECK(std::abs(decode(offset + y, x, c) - decode(0, 0, c)) < .01f);
        offset += h;
    }
    CHECK(offset == map.height);

    // Two equally bright stripes on either side of the +Z wrap.
    map = original;
    for (unsigned y = 0; y < map.height; ++y)
        for (unsigned x = 0; x < map.width; ++x) {
            const unsigned i = (y * map.width + x) * 4;
            map.rgba8[i] = x < 4 || x >= map.width - 4 ? 255 : 0;
            map.rgba8[i + 1] = map.rgba8[i + 2] = 0;
            map.rgba8[i + 3] = 255;
        }
    CHECK(PrefilterRayEnvironment(map) == original.height);
    offset = original.height;
    float previous = 8.f;
    for (unsigned h : {64u, 32u, 16u, 16u, 16u, 16u}) {
        const auto left = decode(offset + h / 2, 0, 0);
        const auto right = decode(offset + h / 2, 2 * h - 1, 0);
        CHECK(std::abs(left - right) < .12f);
        CHECK(left > decode(offset + h / 2, h, 0) && left < previous);
        previous = left;
        offset += h;
    }
    // A longitudinal wedge of half-angle pi/16 seen from its center
    // integrates to sin(pi/16) under the normalized cosine kernel.
    CHECK(std::abs(previous - 8.f * std::sin(3.14159265f / 16)) < .08f);
    return 0;
}

int RunStage3Tests(const std::string& mode) {
    CHECK(CheckEnvironmentLevels() == 0);
    std::string reason;
    auto hostPtr = GraphicsHost::CreateOffscreen(128, 96, GraphicsDeviceType::Vulkan, reason);
    if (!hostPtr) {
        std::printf("ray_stage3_passes_test skipped: Vulkan unavailable (%s)\n", reason.c_str());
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
    constexpr std::uint32_t halfW = W / 2, halfH = H / 2;
    const auto scene = MakeOracleScene(W, H, sphere, ground, glass, lib);

    const auto rtBokeh =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtEye =
        Graphics::CreateRenderTexture(TargetDesc(1, 1, GraphicsFormat::R32Float), reason);
    const auto rtBloom = Graphics::CreateRenderTexture(
        TargetDesc(halfW, halfH, GraphicsFormat::Rgba16Float), reason);
    const auto rtTonemap =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtFinal =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtSink =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(rtBokeh && rtEye && rtBloom && rtTonemap && rtFinal && rtSink);

    auto runFullPipeline = [&](const RaySceneInputs& sc, bool captureAux,
                               std::vector<std::uint8_t>& outFinal) -> bool {
        RenderGraph graph;
        if (!graph.Begin(reason))
            return false;
        RayGraphHandles h;
        RayPipelineImports imports;
        if (captureAux) {
            imports.bokehOut = rtBokeh;
            imports.eyeAdaptOut = rtEye;
            imports.bloomComp = rtBloom;
            imports.tonemapLdr = rtTonemap;
        }
        imports.finalOutput = rtFinal;
        if (!BuildRayPipelineGraph(graph, lib, sc, h, imports))
            return false;
        if (captureAux) {
            // Keep bokehOut and eyeAdaptOut live even when enableBokehDOF/enableEyeAdaptation are false
            const auto gSink = graph.ImportTexture(rtSink);
            auto sink = graph.AddPass("Stage3AuxSink");
            sink.ReadTexture(h.bokehOut);
            sink.ReadTexture(h.eyeAdapt);
            sink.ReadTexture(h.finalAa);
            sink.UseColorBuffer(gSink, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
            graph.SetFinalOutput(gSink);
        }
        if (!graph.End(reason))
            return false;
        if (!graph.Execute(nullptr, &reason))
            return false;
        RenderTargetReadback rb;
        if (!host.ReadTarget(rtFinal, rb, reason))
            return false;
        outFinal = rb.bytes;
        return true;
    };

    // Unit test 1: Full 19-pass determinism
    std::vector<std::uint8_t> runA, runB;
    if (!runFullPipeline(scene, true, runA)) {
        std::printf("runFullPipeline(A) failed: %s\n", reason.c_str());
        return 1;
    }
    if (!runFullPipeline(scene, true, runB)) {
        std::printf("runFullPipeline(B) failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(runA == runB);
    std::printf("  [PASS] Full 19-pass RayPipelineRenderGraph executes & is byte-deterministic\n");

    // Unit test 2: All 7 filmic tonemap operators produce valid distinct outputs
    {
        std::vector<std::uint8_t> prev;
        for (int op = 0; op <= 6; ++op) {
            auto sc = scene;
            sc.config.tonemapOperator = static_cast<RayTonemapOperator>(op);
            std::vector<std::uint8_t> cur;
            CHECK(runFullPipeline(sc, false, cur));
            CHECK(cur.size() == W * H * 4);
            if (op > 0)
                CHECK(cur != prev);
            prev = std::move(cur);
        }
        std::printf("  [PASS] All 7 filmic tonemap operators (Linear..NaughtyDog) verified\n");
    }

    // Unit test 3: All AA modes (Off, FXAA, SMAAHigh, TAA) & feature toggles (Bokeh, AutoExp, NoBloom)
    {
        for (auto mode : {RayAntiAliasingMode::Off, RayAntiAliasingMode::FXAA,
                          RayAntiAliasingMode::SMAAHigh, RayAntiAliasingMode::TAA}) {
            auto sc = scene;
            sc.config.aaMode = mode;
            sc.config.enableBokehDOF = (mode == RayAntiAliasingMode::TAA);
            sc.config.enableEyeAdaptation = (mode == RayAntiAliasingMode::SMAAHigh);
            std::vector<std::uint8_t> out;
            CHECK(runFullPipeline(sc, false, out));
            CHECK(out.size() == W * H * 4);
        }
        // Minimal toggles off
        auto minSc = scene;
        minSc.config.enableShadows = false;
        minSc.config.enableSSDO = false;
        minSc.config.enableSSSS = false;
        minSc.config.enableSSR = false;
        minSc.config.enableBloom = false;
        minSc.config.enableFog = false;
        minSc.config.enableOutline = false;
        std::vector<std::uint8_t> minOut;
        CHECK(runFullPipeline(minSc, false, minOut));
        CHECK(minOut.size() == W * H * 4);
        std::printf("  [PASS] All AA modes & pipeline feature toggles verified\n");
    }

    // Unit test 4: Odd-dimension full 19-pass pipeline (127x95)
    {
        auto oddSc = MakeOracleScene(127, 95, sphere, ground, glass, lib);
        oddSc.config.shadowMapSize = 64;
        oddSc.config.enableBokehDOF = true;
        oddSc.config.enableEyeAdaptation = true;
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        RayGraphHandles oh;
        CHECK(BuildRayPipelineGraph(graph, lib, oddSc, oh));
        CHECK(graph.End(reason));
        CHECK(graph.Execute(nullptr, &reason));
        std::printf("  [PASS] Full 19-pass odd-dimension (127x95) pipeline verified\n");
    }

    // Unit test 5: Full feature-parity suite (4-cascade dynamic PSSM, HDR skybox/IBL,
    // material PBR maps + .txt overrides, spot shadow + IES LUT, 3-pass SMAA, cross-frame TAA)
    {
        // 5a. Dynamic frustum-fitted 4-cascade PSSM with texel snapping
        auto dynSc = scene;
        dynSc.useCustomCascades = false;
        dynSc.config.dynamicCascadeFit = true;
        Matrix4x4 lView{};
        std::array<Matrix4x4, 4> cProj{}, cVP{};
        RayComputeSunCascades(dynSc, lView, cProj, cVP);
        CHECK(std::fabs(cProj[3].m[0] - cProj[2].m[0]) > 1e-5f);
        std::vector<std::uint8_t> dynOut;
        CHECK(runFullPipeline(dynSc, false, dynOut));
        CHECK(dynOut.size() == W * H * 4);

        // 5b. HDR Radiance .hdr equirectangular skybox + prefiltered IBL
        const std::filesystem::path scratchDir =
            std::filesystem::path(MDS_TEST_SOURCE_DIR) / "out" / "scratch" / "ray_feat_test";
        std::filesystem::create_directories(scratchDir);
        const std::filesystem::path hdrPath = scratchDir / "test_env.hdr";
        {
            // Minimal uncompressed Radiance RGBE .hdr (16x8, bright warm top, cool bottom)
            std::ofstream hf(hdrPath, std::ios::binary);
            hf << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 16\n";
            for (int y = 0; y < 8; ++y) {
                for (int x = 0; x < 16; ++x) {
                    const bool top = (y < 4);
                    // RGBE: bright warm orange top (~4.0, 2.0, 0.5), deep blue bottom (~0.1, 0.2, 0.6)
                    const std::uint8_t pix[4] = {top ? std::uint8_t{255} : std::uint8_t{42},
                                                 top ? std::uint8_t{128} : std::uint8_t{85},
                                                 top ? std::uint8_t{32} : std::uint8_t{240},
                                                 top ? std::uint8_t{130} : std::uint8_t{128}};
                    hf.write(reinterpret_cast<const char*>(pix), 4);
                }
            }
        }
        LoadedRayImage envImg;
        CHECK(LoadRayEnvironmentImage(hdrPath, envImg, reason));
        CHECK(envImg.width == 16 && envImg.height == 8 && envImg.rgbmMaxRange >= 1.5f);
        const auto sourceRows = PrefilterRayEnvironment(envImg);
        CHECK(sourceRows == 8 && envImg.height == 28);
        TextureDesc envTd;
        envTd.width = envImg.width;
        envTd.height = envImg.height;
        envTd.format = GraphicsFormat::Rgba8Unorm;
        const auto envTex =
            Graphics::CreateTexture(envTd, {envImg.rgba8.data(), envImg.rgba8.size()}, reason);
        CHECK(envTex.value != 0);

        auto hdrSc = scene;
        hdrSc.skyboxTexture = envTex;
        hdrSc.skyboxSourceHeight = sourceRows;
        hdrSc.skyboxMaxRange = envImg.rgbmMaxRange;
        hdrSc.config.skyboxExposure = 1.2f;
        std::vector<std::uint8_t> hdrOut;
        CHECK(runFullPipeline(hdrSc, false, hdrOut));
        CHECK(hdrOut != runA);
        Graphics::Destroy(envTex);

        // 5c. Per-material PBR maps (normal, roughness, metallic, AO, emissive, parallax) + .txt parse
        RayConfig matCfg;
        const std::string matTxt = "skybox_texture = test_env.hdr\n"
                                   "dynamic_cascade_fit = true\n"
                                   "light0_cast_shadow = true\n"
                                   "light0_ies_profile = spot.ies\n"
                                   "material.0.shading_model = clearcoat\n"
                                   "material.0.normal_scale = 1.4\n"
                                   "material.0.parallax_scale = 0.03\n"
                                   "material.0.normal_map = n.png\n"
                                   "material.0.roughness_map = r.png\n"
                                   "material.0.metallic_map = m.png\n"
                                   "material.0.ao_map = ao.png\n"
                                   "material.0.emissive_map = em.png\n"
                                   "material.0.height_map = h.png\n";
        CHECK(ParseRayConfigText(matTxt, matCfg));
        CHECK(matCfg.skyboxTexturePath == "test_env.hdr");
        CHECK(matCfg.lights[0].castShadow == true);
        CHECK(matCfg.lights[0].iesProfilePath == "spot.ies");
        CHECK(matCfg.materialOverrides.count("0") == 1);
        CHECK(matCfg.materialOverrides["0"].shadingModel == RayShadingModel::ClearCoat);
        CHECK(matCfg.materialOverrides["0"].normalMapPath == "n.png");
        CHECK(matCfg.materialOverrides["0"].heightMapPath == "h.png");

        std::vector<std::uint8_t> bumpPx(16 * 16 * 4);
        for (int i = 0; i < 16 * 16; ++i) {
            bumpPx[i * 4 + 0] = (i & 1) ? 210u : 45u;
            bumpPx[i * 4 + 1] = 160u;
            bumpPx[i * 4 + 2] = 235u;
            bumpPx[i * 4 + 3] = 255u;
        }
        TextureDesc matTd;
        matTd.width = 16;
        matTd.height = 16;
        matTd.format = GraphicsFormat::Rgba8Unorm;
        const auto pbrTex = Graphics::CreateTexture(matTd, {bumpPx.data(), bumpPx.size()}, reason);
        CHECK(pbrTex.value != 0);
        auto pbrSc = scene;
        pbrSc.draws[0].normalTexture = pbrTex;
        pbrSc.draws[0].roughnessTexture = pbrTex;
        pbrSc.draws[0].metallicTexture = pbrTex;
        pbrSc.draws[0].aoTexture = pbrTex;
        pbrSc.draws[0].emissiveTexture = pbrTex;
        pbrSc.draws[0].heightTexture = pbrTex;
        pbrSc.draws[0].material.normalScale = 1.2f;
        pbrSc.draws[0].material.parallaxScale = 0.02f;
        std::vector<std::uint8_t> pbrOut;
        CHECK(runFullPipeline(pbrSc, false, pbrOut));
        CHECK(pbrOut != runA);
        Graphics::Destroy(pbrTex);

        // 5d. Spot light shadow map (RayLightShadowPass) + ASCII .ies profile LUT
        const std::filesystem::path iesPath = scratchDir / "test_spot.ies";
        {
            std::ofstream lf(iesPath);
            lf << "IESNA:LM-63-2002\nTILT=NONE\n"
               << "1 1000 1 5 1 1 2 0.1 0.1 0.1 1 1 10\n"
               << "0 20 45 90 180\n0\n1000 700 200 10 0\n";
        }
        LoadedRayImage iesImg;
        CHECK(LoadRayIesProfileImage(iesPath, iesImg, reason));
        CHECK(iesImg.width == 256 && iesImg.height == 1);
        TextureDesc iesTd;
        iesTd.width = iesImg.width;
        iesTd.height = iesImg.height;
        iesTd.format = GraphicsFormat::Rgba8Unorm;
        const auto iesTex =
            Graphics::CreateTexture(iesTd, {iesImg.rgba8.data(), iesImg.rgba8.size()}, reason);
        CHECK(iesTex.value != 0);
        auto spotSc = scene;
        spotSc.extraLights.clear();
        spotSc.config.lights[0].enabled = true;
        spotSc.config.lights[0].type = RayLightType::Spot;
        spotSc.config.lights[0].worldPosition = {-2.0f, 3.5f, -3.5f};
        spotSc.config.lights[0].worldDirection = {0.3f, -0.5f, 0.8f};
        spotSc.config.lights[0].color = {1.0f, 0.85f, 0.55f};
        spotSc.config.lights[0].intensity = 12.0f;
        spotSc.config.lights[0].range = 25.0f;
        spotSc.config.lights[0].castShadow = true;
        spotSc.config.lights[0].iesStrength = 1.0f;
        spotSc.lightIesTextures[0] = iesTex;
        std::vector<std::uint8_t> spotOut;
        CHECK(runFullPipeline(spotSc, false, spotOut));
        CHECK(spotOut != runA);
        Graphics::Destroy(iesTex);

        // Each caster must survive a permutation of the atlas (one spot, six point faces).
        auto dual = spotSc;
        dual.lightIesTextures = {};
        auto left = dual.config.lights[0];
        left.iesStrength = 0.0f;
        left.color = {1.0f, 0.0f, 0.0f};
        auto right = left;
        right.worldPosition[0] *= -1.0f;
        right.type = RayLightType::Point;
        right.color = {0.0f, 0.0f, 1.0f};
        dual.extraLights = {left, right};
        dual.lightShadowMapSize = 128;
        std::vector<std::uint8_t> both, swapped, single;
        CHECK(runFullPipeline(dual, false, both));
        std::swap(dual.extraLights[0], dual.extraLights[1]);
        CHECK(runFullPipeline(dual, false, swapped));
        CHECK(swapped == both);
        for (auto& light : dual.extraLights) {
            light.castShadow = false;
            CHECK(runFullPipeline(dual, false, single));
            CHECK(single != both);
            light.castShadow = true;
        }

        // 5e. True 3-pass LUT SMAA vs Off & Cross-frame Halton-jittered TAA (2 frames)
        auto offSc = scene;
        offSc.config.aaMode = RayAntiAliasingMode::Off;
        auto smaaSc = scene;
        smaaSc.config.aaMode = RayAntiAliasingMode::SMAAUltra;
        std::vector<std::uint8_t> offOut, smaaOut;
        CHECK(runFullPipeline(offSc, false, offOut));
        CHECK(runFullPipeline(smaaSc, false, smaaOut));
        CHECK(smaaOut != offOut);

        auto taaSc0 = scene;
        taaSc0.config.aaMode = RayAntiAliasingMode::TAA;
        taaSc0.taaJitterUv = RayHaltonJitterUv(0, W, H);
        taaSc0.camera.proj = RayApplyProjectionJitter(scene.camera.proj, taaSc0.taaJitterUv);
        std::vector<std::uint8_t> taaOut0, taaOut1;
        CHECK(runFullPipeline(taaSc0, false, taaOut0));
        auto taaSc1 = scene;
        taaSc1.config.aaMode = RayAntiAliasingMode::TAA;
        taaSc1.taaJitterUv = RayHaltonJitterUv(1, W, H);
        taaSc1.camera.proj = RayApplyProjectionJitter(scene.camera.proj, taaSc1.taaJitterUv);
        CHECK(runFullPipeline(taaSc1, false, taaOut1));
        CHECK(taaOut1 != taaOut0);

        std::filesystem::remove_all(scratchDir);
        std::printf(
            "  [PASS] Full feature-parity suite (4-PSSM, HDR IBL, PBR maps, SpotShadow+IES, 3-pass SMAA, Jittered TAA)\n");
    }

    // Re-run 128x96 full pipeline with aux capture for cross-engine A/B verification.
    // The DX9 oracle captured the original single-layer alpha G-Buffer path, so
    // the A/B run explicitly selects that mode; the hybrid forward path above is
    // covered by ray_transparent_order_test.
    auto oracleScene = scene;
    oracleScene.config.transparentForward = false;
    CHECK(runFullPipeline(oracleScene, true, runA));

    // Cross-engine A/B comparison vs MikuDanceStudio DX9 Wine oracle
    CHECK(visual::CheckStage(
        host, "stage3", mode,
        {
            {"Pass15:RayBokehDOFPass", "bokeh_dof.bin", rtBokeh, GraphicsFormat::Rgba16Float, 0.08},
            {"Pass16:RayEyeAdaptationPass", "eye_adaptation.bin", rtEye, GraphicsFormat::R32Float,
             0.05},
            {"Pass17:RayBloomGlarePass", "bloom_glare.bin", rtBloom, GraphicsFormat::Rgba16Float,
             0.03},
            {"Pass18:RayTonemapColorGrading", "tonemap_grading.bin", rtTonemap,
             GraphicsFormat::Rgba8Unorm, 0.03},
            {"Pass19:RayAntiAliasingPass(Full)", "anti_aliasing.bin", rtFinal,
             GraphicsFormat::Rgba8Unorm, 0.03},
        }));

    for (auto rt : {rtBokeh, rtEye, rtBloom, rtTonemap, rtFinal, rtSink})
        Graphics::Destroy(rt);
    Graphics::Destroy(sphere);
    Graphics::Destroy(ground);
    Graphics::Destroy(glass);
    lib.Shutdown();
    hostPtr.reset();
    std::printf("ray_stage3_passes_test ALL PASSED\n");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    return visual::RunStage(argc, argv, RunStage3Tests);
}
