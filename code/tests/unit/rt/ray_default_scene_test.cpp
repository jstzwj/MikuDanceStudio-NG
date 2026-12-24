// End-to-end integration test for MikuDanceStudio-NG's new default Ray-MMD
// rendering path vs Legacy MMD Toon path + plain-text `.txt` config loading
// on a real PMX character model (Sour Miku) with AMD RADV / Vulkan RHI.

#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/scene_editor_overlay.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace mikudancestudio;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_default_scene_test FAILED at line %d: %s\n", line, what);
    return line;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

bool WriteRawRgba(const std::filesystem::path& path, const std::vector<std::uint8_t>& rgba) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream f(path, std::ios::binary);
    if (!f)
        return false;
    f.write(reinterpret_cast<const char*>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
    return bool(f);
}

int CheckVisibility(const char* gpu = nullptr) {
    render::SceneRenderList list;
    list.camera.width = 320;
    list.camera.height = 240;
    const float positions[3][8] = {
        {-.9f, -.9f, 0, 0, 0, -1, 0, 0},
        {0, .9f, 0, 0, 0, -1, 0, 0},
        {.9f, -.9f, 0, 0, 0, -1, 0, 0},
    };
    auto vertices = std::make_shared<rhi::ModelReplayResource>();
    vertices->key = {9001, 1};
    vertices->bytes = rhi::SnapshotBytes::CopySealed(positions, sizeof(positions));
    const std::uint16_t order[]{0, 1, 2};
    auto indices = std::make_shared<rhi::ModelReplayResource>();
    indices->kind = rhi::ReplayResourceKind::Indices;
    indices->key = {9002, 1};
    indices->bytes = rhi::SnapshotBytes::CopySealed(order, sizeof(order));
    auto add = [&](float x, float z, float scale) {
        render::SceneDrawItem draw;
        draw.vertices = vertices;
        draw.indices = indices;
        draw.indexCount = 3;
        draw.material.doubleSided = true;
        draw.world[0] = draw.world[5] = scale;
        draw.world[12] = x;
        draw.world[14] = z;
        list.draws.push_back(draw);
    };
    add(0, .25f, 1.f);   // opaque blocker
    add(0, .75f, .1f);   // fully behind it
    add(2, .5f, .1f);    // outside the camera
    add(.95f, .5f, .2f); // straddles the right plane
    ray::RayConfig config;
    config.enableShadows = true;
    config.aaMode = ray::RayAntiAliasingMode::Off;
    rhi::RenderFrame frame;
    std::string reason;
    if (gpu) {
        rhi::BackendOptions options;
        options.backend = std::string(gpu) == "vulkan"  ? rhi::Backend::Vulkan
                          : std::string(gpu) == "d3d11" ? rhi::Backend::D3D11
                                                        : rhi::Backend::D3D12;
        for (unsigned i = 0; i < 32; ++i)
            add(0, .75f, .06f);
        add(0, .1f, .06f);
        bool dispatched = false;
        const auto hiz = [&](const auto& rows, unsigned count, auto& hidden) {
            dispatched = rt::DispatchHiZ(options, rows, count, hidden);
            return dispatched;
        };
        CHECK(ray::BuildRaySceneFrame(list, config, frame, reason, nullptr, hiz));
        CHECK(dispatched);
        bool gbuffer = false;
        for (const auto& pass : frame.passes)
            if (pass.colors.size() == 4 && !pass.draws.empty()) {
                CHECK(pass.draws.size() == 3);
                gbuffer = true;
            }
        CHECK(gbuffer);
        auto backend =
            rhi::CreateOffscreenBackendDevice(list.camera.width, list.camera.height, options);
        CHECK(backend);
        rhi::SceneRenderer renderer(*backend.device);
        std::vector<uint8_t> serial;
        for (unsigned iteration = 0; iteration < 6; ++iteration) {
            if (iteration == 1) {
                for (auto& pass : frame.passes) {
                    if (pass.colors.size() != 4 || pass.draws.empty())
                        continue;
                    // The nearest opaque surface wins. Repeating these draws
                    // exercises both halves of a native parallel command list.
                    const auto draws = pass.draws;
                    for (unsigned i = 1; i < 32; ++i)
                        pass.draws.insert(pass.draws.end(), draws.begin(), draws.end());
                }
            }
            rhi::PreparedModelFrame prepared;
            rhi::CompletionToken token;
            CHECK(renderer.Prepare(1, frame, prepared));
            CHECK(renderer.Submit(prepared, token));
            rhi::AttachmentReadback pixels;
            CHECK(renderer.ReadTarget(1, frame.finalColor, pixels));
            CHECK(pixels.bytes.size() == 320 * 240 * 4);
            if (!iteration)
                serial = std::move(pixels.bytes);
            else
                CHECK(serial == pixels.bytes);
        }
        return 0;
    }
    for (bool doubleSided : {true, false}) {
        list.draws.front().material.doubleSided = doubleSided;
        CHECK(ray::BuildRaySceneFrame(list, config, frame, reason));
        unsigned cascades = 0;
        bool gbuffer = false;
        for (const auto& pass : frame.passes) {
            if (pass.colors.size() == 4 && !pass.draws.empty()) {
                CHECK(pass.draws.size() == (doubleSided ? 2u : 3u));
                gbuffer = true;
            }
            if (pass.depthStencil && pass.draws.size() == list.draws.size() &&
                pass.draws.front().vertices.id == vertices->key.id)
                ++cascades;
        }
        CHECK(gbuffer && cascades == 4);
    }
    return 0;
}

