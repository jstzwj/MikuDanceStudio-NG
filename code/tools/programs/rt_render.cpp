// Offline reference path tracer for PMM scenes.
//
// Loads a PMM document through the shared editor scene pipeline, converts the
// resulting portable frame into a triangle soup with per-material shading data,
// runs the Monte-Carlo path tracer and writes a PNG still.
//
// Usage:
//   mds_rt_render <scene.pmm> <out.png> [--width N] [--height N] [--samples N]
//                 [--seed N] [--threads N] [--exposure F] [--bounces N]
//                 [--gpu | --gpu-software | --raster] [--legacy-glass-shadows | --refracted-glass-shadows]
//                 [--ray-set key=value]... [--frames N] [--accessory path.x]...
//                 (accepts .pmm scenes or direct .pmx/.pmd models)
#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/pmm_scene_evaluation.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/rhi_assets.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace mikudancestudio;

namespace {

struct Options {
    std::filesystem::path scene;
    std::filesystem::path output;
    std::uint32_t width = 960;
    std::uint32_t height = 540;
    std::uint32_t samples = 64;
    std::uint32_t seed = 1;
    std::uint32_t threads = 0;
    std::uint32_t bounces = UINT32_MAX;
    float exposure = 0.0f; // 0 = use the .ray.txt / default
    float camEyeY = 10.5f;
    float camDist = -30.0f;
    float camYawRad = 0.22f;
    float camPitchRad = 0.08f;
    bool customCam = false;
    bool gpu = false;
    bool gpuSoftware = false;
    bool raster = false;
    bool legacyGlassShadows = false;
    bool refractedGlassShadows = false;
    std::uint32_t frames = 1;
    std::vector<std::filesystem::path> accessories;
    // `key=value` overrides applied on top of the scene's .ray.txt sidecar.
    std::vector<std::string> raySet;
};

bool WritePfm(const std::filesystem::path& path, unsigned width, unsigned height,
              const std::vector<rt::Float3>& pixels) {
    std::ofstream output(path, std::ios::binary);
    const std::uint16_t endian = 1;
    output << "PF\n"
           << width << ' ' << height << '\n'
           << (*reinterpret_cast<const unsigned char*>(&endian) ? "-1.0\n" : "1.0\n");
    for (unsigned y = height; y > 0; --y)
        output.write(reinterpret_cast<const char*>(pixels.data() + std::size_t(y - 1) * width),
                     std::streamsize(width) * 3 * sizeof(float));
    output.close();
    return bool(output);
}

bool Parse(int argc, char** argv, Options& options, std::string& reason) {
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&](const char* name) -> std::string {
            if (i + 1 >= argc) {
                reason = std::string("missing value for ") + name;
                return {};
            }
            return argv[++i];
        };
        if (arg == "--width") {
            options.width = std::uint32_t(std::atoi(value("--width").c_str()));
        } else if (arg == "--height") {
            options.height = std::uint32_t(std::atoi(value("--height").c_str()));
        } else if (arg == "--samples") {
            options.samples = std::uint32_t(std::atoi(value("--samples").c_str()));
        } else if (arg == "--seed") {
            options.seed = std::uint32_t(std::atoi(value("--seed").c_str()));
        } else if (arg == "--threads") {
            options.threads = std::uint32_t(std::atoi(value("--threads").c_str()));
        } else if (arg == "--bounces") {
            options.bounces = std::uint32_t(std::atoi(value("--bounces").c_str()));
        } else if (arg == "--exposure") {
            options.exposure = float(std::atof(value("--exposure").c_str()));
        } else if (arg == "--gpu") {
            options.gpu = true;
        } else if (arg == "--gpu-software") {
            options.gpu = true;
            options.gpuSoftware = true;
        } else if (arg == "--raster") {
            options.raster = true;
        } else if (arg == "--frames") {
            options.frames =
                std::max<std::uint32_t>(1u, std::uint32_t(std::atoi(value("--frames").c_str())));
        } else if (arg == "--accessory") {
            options.accessories.push_back(std::filesystem::u8path(value("--accessory")));
        } else if (arg == "--cam-dist") {
            options.camDist = float(std::atof(value("--cam-dist").c_str()));
            options.customCam = true;
        } else if (arg == "--cam-y") {
            options.camEyeY = float(std::atof(value("--cam-y").c_str()));
            options.customCam = true;
        } else if (arg == "--ray-set") {
            const std::string kv = value("--ray-set");
            if (kv.find('=') == std::string::npos) {
                reason = "--ray-set expects key=value, got '" + kv + "'";
                return false;
            }
            options.raySet.push_back(kv);
        } else if (arg == "--refracted-glass-shadows") {
            options.refractedGlassShadows = true;
        } else if (arg == "--legacy-glass-shadows") {
            options.legacyGlassShadows = true;
        } else if (arg.rfind("--", 0) == 0) {
            reason = "unknown option " + arg;
            return false;
        } else {
            positional.push_back(arg);
        }
    }
    if ((options.legacyGlassShadows && options.refractedGlassShadows) ||
        (options.raster && (options.legacyGlassShadows || options.refractedGlassShadows))) {
        reason = "select one glass shadow diagnostic on the reference path";
        return false;
    }
    if (positional.size() != 2) {
        reason = "usage: mds_rt_render <scene.pmm> <out.png> [options]";
        return false;
    }
    options.scene = std::filesystem::u8path(positional[0]);
    options.output = std::filesystem::u8path(positional[1]);
    return true;
}

// Editor preview path: compile the Ray-MMD RenderGraph frame from the live
// SceneRenderList (matching Viewport & ExportJob) and render through RHI.
bool RenderRaster(const render::SceneRenderList& sceneList, const ray::RayConfig& config,
                  std::uint32_t frames, std::vector<std::uint8_t>& outRgba, std::string& reason) {
    const std::uint32_t width = sceneList.camera.width;
    const std::uint32_t height = sceneList.camera.height;
    rhi::BackendOptions backendOptions;
    backendOptions.backend = rhi::Backend::Vulkan;
    auto backend = rhi::CreateOffscreenBackendDevice(width, height, backendOptions);
    if (!backend) {
        std::fprintf(stderr, "raster backend unavailable: %s\n", backend.reason.c_str());
        return false;
    }
    rhi::RenderFrame rayFrame;
    double coldMs = 0.0;
    double warmTotalMs = 0.0;
    std::uint32_t warmCount = 0;
    for (std::uint32_t f = 0; f < frames; ++f) {
        const auto t0 = std::chrono::steady_clock::now();
        if (!ray::BuildRaySceneFrame(sceneList, config, rayFrame, reason)) {
            std::fprintf(stderr, "BuildRaySceneFrame failed: %s\n", reason.c_str());
            return false;
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        if (f == 0)
            coldMs = ms;
        else {
            warmTotalMs += ms;
            ++warmCount;
        }
    }
    const bool usedHybrid =
        !rayFrame.passes.empty() && rayFrame.passes.front().name == "ray_hybrid_rt";
    if (usedHybrid && !rayFrame.resources.empty() &&
        !rayFrame.resources.front().texture.levels.empty()) {
        const auto& px = rayFrame.resources.front().texture.levels.front().pixels;
        outRgba.assign(px.begin(), px.end());
        std::fprintf(stderr, "hybrid RenderGraph timing: frames=%u cold=%.1fms warm_avg=%.1fms\n",
                     frames, coldMs, warmCount ? (warmTotalMs / warmCount) : coldMs);
        ray::ResetRayHybridBridge();
        return outRgba.size() == std::size_t(width) * height * 4u;
    }
    rhi::SceneRenderer renderer(*backend.device);
    rhi::PreparedModelFrame prepared;
    rhi::CompletionToken token;
    const auto t0 = std::chrono::steady_clock::now();
    auto result = renderer.Prepare(1, rayFrame, prepared);
    if (result)
        result = renderer.Submit(prepared, token);
    if (!result) {
        reason = result.reason;
        std::fprintf(stderr, "raster submit failed: %s\n", reason.c_str());
        return false;
    }
    rhi::AttachmentReadback readback;
    if (!renderer.ReadTarget(1, rayFrame.finalColor, readback)) {
        reason = "raster_readback_failed";
        return false;
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double submitMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    std::fprintf(stderr, "raster RenderGraph timing: build=%.1fms submit+readback=%.1fms\n", coldMs,
                 submitMs);
    outRgba = std::move(readback.bytes);
    return true;
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    std::string reason;
    if (!Parse(argc, argv, options, reason)) {
        std::fprintf(stderr, "%s\n", reason.c_str());
        return 2;
    }
    if (!std::filesystem::is_regular_file(options.scene)) {
        std::fprintf(stderr, "scene not found: %s\n", options.scene.string().c_str());
        return 2;
    }

    editor::EditorSession session;
    std::string ext = options.scene.extension().string();
    for (char& ch : ext)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (ext == ".pmx" || ext == ".pmd") {
        if (!session.New(reason) || !session.ImportModel(options.scene, reason)) {
            std::fprintf(stderr, "ImportModel failed: %s\n", reason.c_str());
            return 1;
        }
        // Standard full-body unbound camera per LOCAL_VISUAL_REGRESSION.md.
        // Note: PmmCameraKey::target stores Euler rotation angles in RADIANS!
        if (!session.Edit(
                "rt-render-model-camera",
                [&](auto& document, std::string& why) {
                    if (document.cameraKeys.dense.empty()) {
                        why = "no-camera-key";
                        return false;
                    }
                    auto& key = document.cameraKeys.dense.front();
                    key.eye = {0.0f, options.camEyeY, 0.0f};
                    key.target = {options.camPitchRad, options.camYawRad, 0.0f};
                    key.distance = options.camDist;
                    key.fov = 32;
                    key.parentModel = -1;
                    key.parentBone = -1;
                    return true;
                },
                reason)) {
            std::fprintf(stderr, "Camera setup failed: %s\n", reason.c_str());
            return 1;
        }
        session.SelectModel(255, reason);
    } else if (!session.Open(options.scene, reason)) {
        std::fprintf(stderr, "Open failed: %s\n", reason.c_str());
        return 1;
    }
    for (const auto& acc : options.accessories) {
        if (!session.ImportAccessory(acc, reason)) {
            std::fprintf(stderr, "ImportAccessory(%s) failed: %s\n", acc.string().c_str(),
                         reason.c_str());
            return 1;
        }
    }
    if (!session.PrepareView(reason)) {
        std::fprintf(stderr, "PrepareView failed: %s\n", reason.c_str());
        return 1;
    }

    const auto assetsDir = std::filesystem::current_path() / "res" / "assets";
    rhi::FileAssetSource builtins(assetsDir);
    render::SceneRenderSources sources;
    sources.models = session.Assets().modelPaths;
    for (const auto& [slot, path] : session.Assets().modelTexturePaths)
        sources.models[slot] = path;
    sources.accessories = session.Assets().accessoryPaths;
    sources.modelToons = session.Assets().modelToons;
    sources.sharedToons = assetsDir;

    render::SceneFrameProducer producer;
    if (!producer.Load(session.Runtime(), sources, builtins, reason)) {
        std::fprintf(stderr, "producer.Load failed: %s\n", reason.c_str());
        return 1;
    }

    render::SceneRenderSettings settings;
    settings.width = options.width;
    settings.height = options.height;
    settings.editorModel = 255;
    {
        format::PmmEvaluatedCamera camera;
        if (format::EvaluatePmmCameraTrack(session.Document().cameraKeys, 0,
                                           format::PmmCameraInterpolation::Seek, camera)) {
            std::fprintf(stderr,
                         "pmm camera pos=(%.2f,%.2f,%.2f) rot=(%.2f,%.2f,%.2f) dist=%.2f "
                         "fov=%.1f\n",
                         camera.position[0], camera.position[1], camera.position[2],
                         camera.rotation[0], camera.rotation[1], camera.rotation[2],
                         camera.distance, camera.fov);
            settings.camera = camera;
        }
        const auto& key = session.Document().cameraKeys.dense.front();
        std::fprintf(stderr,
                     "camera key eye=(%.2f,%.2f,%.2f) target=(%.2f,%.2f,%.2f) dist=%.2f "
                     "fov=%d\n",
                     key.eye[0], key.eye[1], key.eye[2], key.target[0], key.target[1],
                     key.target[2], key.distance, key.fov);
    }
    ray::RayConfig config;
    {
        // Prefer `<scene-stem>.ray.txt` so the example stays readable, then fall
        // back to the shared sidecar search (`<scene>.ray.txt`, ray.txt, ...).
        std::filesystem::path sidecar = options.scene;
        sidecar.replace_extension(".ray.txt");
        if (!std::filesystem::is_regular_file(sidecar) || !ray::LoadRayConfigFile(sidecar, config))
            ray::LoadRayConfigForScene(options.scene, config);
    }
    for (const auto& kv : options.raySet) {
        const auto eq = kv.find('=');
        std::string warning;
        ray::ParseRayConfigText(kv.substr(0, eq) + " = " + kv.substr(eq + 1) + "\n", config,
                                &warning);
        if (!warning.empty())
            std::fprintf(stderr, "--ray-set %s: %s\n", kv.c_str(), warning.c_str());
    }

    if (options.raster && options.output.extension() == ".pfm") {
        std::fprintf(stderr, "Linear PFM output requires the reference path tracer\n");
        return 2;
    }
    if (options.raster) {
        render::SceneRenderList sceneList;
        if (!producer.ExtractScene(session.Runtime(), settings, sceneList, reason)) {
            std::fprintf(stderr, "ExtractScene failed: %s\n", reason.c_str());
            return 1;
        }

        std::fprintf(stderr, "rendering editor Ray-MMD path (%s, draws=%zu, frames=%u)\n",
                     config.hybridRtEnabled ? "hybrid-rt" : "raster", sceneList.draws.size(),
                     options.frames);
        std::vector<std::uint8_t> pixels;
        if (!RenderRaster(sceneList, config, options.frames, pixels, reason)) {
            std::fprintf(stderr, "raster render failed: %s\n", reason.c_str());
            return 1;
        }
        std::filesystem::create_directories(options.output.parent_path());
        if (!rt::WriteRtPng(options.output.string(), options.width, options.height, pixels,
                            reason)) {
            std::fprintf(stderr, "WritePng failed: %s\n", reason.c_str());
            return 1;
        }
        std::printf("wrote %s (%ux%u, %s)\n", options.output.string().c_str(), options.width,
                    options.height, config.hybridRtEnabled ? "hybrid-rt" : "raster");
        return 0;
    }

    rt::RtScene scene;
    render::SceneRenderList list;
    auto sidecar = options.scene;
    sidecar.replace_extension(".ray.txt");
    if (!producer.ExtractScene(session.Runtime(), settings, list, reason, false) ||
        !render::BuildReferenceScene(list, config, scene, reason) ||
        !render::ReadReferenceSettings(sidecar, true, scene, reason)) {
        std::fprintf(stderr, "reference scene: %s\n", reason.c_str());
        return 1;
    }

    rt::RtRenderOptions render;
    render.width = options.width;
    render.height = options.height;
    render.samples = options.samples;
    render.seed = options.seed;
    render.threads = options.threads;
    render.maxOpaqueBounces = options.bounces;
    render.maxTransparentBounces =
        options.bounces > UINT32_MAX - 2 ? UINT32_MAX : options.bounces + 2;
    render.exposure = options.exposure > 0.0f ? options.exposure : config.exposure;
    render.tonemap = true;
    render.legacyGlassShadows = options.legacyGlassShadows;
    render.refractedGlassShadows = options.refractedGlassShadows;
    if (render.legacyGlassShadows || render.refractedGlassShadows)
        std::fprintf(stderr, "Using approximate glass shadows for comparison\n");

    std::fprintf(stderr,
                 "scene: %zu triangles, %zu materials, %zu textures, %ux%u, %u spp, "
                 "bounces=%u, exposure=%.2f\n",
                 scene.triangles.size(), scene.materials.size(), scene.textures.size(),
                 render.width, render.height, render.samples, render.maxOpaqueBounces,
                 render.exposure);
    std::fprintf(stderr, "camera eye=(%.2f,%.2f,%.2f) target=(%.2f,%.2f,%.2f) fov=%.1fdeg\n",
                 scene.camera.eye[0], scene.camera.eye[1], scene.camera.eye[2],
                 scene.camera.target[0], scene.camera.target[1], scene.camera.target[2],
                 scene.camera.fovYRadians * 180.0f / 3.14159265f);
    {
        std::size_t glass = 0, textured = 0, emissive = 0;
        for (const auto& m : scene.materials) {
            glass += m.transmission > 0.5f ? 1 : 0;
            textured += m.texture >= 0 ? 1 : 0;
            emissive += (m.emission[0] + m.emission[1] + m.emission[2]) > 0.0f ? 1 : 0;
        }
        std::fprintf(stderr, "materials: glass=%zu textured=%zu emissive=%zu\n", glass, textured,
                     emissive);
    }
    const std::size_t materialLimit = std::getenv("MDS_RT_DUMP_MATERIALS")
                                      ? scene.materials.size()
                                      : (std::min)(scene.materials.size(), std::size_t(6));
    for (std::size_t i = 0; i < materialLimit; ++i) {
        const auto& m = scene.materials[i];
        std::fprintf(stderr,
                     "material[%zu] albedo=(%.2f,%.2f,%.2f) emission=(%.2f,%.2f,%.2f) "
                     "smooth=%.2f metal=%.2f ior=%.2f transmission=%.2f "
                     "extinction=(%.2f,%.2f,%.2f) opacity=%.2f texture=%d\n",
                     i, m.albedo[0], m.albedo[1], m.albedo[2], m.emission[0], m.emission[1],
                     m.emission[2], m.smoothness, m.metallic, m.ior, m.transmission,
                     m.extinction[0], m.extinction[1], m.extinction[2], m.opacity, m.texture);
    }
    if (!scene.triangles.empty()) {
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        for (const auto& tri : scene.triangles)
            for (int k = 0; k < 3; ++k)
                for (int c = 0; c < 3; ++c) {
                    lo[c] = (std::min)(lo[c], tri.position[k][c]);
                    hi[c] = (std::max)(hi[c], tri.position[k][c]);
                }
        std::fprintf(stderr, "bounds: (%.2f,%.2f,%.2f) .. (%.2f,%.2f,%.2f) sky=%.2f sun=%.2f\n",
                     lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], scene.sky.intensity,
                     scene.sky.sunIntensity);
    }

    std::vector<std::uint8_t> rgba;
    std::vector<rt::Float3> radiance;
    auto* linear = options.output.extension() == ".pfm" ? &radiance : nullptr;
    if (options.gpu) {
        rhi::BackendOptions backend;
        backend.backend = rhi::Backend::Vulkan;
        if (options.gpuSoftware)
            backend.driver = rhi::BackendDriver::Software;
        std::string executor;
        if (!rt::RenderRtSceneRayPT(scene, render, backend, rgba, executor, reason, nullptr,
                                    linear)) {
            std::fprintf(stderr, "GPU render failed: %s\n", reason.c_str());
            return 1;
        }
        std::fprintf(stderr, "rendered with %s\n", executor.c_str());
    } else if (!rt::RenderRtScene(
                   scene, render, rgba, reason,
                   [](double progress) {
                       std::fprintf(stderr, "\rprogress: %3.0f%%", progress * 100.0);
                       std::fflush(stderr);
                   },
                   nullptr, linear)) {
        std::fprintf(stderr, "\nRender failed: %s\n", reason.c_str());
        return 1;
    }
    std::fprintf(stderr, "\n");
    if (!options.output.parent_path().empty())
        std::filesystem::create_directories(options.output.parent_path());
    if (linear) {
        if (!WritePfm(options.output, render.width, render.height, radiance)) {
            std::fprintf(stderr, "could not write PFM\n");
            return 1;
        }
    } else if (!rt::WriteRtPng(options.output.string(), render.width, render.height, rgba,
                               reason)) {
        std::fprintf(stderr, "WritePng failed: %s\n", reason.c_str());
        return 1;
    }
    std::printf("wrote %s (%ux%u, %u spp)\n", options.output.string().c_str(), render.width,
                render.height, render.samples);
    return 0;
}