int Run() {
    // Verify default SceneDisplayOptions selects RayDefault
    SceneDisplayOptions defaultDisplay;
    CHECK(defaultDisplay.renderPath == SceneRenderPath::RayDefault);
    CHECK(ray::ResolveSceneRenderPath(defaultDisplay) == SceneRenderPath::RayDefault);

    SceneDisplayOptions legacyDisplay;
    legacyDisplay.renderPath = SceneRenderPath::Legacy;
    CHECK(ray::ResolveSceneRenderPath(legacyDisplay) == SceneRenderPath::Legacy);

    const std::filesystem::path srcRoot(MDS_TEST_SOURCE_DIR);
    const std::filesystem::path pmmPath =
        srcRoot / "out" / "evidence" / "ui-launch" / "miku-shot.pmm";
    const auto* configuredModel = std::getenv("MDS_TEST_MODEL");
    const std::filesystem::path modelPath =
        configuredModel
            ? std::filesystem::u8path(configuredModel)
            : std::filesystem::path("/home/xiahan/Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (!std::filesystem::is_regular_file(modelPath)) {
        CHECK(!configuredModel);
        std::printf("ray_default_scene_test skipped: Sour Miku model not present\n");
        return 77;
    }

    editor::EditorSession session;
    std::string reason;
    if (!configuredModel && std::filesystem::is_regular_file(pmmPath)) {
        if (!session.Open(pmmPath, reason)) {
            std::printf("Open(%s) failed: %s\n", pmmPath.string().c_str(), reason.c_str());
            return 1;
        }
    } else {
        CHECK(session.New(reason));
        if (!session.ImportModel(modelPath, reason)) {
            std::printf("ImportModel(%s) failed: %s\n", modelPath.u8string().c_str(),
                        reason.c_str());
            return 1;
        }
        CHECK(session.Edit(
            "camera",
            [](auto& doc, std::string&) {
                auto& key = doc.cameraKeys.dense.front();
                key.eye = {0.0f, 10.0f, 0.0f};
                key.target = {0.0f, 0.0f, 0.0f};
                key.distance = -45.0f;
                key.fov = 30;
                key.parentModel = -1;
                key.parentBone = -1;
                return true;
            },
            reason));
        CHECK(session.SelectModel(255, reason));
    }
    CHECK(session.PrepareView(reason));

    constexpr unsigned W = 640, H = 480;
    rhi::BackendOptions opts;
    opts.backend = rhi::Backend::Vulkan;
    auto backend = rhi::CreateOffscreenBackendDevice(W, H, opts);
    if (!backend) {
        std::printf("ray_default_scene_test skipped: Vulkan unavailable (%s)\n",
                    backend.reason.c_str());
        return 77;
    }

    const std::filesystem::path assetsDir(MDS_TEST_ASSETS_DIR);
    rhi::FileAssetSource builtins(assetsDir);
    render::SceneRenderSources sources;
    sources.models = session.Assets().modelPaths;
    for (const auto& [slot, p] : session.Assets().modelTexturePaths)
        sources.models[slot] = p;
    sources.accessories = session.Assets().accessoryPaths;
    sources.modelToons = session.Assets().modelToons;
    sources.sharedToons = assetsDir;

    render::SceneFrameProducer producer;
    if (!producer.Load(session.Runtime(), sources, builtins, reason)) {
        std::printf("producer.Load failed: %s\n", reason.c_str());
        return 1;
    }

    render::SceneEditorOverlay overlay;
    CHECK(overlay.Load(builtins, reason));

    render::SceneRenderSettings settings;
    settings.width = W;
    settings.height = H;
    settings.editorModel = 255;

    // 0. Extract renderer-agnostic SceneRenderList FIRST (before BuildLegacy) to
    // prove RayDefault never requires BuildLegacy or CPU outline extrusion, and
    // switching to BuildLegacy on the same frame still succeeds cleanly.
    render::SceneRenderList sceneList;
    CHECK(producer.ExtractScene(session.Runtime(), settings, sceneList, reason));
    CHECK(!sceneList.draws.empty());
    rhi::RenderFrame legacyFrame;
    CHECK(producer.BuildLegacy(session.Runtime(), settings, legacyFrame, reason));

    // 1. Render Legacy MMD Toon path
    rhi::SceneRenderer renderer(*backend.device);
    auto renderAndRead = [&](const rhi::RenderFrame& frame, std::uint64_t sceneId,
                             std::vector<std::uint8_t>& outPixels) -> bool {
        rhi::PreparedModelFrame prepared;
        rhi::CompletionToken token;
        auto res = renderer.Prepare(sceneId, frame, prepared);
        if (res)
            res = renderer.Submit(prepared, token);
        if (!res) {
            reason = res.reason;
            return false;
        }
        rhi::AttachmentReadback rb;
        if (!renderer.ReadTarget(sceneId, frame.finalColor, rb)) {
            reason = "readback_failed";
            return false;
        }
        outPixels = std::move(rb.bytes);
        return true;
    };

    std::vector<std::uint8_t> legacyPixels, rayDefaultPixels, rayCustomPixels;
    CHECK(renderAndRead(legacyFrame, 1, legacyPixels));
    CHECK(legacyPixels.size() == W * H * 4);

    // 2. Render Ray-MMD Default path directly from SceneRenderList (+ editor grid/axis overlay)
    ray::RayConfig defaultCfg;
    rhi::RenderFrame rayDefaultFrame;
    if (!ray::BuildRaySceneFrame(sceneList, defaultCfg, rayDefaultFrame, reason)) {
        std::printf("BuildRaySceneFrame(default) failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(overlay.Append(session.Runtime(), settings, {}, false, rayDefaultFrame, reason));
    if (!renderAndRead(rayDefaultFrame, 2, rayDefaultPixels)) {
        std::printf("renderAndRead(rayDefault) failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(rayDefaultPixels.size() == W * H * 4);
    CHECK(rayDefaultPixels != legacyPixels);

    // 3. Render Ray-MMD driven by plain-text `.txt` config (warm sunset + ACES + stronger bloom)
    auto outDir = srcRoot / "out" / "evidence" / "ui-launch";
    if (configuredModel)
        outDir /= "ray-model";
    const auto customTxtPath = outDir / "test-sunset.ray.txt";
    {
        std::filesystem::create_directories(customTxtPath.parent_path());
        std::ofstream tf(customTxtPath);
        tf << "# Custom Ray-MMD plain-text configuration\n"
           << "tonemap_operator = aces\n"
           << "exposure = 1.35\n"
           << "color_temperature = 5200\n"
           << "sun_color = 1.0, 0.82, 0.65\n"
           << "sun_intensity = 2.8\n"
           << "sky_zenith_color = 0.16, 0.22, 0.48\n"
           << "sky_horizon_color = 0.92, 0.56, 0.36\n"
           << "bloom_intensity = 0.55\n"
           << "bloom_threshold = 0.75\n"
           << "vignette = 0.30\n";
    }
    SceneDisplayOptions customDisplay;
    customDisplay.rayConfigPath = customTxtPath.string();
    const auto customCfg = ray::ResolveRayConfig(customDisplay);
    CHECK(customCfg.tonemapOperator == ray::RayTonemapOperator::ACES);
    CHECK(std::abs(customCfg.colorTemperatureKelvin - 5200.0f) < 1.0f);

    rhi::RenderFrame rayCustomFrame;
    CHECK(ray::BuildRaySceneFrame(legacyFrame, customCfg, W, H, rayCustomFrame, reason));
    CHECK(renderAndRead(rayCustomFrame, 3, rayCustomPixels));
    CHECK(rayCustomPixels.size() == W * H * 4);
    CHECK(rayCustomPixels != rayDefaultPixels);

    // Dump raw RGBA for PNG visual inspection in out/evidence/ui-launch/
    if (configuredModel) {
        // The DX9 oracle below is specific to Sour Miku and its own framing.
        CHECK(ray::SupportsRayDefault(sceneList));
        auto hybridDisplay = defaultDisplay;
        hybridDisplay.hybridRt.overrideActive = hybridDisplay.hybridRt.enabled = true;
        hybridDisplay.hybridRt.quality = HybridRtQuality::Balanced;
        rhi::RenderFrame hybrid;
        CHECK(ray::BuildRaySceneFrame(sceneList, ray::ResolveRayConfig(hybridDisplay), hybrid,
                                      reason));
        CHECK(!hybrid.passes.empty() && hybrid.passes.front().name == "ray_hybrid_rt");
        std::vector<std::uint8_t> hybridPixels;
        CHECK(renderAndRead(hybrid, 4, hybridPixels));
        CHECK(hybridPixels.size() == W * H * 4 && hybridPixels != legacyPixels);
        CHECK(WriteRawRgba(outDir / "hybrid.rgba", hybridPixels));
        CHECK(WriteRawRgba(outDir / "legacy.rgba", legacyPixels));
        CHECK(WriteRawRgba(outDir / "ray-default.rgba", rayDefaultPixels));
        CHECK(WriteRawRgba(outDir / "ray-sunset.rgba", rayCustomPixels));
        return 0;
    }
    WriteRawRgba(outDir / "miku-legacy-640x480.rgba", legacyPixels);
    WriteRawRgba(outDir / "miku-ray-default-640x480.rgba", rayDefaultPixels);
    WriteRawRgba(outDir / "miku-ray-sunset-txt-640x480.rgba", rayCustomPixels);

    // 4. True Cross-Engine A/B Test: MikuDanceStudio + real ~/Public/ray-mmd (Wine/DX9)
    //    vs MikuDanceStudio-NG RayDefault (Vulkan RHI) on identical Sour Miku 512x512 framing.
    {
        constexpr unsigned AB_W = 512, AB_H = 512;
        editor::EditorSession abSession;
        CHECK(abSession.New(reason));
        CHECK(abSession.ImportModel(modelPath, reason));
        CHECK(abSession.Edit(
            "camera",
            [](auto& doc, std::string&) {
                doc.view.groundGrid = 0;
                doc.view.groundShadow = 0;
                auto& key = doc.cameraKeys.dense.front();
                key.eye = {0.0f, 10.0f, 0.0f};
                key.target = {0.0f, 0.0f, 0.0f};
                key.distance = -45.0f;
                key.fov = 30;
                key.parentModel = -1;
                key.parentBone = -1;
                return true;
            },
            reason));
        CHECK(abSession.SelectModel(255, reason));
        CHECK(abSession.PrepareView(reason));

        auto abBackend = rhi::CreateOffscreenBackendDevice(AB_W, AB_H, opts);
        CHECK(bool(abBackend));

        render::SceneRenderSources abSources;
        abSources.models = abSession.Assets().modelPaths;
        for (const auto& [slot, p] : abSession.Assets().modelTexturePaths)
            abSources.models[slot] = p;
        abSources.accessories = abSession.Assets().accessoryPaths;
        abSources.modelToons = abSession.Assets().modelToons;
        abSources.sharedToons = assetsDir;

        render::SceneFrameProducer abProducer;
        CHECK(abProducer.Load(abSession.Runtime(), abSources, builtins, reason));

        render::SceneRenderSettings abSettings;
        abSettings.width = AB_W;
        abSettings.height = AB_H;
        abSettings.editorModel = 255;

        rhi::RenderFrame abLegacyFrame;
        CHECK(abProducer.BuildLegacy(abSession.Runtime(), abSettings, abLegacyFrame, reason));

        // Match Ray-MMD's Sky Hemisphere + default ray.conf studio profile
        ray::RayConfig abCfg;
        abCfg.skyZenithColor = {0.92f, 0.92f, 0.92f};
        abCfg.skyHorizonColor = {0.95f, 0.95f, 0.95f};
        abCfg.skyGroundColor = {0.86f, 0.86f, 0.86f};
        abCfg.iblSkyColor = {0.92f, 0.92f, 0.92f};
        abCfg.iblGroundColor = {0.75f, 0.75f, 0.75f};
        abCfg.iblIntensity = 1.15f;
        abCfg.sunIntensity = 1.6f;
        abCfg.tonemapOperator = ray::RayTonemapOperator::ACES;
        abCfg.aaMode = ray::RayAntiAliasingMode::SMAAMedium;
        abCfg.enableSSDO = true;
        abCfg.enableSSSS = true;
        abCfg.enableBloom = true;
        abCfg.enableSSR = false;
        abCfg.enableFog = false;
        abCfg.enableOutline = false;
        abCfg.vignette = 0.0f;

        rhi::RenderFrame abRayFrame;
        CHECK(ray::BuildRaySceneFrame(abLegacyFrame, abCfg, AB_W, AB_H, abRayFrame, reason));

        rhi::SceneRenderer abRenderer(*abBackend.device);
        rhi::PreparedModelFrame prepared;
        rhi::CompletionToken token;
        auto res = abRenderer.Prepare(10, abRayFrame, prepared);
        if (res)
            res = abRenderer.Submit(prepared, token);
        CHECK(bool(res));
        rhi::AttachmentReadback rb;
        CHECK(abRenderer.ReadTarget(10, abRayFrame.finalColor, rb));
        CHECK(rb.bytes.size() == AB_W * AB_H * 4);

        const auto abDir = srcRoot / "out" / "evidence" / "ray-real-ab";
        WriteRawRgba(abDir / "ng_ray_default_512x512.rgba", rb.bytes);

        const auto refPath = abDir / "mmd_real_raymmd_512x512.rgba";
        if (std::filesystem::is_regular_file(refPath)) {
            std::ifstream rf(refPath, std::ios::binary);
            std::vector<std::uint8_t> refBytes(AB_W * AB_H * 4);
            rf.read(reinterpret_cast<char*>(refBytes.data()),
                    static_cast<std::streamsize>(refBytes.size()));
            CHECK(rf.gcount() == static_cast<std::streamsize>(refBytes.size()));

            auto isFg = [&](const std::vector<std::uint8_t>& img, std::size_t idx) {
                double d = 0.0;
                for (int c = 0; c < 3; ++c)
                    d += std::abs(double(img[idx + c]) - double(img[c]));
                return (d / (3.0 * 255.0)) > 0.025;
            };

            std::size_t inter = 0, uni = 0, fgCount = 0;
            double sumRefL = 0.0, sumNgL = 0.0, sqErr = 0.0;
            double sumRefSq = 0.0, sumNgSq = 0.0, sumProd = 0.0;
            for (std::size_t p = 0; p < std::size_t(AB_W) * AB_H; ++p) {
                const std::size_t idx = p * 4;
                const bool rFg = isFg(refBytes, idx);
                const bool nFg = isFg(rb.bytes, idx);
                if (rFg && nFg)
                    ++inter;
                if (rFg || nFg)
                    ++uni;
                if (rFg && nFg) {
                    const double rl = (0.2126 * refBytes[idx] + 0.7152 * refBytes[idx + 1] +
                                       0.0722 * refBytes[idx + 2]) /
                                      255.0;
                    const double nl = (0.2126 * rb.bytes[idx] + 0.7152 * rb.bytes[idx + 1] +
                                       0.0722 * rb.bytes[idx + 2]) /
                                      255.0;
                    sumRefL += rl;
                    sumNgL += nl;
                    sumRefSq += rl * rl;
                    sumNgSq += nl * nl;
                    sumProd += rl * nl;
                    for (int c = 0; c < 3; ++c) {
                        const double dc =
                            (double(refBytes[idx + c]) - double(rb.bytes[idx + c])) / 255.0;
                        sqErr += dc * dc;
                    }
                    ++fgCount;
                }
            }
            const double iou = uni > 0 ? double(inter) / double(uni) : 0.0;
            const double meanRefL = fgCount > 0 ? sumRefL / double(fgCount) : 0.0;
            const double meanNgL = fgCount > 0 ? sumNgL / double(fgCount) : 0.0;
            const double fgRmse = fgCount > 0 ? std::sqrt(sqErr / double(fgCount * 3)) : 1.0;
            const double varRef =
                fgCount > 0 ? std::max(1e-9, sumRefSq / double(fgCount) - meanRefL * meanRefL)
                            : 1.0;
            const double varNg =
                fgCount > 0 ? std::max(1e-9, sumNgSq / double(fgCount) - meanNgL * meanNgL) : 1.0;
            const double cov = fgCount > 0 ? (sumProd / double(fgCount) - meanRefL * meanNgL) : 0.0;
            const double ncc = cov / std::sqrt(varRef * varNg);

            std::printf("Real Cross-Engine A/B (MikuDanceStudio+ray-mmd vs NG RayDefault 512x512): "
                        "IoU=%.4f fgRmse=%.4f meanLuma(MMD=%.3f NG=%.3f) lumaCorr=%.4f fgPx=%zu\n",
                        iou, fgRmse, meanRefL, meanNgL, ncc, fgCount);
            CHECK(iou >= 0.85);
            CHECK(fgRmse < 0.30);
            CHECK(std::abs(meanRefL - meanNgL) < 0.25);
            CHECK(ncc > 0.50);
        }
    }

    std::printf("ray_default_scene_test ALL PASSED (RayDefault != Legacy != CustomTxt, %ux%u)\n", W,
                H);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--hiz")
        return CheckVisibility(argv[2]);
    if (argc == 2 && std::string(argv[1]) == "--visibility")
        return CheckVisibility();
    return Run();
}
