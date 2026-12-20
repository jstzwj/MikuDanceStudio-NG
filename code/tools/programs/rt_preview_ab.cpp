// Headless A/B for the editor GPU preview path (TraceSceneFrame).
//
// Runs the same SceneRenderList through the legacy scheme-2 worker and through
// the scheme-3 preview bridge by toggling MDS_RT_SCHEME3_PREVIEW, then compares
// the produced frames. This is the verification harness for the editor viewport
// migration when a GUI session is not available.
#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/pmm_scene_evaluation.hpp"
#include "mikudancestudio/rhi_assets.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/scene_display_options.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/scene_render_list.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace mikudancestudio;

namespace {

struct Frame {
    std::vector<std::uint8_t> rgba;
    std::uint32_t width = 0, height = 0;
    bool valid = false;
};

bool ExtractFrame(const rhi::RenderFrame& frame, Frame& out) {
    for (const auto& resource : frame.resources) {
        if (resource.kind != rhi::ReplayResourceKind::Texture || resource.texture.levels.empty())
            continue;
        const auto& image = resource.texture.levels.front();
        if (image.width == 0 || image.height == 0 || image.pixels.size() == 0)
            continue;
        out.width = image.width;
        out.height = image.height;
        out.rgba.assign(image.pixels.data(), image.pixels.data() + image.pixels.size());
        return true;
    }
    return false;
}

// T-013: debug PNG dumps must not land at the out/ root. Default to the
// whitelisted scratch area (deleted with the task); callers that want to keep
// the images can point MDS_PREVIEW_AB_OUT_DIR at out/evidence/<task>.
std::string PreviewOutputDir() {
    const char* value = std::getenv("MDS_PREVIEW_AB_OUT_DIR");
    return value && *value ? std::string(value) : std::string("out/scratch/rt-preview-ab");
}

bool EnsurePreviewOutputDir(const std::string& dir) {
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::u8path(dir), error);
    if (error) {
        std::fprintf(stderr, "rt_preview_ab: cannot create output directory '%s': %s\n",
                     dir.c_str(), error.message().c_str());
        return false;
    }
    return true;
}

std::string PreviewOutputPath(const std::string& dir, const char* name) {
    return (std::filesystem::u8path(dir) / name).u8string();
}

double Mean(const Frame& frame, double x0, double x1, double y0, double y1) {
    if (frame.rgba.empty())
        return 0.0;
    double total = 0.0;
    std::size_t count = 0;
    for (std::uint32_t y = 0; y < frame.height; ++y)
        for (std::uint32_t x = 0; x < frame.width; ++x) {
            const double fx = double(x) / double(frame.width);
            const double fy = double(y) / double(frame.height);
            if (fx < x0 || fx >= x1 || fy < y0 || fy >= y1)
                continue;
            const std::size_t i = (std::size_t(y) * frame.width + x) * 4;
            total += frame.rgba[i] + frame.rgba[i + 1] + frame.rgba[i + 2];
            ++count;
        }
    return count ? total / (double(count) * 3.0) : 0.0;
}

double Mad(const Frame& a, const Frame& b) {
    if (a.rgba.size() != b.rgba.size() || a.rgba.empty())
        return 0.0;
    double total = 0.0;
    for (std::size_t i = 0; i + 3 < a.rgba.size(); i += 4)
        for (int c = 0; c < 3; ++c)
            total += std::fabs(double(a.rgba[i + c]) - double(b.rgba[i + c]));
    return total / (double(a.rgba.size() / 4) * 3.0);
}

bool CheckCameraReuse(render::SceneRenderList& list, SceneDisplayOptions& display,
                      const std::filesystem::path& scenePath, const rhi::BackendOptions& backend,
                      const char* alternateConfig) {
    const auto alternatePath = std::filesystem::u8path(alternateConfig);
    if (!std::filesystem::is_regular_file(alternatePath) ||
        (!display.rayConfigPath.empty() &&
         std::filesystem::equivalent(std::filesystem::u8path(display.rayConfigPath), alternatePath))) {
        std::fprintf(stderr, "camera check: expected a different ray config, got '%s'\n",
                     alternateConfig);
        return false;
    }
    _putenv_s("MDS_RT_SCHEME3_PREVIEW", "1");
    _putenv_s("MDS_RT_LEGACY_WORKER", "0");
    _putenv_s("MDS_RT_PREVIEW_SAMPLES", "1");
    rt::ReferencePreview rebuilt, cached;
    // Compare cached scene uploads with a fresh rebuild byte-for-byte. Motion
    // history changes the display and is covered by the dedicated SVGF test.
    rebuilt.allowTemporalDenoise = cached.allowTemporalDenoise = false;
    std::string reason;
    const auto trace = [&](const char* stage, rt::ReferencePreview& preview, Frame& pixels,
                           bool restart, bool cameraOnly, unsigned samples, bool rebuild) {
        rhi::RenderFrame frame;
        reason.clear();
        if (!render::TraceSceneFrame(list, display, scenePath, render::ReferenceQuality::Preview,
                                     frame, reason, backend, false, nullptr, &preview, restart,
                                     cameraOnly) ||
            !ExtractFrame(frame, pixels) || pixels.width != list.camera.width ||
            pixels.height != list.camera.height ||
            pixels.rgba.size() != std::size_t(pixels.width) * pixels.height * 4 ||
            preview.rebuiltScene != rebuild || preview.samples != samples ||
            preview.scheme3.samples != samples) {
            std::fprintf(stderr,
                         "camera check: %s: %s (samples=%u, scheme3=%u, expected=%u; "
                         "rebuilt=%d/%d; extent=%ux%u)\n",
                         stage, reason.c_str(), preview.samples, preview.scheme3.samples, samples,
                         preview.rebuiltScene, rebuild, pixels.width, pixels.height);
            return false;
        }
        return true;
    };
    Frame expected, actual;
    const auto equal = [&](const char* stage) {
        if (expected.rgba == actual.rgba)
            return true;
        std::fprintf(stderr, "camera check: %s pixels differ (MAD=%.3f)\n", stage,
                     Mad(expected, actual));
        return false;
    };
    if (!trace("initial", cached, actual, true, false, 1, true))
        return false;
    const auto initialPixels = actual.rgba;
    if (!trace("initial refinement", cached, actual, false, false, 2, false))
        return false;
    list.camera.view[12] += 1.f;
    if (!trace("fresh perspective", rebuilt, expected, true, false, 1, true) ||
        !trace("cached perspective", cached, actual, true, true, 1, false) || !equal("perspective"))
        return false;
    if (actual.rgba == initialPixels) {
        std::fprintf(stderr, "camera check: perspective movement did not change the frame\n");
        return false;
    }
    if (!trace("fresh refinement", rebuilt, expected, false, false, 2, false) ||
        !trace("cached refinement", cached, actual, false, false, 2, false) || !equal("refinement"))
        return false;
    list.camera.projection[15] = 1.f;
    list.camera.projection[5] = 1.f / 16.f;
    if (!trace("fresh orthographic", rebuilt, expected, true, false, 1, true) ||
        !trace("cached orthographic", cached, actual, true, true, 1, false) || !equal("orthographic"))
        return false;
    list.camera.width = list.camera.width > 1 ? list.camera.width - 1 : 2;
    if (!trace("fresh resize", rebuilt, expected, true, false, 1, true) ||
        !trace("cached resize", cached, actual, true, true, 1, true) || !equal("resized"))
        return false;
    display.rayConfigPath = alternateConfig;
    if (!trace("fresh config change", rebuilt, expected, true, false, 1, true) ||
        !trace("cached config change", cached, actual, true, true, 1, true) || !equal("config changed"))
        return false;

    const std::atomic_bool cancelled{true};
    rhi::RenderFrame unused;
    if (render::TraceSceneFrame(list, display, scenePath, render::ReferenceQuality::Preview,
                                unused, reason, backend, false, &cancelled, &cached, true, true) ||
        reason != "reference-render-cancelled") {
        std::fprintf(stderr, "camera check: cancelled advance was not rejected\n");
        return false;
    }
    std::puts("Scheme 3 camera reuse: perspective, refinement, orthographic, resize and config match; "
              "cancellation rejected");
    return true;
}

int Run(const std::filesystem::path& scenePath, std::uint32_t width, std::uint32_t height,
        const char* alternateConfig) {
    std::string reason;
    editor::EditorSession session;
    if (!session.Open(scenePath, reason)) {
        std::fprintf(stderr, "Open failed: %s\n", reason.c_str());
        return 1;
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
    settings.width = width;
    settings.height = height;
    settings.editorModel = 255;
    {
        format::PmmEvaluatedCamera camera;
        if (format::EvaluatePmmCameraTrack(session.Document().cameraKeys, 0,
                                           format::PmmCameraInterpolation::Seek, camera))
            settings.camera = camera;
    }
    render::SceneRenderList list;
    if (!producer.ExtractScene(session.Runtime(), settings, list, reason, false)) {
        std::fprintf(stderr, "ExtractScene failed: %s\n", reason.c_str());
        return 1;
    }
    SceneDisplayOptions display;
    display.renderPath = SceneRenderPath::RayTracingGpu;
    std::filesystem::path sidecar = scenePath;
    sidecar.replace_extension(".ray.txt");
    if (std::filesystem::is_regular_file(sidecar))
        display.rayConfigPath = sidecar.u8string();

    rhi::BackendOptions backend;
    backend.backend = rhi::Backend::D3D12;
    if (alternateConfig)
        return CheckCameraReuse(list, display, scenePath, backend, alternateConfig) ? 0 : 1;

    const auto runOnce = [&](const char* scheme3Env, Frame& out) {
        _putenv_s("MDS_RT_SCHEME3_PREVIEW", scheme3Env);
        _putenv_s("MDS_RT_LEGACY_WORKER", scheme3Env[0] == '0' ? "1" : "0");
        rt::ReferencePreview preview;
        rhi::RenderFrame frame;
        std::string localReason;
        const auto quality = std::getenv("MDS_PREVIEW_AB_EXPORT")
                                  ? render::ReferenceQuality::Export
                                  : render::ReferenceQuality::Preview;
        bool ok = render::TraceSceneFrame(
            list, display, scenePath, quality, frame, localReason,
            backend, false, nullptr, &preview, true, false, nullptr);
        // A live viewport advances the preview every frame; advancing a few
        // times here snapshots a settled view instead of a single noisy step.
        unsigned advances = 1;
        if (const char* value = std::getenv("MDS_PREVIEW_AB_ADVANCES"))
            advances = (std::max)(1u, unsigned(std::atoi(value)));
        const unsigned batch = preview.scheme3.samples;
        for (unsigned step = 1; ok && step < advances; ++step) {
            ok = render::TraceSceneFrame(list, display, scenePath, quality, frame, localReason,
                                         backend, false, nullptr, &preview, false, false, nullptr);
            if (ok && batch && preview.scheme3.samples != batch * (step + 1)) {
                std::fprintf(stderr, "Scheme-3 preview changed batch size: %u samples after %u "
                                     "advances, expected %u\n",
                             preview.scheme3.samples, step + 1, batch * (step + 1));
                return false;
            }
        }
        if (!ok) {
            std::fprintf(stderr, "TraceSceneFrame(%s) failed: %s\n",
                         scheme3Env[0] ? (std::string(scheme3Env) == "1" ? "scheme3" : "default") : "default", localReason.c_str());
            return false;
        }
        if (!ExtractFrame(frame, out)) {
            std::fprintf(stderr, "TraceSceneFrame(%s) produced no frame pixels\n",
                         scheme3Env[0] ? (std::string(scheme3Env) == "1" ? "scheme3" : "default") : "default");
            return false;
        }
        return true;
    };

    // CPU reference on the same RtScene the GPU paths consume.
    Frame cpuReference;
    {
        ray::RayConfig config;
        std::filesystem::path sidecar2 = scenePath;
        sidecar2.replace_extension(".ray.txt");
        if (std::filesystem::is_regular_file(sidecar2))
            ray::LoadRayConfigFile(sidecar2, config);
        else
            ray::LoadRayConfigForScene(scenePath, config);
        rt::RtScene referenceScene;
        if (render::BuildReferenceScene(list, config, referenceScene, reason)) {
            rt::RtRenderOptions cpuOptions;
            cpuOptions.width = 120;
            cpuOptions.height = 72;
            cpuOptions.samples = 16;
            cpuOptions.exposure = config.exposure;
            std::vector<std::uint8_t> cpuFrame;
            if (rt::RenderRtScene(referenceScene, cpuOptions, cpuFrame, reason)) {
                cpuReference.width = cpuOptions.width;
                cpuReference.height = cpuOptions.height;
                cpuReference.rgba = std::move(cpuFrame);
                cpuReference.valid = !cpuReference.rgba.empty();
                std::printf("cpu: mean=%.1f left=%.1f right=%.1f center=%.1f\n",
                            Mean(cpuReference, 0, 1, 0, 1),
                            Mean(cpuReference, 0.10, 0.22, 0.30, 0.70),
                            Mean(cpuReference, 0.78, 0.90, 0.30, 0.70),
                            Mean(cpuReference, 0.42, 0.58, 0.30, 0.45));
            }
        }
    }

    // Minimal panel/wall repro used to bisect the direct-light difference.
    if (std::getenv("MDS_AB_MINIMAL")) {
        rt::RtScene minimal;
        const auto quad = [&minimal](rt::Float3 a, rt::Float3 b, rt::Float3 c, rt::Float3 d,
                                     std::uint32_t material) {
            const rt::Float3 corners[4] = {a, b, c, d};
            for (int tri = 0; tri < 2; ++tri) {
                rt::RtTriangle triangle;
                const int order[3] = {0, 1 + tri, 2 + tri};
                for (int k = 0; k < 3; ++k) {
                    triangle.position[k] = corners[order[k]];
                    triangle.uv[k] = {float(k & 1), float((k >> 1) & 1)};
                }
                triangle.material = material;
                minimal.triangles.push_back(triangle);
            }
        };
        rt::RtMaterial wall;
        wall.albedo = {0.73f, 0.73f, 0.73f};
        if (std::getenv("MDS_AB_MINIMAL_RED"))
            wall.albedo = {1.0f, 0.25f, 0.12f};
        wall.smoothness = 0.0f;
        wall.roughness = 1.0f;
        if (const char* smooth = std::getenv("MDS_AB_MINIMAL_SMOOTH"))
            wall.smoothness = float(std::atof(smooth));
        if (const char* rough = std::getenv("MDS_AB_MINIMAL_ROUGH"))
            wall.roughness = float(std::atof(rough));
        rt::RtMaterial panel;
        panel.albedo = {0.0f, 0.0f, 0.0f};
        panel.emission = {3.95f, 2.75f, 1.01f};
        panel.emissionScale = 1.0f;
        if (std::getenv("MDS_AB_MINIMAL_WHITE")) {
            panel.emission = {1.0f, 1.0f, 1.0f};
            panel.emissionScale = 15.0f;
        }
        if (const char* scale = std::getenv("MDS_AB_MINIMAL_SCALE"))
            panel.emissionScale = float(std::atof(scale));
        panel.oneSidedEmission = std::getenv("MDS_AB_MINIMAL_ONESIDED") != nullptr;
        rt::RtMaterial glass;
        glass.albedo = {1.0f, 1.0f, 1.0f};
        glass.transmission = 1.0f;
        glass.ior = 1.5f;
        if (const char* ior = std::getenv("MDS_AB_MINIMAL_IOR"))
            glass.ior = float(std::atof(ior));
        glass.smoothness = 1.0f;
        glass.roughness = 0.0f;
        if (std::getenv("MDS_AB_MINIMAL_GLASS_OPAQUE"))
            glass.transmission = 0.0f;
        minimal.materials = {wall, panel};
        if (std::getenv("MDS_AB_MINIMAL_AREALIGHT")) {
            rt::RtScene::AreaLight light;
            light.corner = {-0.9f, 7.84f, -0.9f};
            light.edgeU = {1.8f, 0.0f, 0.0f};
            light.edgeV = {0.0f, 0.0f, 1.8f};
            light.emission = {3.95f, 2.75f, 1.01f};
            light.normal = {0.0f, -1.0f, 0.0f};
            minimal.areaLights.push_back(light);
        }
        if (std::getenv("MDS_AB_MINIMAL_GLASS")) {
            minimal.materials.push_back(glass);
            const float lo = -2.5f, hi = 2.5f;
            float y0 = 3.95f, y1 = 4.05f;
            if (std::getenv("MDS_AB_MINIMAL_GLASS_HIGH")) {
                y0 = 8.5f;
                y1 = 8.6f;
            }
            // Closed glass box: top, bottom and four sides.
            quad({lo, y1, lo}, {lo, y1, hi}, {hi, y1, hi}, {hi, y1, lo}, 2);
            quad({lo, y0, lo}, {hi, y0, lo}, {hi, y0, hi}, {lo, y0, hi}, 2);
            quad({lo, y0, lo}, {lo, y1, lo}, {hi, y1, lo}, {hi, y0, lo}, 2);
            quad({hi, y0, lo}, {hi, y1, lo}, {hi, y1, hi}, {hi, y0, hi}, 2);
            quad({hi, y0, hi}, {hi, y1, hi}, {lo, y1, hi}, {lo, y0, hi}, 2);
            quad({lo, y0, hi}, {lo, y1, hi}, {lo, y1, lo}, {lo, y0, lo}, 2);
        }
        quad({-4.0f, 0.0f, 4.0f}, {4.0f, 0.0f, 4.0f}, {4.0f, 4.0f, 4.0f}, {-4.0f, 4.0f, 4.0f}, 0);
        quad({-0.9f, 7.85f, -0.9f}, {0.9f, 7.85f, -0.9f}, {0.9f, 7.85f, 0.9f}, {-0.9f, 7.85f, 0.9f}, 1);
        minimal.camera.eye = {0.0f, 2.0f, -4.0f};
        minimal.camera.target = {0.0f, 2.0f, 4.0f};
        minimal.camera.up = {0.0f, 1.0f, 0.0f};
        minimal.camera.fovYRadians = 1.0f;
        minimal.useSky = false;
        minimal.sky.intensity = 0.0f;

        rt::RtRenderOptions minimalOptions;
        minimalOptions.width = 96;
        minimalOptions.height = 60;
        minimalOptions.samples = 16;
        minimalOptions.maxOpaqueBounces = 1;
        minimalOptions.exposure = 1.0f;
        std::vector<std::uint8_t> minimalLegacy, minimalBridge;
        std::vector<rt::Float3> minimalLinearA, minimalLinearB;
        std::string minimalEngineA, minimalEngineB;
        const bool okA = rt::RenderRtSceneGpu(minimal, minimalOptions, backend, minimalLegacy,
                                              minimalEngineA, reason, nullptr, &minimalLinearA);
        const bool okB = okA && rt::RenderRtSceneScheme3(minimal, minimalOptions, backend,
                                                         minimalBridge, minimalEngineB, reason,
                                                         nullptr, &minimalLinearB);
        if (okA && okB) {
            Frame fa, fb;
            fa.width = fb.width = minimalOptions.width;
            fa.height = fb.height = minimalOptions.height;
            fa.rgba = std::move(minimalLegacy);
            fb.rgba = std::move(minimalBridge);
            double linA = 0.0, linB = 0.0;
            for (std::size_t i = 0; i < minimalLinearA.size(); ++i) {
                linA += minimalLinearA[i][0] + minimalLinearA[i][1] + minimalLinearA[i][2];
                linB += minimalLinearB[i][0] + minimalLinearB[i][1] + minimalLinearB[i][2];
            }
            const double count = double(minimalLinearA.size()) * 3.0;
            std::printf("minimal scheme2: mean=%.1f center=%.1f linear=%.5f\n",
                        Mean(fa, 0, 1, 0, 1), Mean(fa, 0.42, 0.58, 0.30, 0.45), linA / count);
            std::printf("minimal scheme3: mean=%.1f center=%.1f linear=%.5f\n",
                        Mean(fb, 0, 1, 0, 1), Mean(fb, 0.42, 0.58, 0.30, 0.45), linB / count);
            std::printf("minimal MAD=%.1f/255\n", Mad(fa, fb));
            const std::string outputDir = PreviewOutputDir();
            if (EnsurePreviewOutputDir(outputDir)) {
                rt::WriteRtPng(PreviewOutputPath(outputDir, "rt_min_scheme2.png"), fa.width,
                               fa.height, fa.rgba, reason);
                rt::WriteRtPng(PreviewOutputPath(outputDir, "rt_min_scheme3.png"), fb.width,
                               fb.height, fb.rgba, reason);
            }
            std::size_t bright = 0;
            for (std::size_t i = 0; i + 3 < fb.rgba.size(); i += 4) {
                const int luma = (fb.rgba[i] + fb.rgba[i + 1] + fb.rgba[i + 2]) / 3;
                if (luma > 200)
                    ++bright;
            }
            std::printf("minimal bright-fraction: scheme2=? scheme3=%.3f\n",
                        double(bright) / double(fb.rgba.size() / 4));
        } else {
            std::printf("minimal comparison unavailable: %s\n", reason.c_str());
        }
    }

    // Direct engine comparison on one shared RtScene (bypasses TraceSceneFrame).
    {
        ray::RayConfig config;
        std::filesystem::path sidecar2 = scenePath;
        sidecar2.replace_extension(".ray.txt");
        if (std::filesystem::is_regular_file(sidecar2))
            ray::LoadRayConfigFile(sidecar2, config);
        else
            ray::LoadRayConfigForScene(scenePath, config);
        rt::RtScene shared;
        if (render::BuildReferenceScene(list, config, shared, reason) &&
            render::ReadReferenceSettings(sidecar2, false, shared, reason, nullptr, nullptr)) {
            if (std::getenv("MDS_AB_DIFFUSE")) {
                for (auto& material : shared.materials) {
                    material.smoothness = 0.0f;
                    material.metallic = 0.0f;
                    material.transmission = 0.0f;
                    material.roughness = 1.0f;
                }
            }
            if (std::getenv("MDS_AB_NO_GLASS")) {
                for (auto& material : shared.materials) {
                    material.transmission = 0.0f;
                    material.ior = 1.0f;
                }
            }
            if (std::getenv("MDS_AB_NO_SPECULAR")) {
                for (auto& material : shared.materials) {
                    material.smoothness = 0.0f;
                    material.metallic = 0.0f;
                    material.roughness = 1.0f;
                }
            }
            if (std::getenv("MDS_AB_NO_TRANSMISSION")) {
                for (auto& material : shared.materials) {
                    material.transmission = 0.0f;
                    material.ior = 1.0f;
                }
            }
            if (std::getenv("MDS_AB_FLAT_ENV")) {
                for (auto& environment : shared.environments)
                    for (std::size_t i = 0; i + 2 < environment.rgb.size(); i += 3) {
                        environment.rgb[i + 0] = 0.5f;
                        environment.rgb[i + 1] = 0.5f;
                        environment.rgb[i + 2] = 0.5f;
                    }
            }
            if (std::getenv("MDS_AB_NO_SUN"))
                shared.sky.sunIntensity = 0.0f;
            if (std::getenv("MDS_AB_NO_ENV")) {
                shared.environments.clear();
                shared.sky.environmentTexture = -1;
            }
            if (std::getenv("MDS_AB_NO_TEX")) {
                for (auto& material : shared.materials)
                    material.texture = -1;
                shared.textures.clear();
            }
            rt::RtRenderOptions sharedOptions;
            sharedOptions.width = 120;
            sharedOptions.height = 72;
            sharedOptions.samples = 8;
            if (std::getenv("MDS_AB_DIRECT"))
                sharedOptions.maxOpaqueBounces = 1;
            if (std::getenv("MDS_AB_FIREFLY"))
                sharedOptions.suppressPreviewFireflies = true;
            if (const char* samples = std::getenv("MDS_AB_SAMPLES"))
                sharedOptions.samples = unsigned(std::atoi(samples));
            sharedOptions.exposure = config.exposure;
            std::vector<std::uint8_t> directLegacy, directBridge;
            std::string directEngine, bridgeEngine;
            std::vector<rt::Float3> linLegacy, linBridge;
            _putenv_s("MDS_RT_LEGACY_WORKER", "1");
            const bool a = rt::RenderRtSceneGpu(shared, sharedOptions, backend, directLegacy,
                                                directEngine, reason, nullptr, &linLegacy);
            _putenv_s("MDS_RT_LEGACY_WORKER", "0");
            const bool b = a && rt::RenderRtSceneScheme3(shared, sharedOptions, backend,
                                                         directBridge, bridgeEngine, reason,
                                                         nullptr, &linBridge);
            if (a && b) {
                Frame fa, fb;
                fa.width = fb.width = sharedOptions.width;
                fa.height = fb.height = sharedOptions.height;
                fa.rgba = std::move(directLegacy);
                fb.rgba = std::move(directBridge);
                std::printf("direct scheme2: engine=%s mean=%.1f left=%.1f right=%.1f center=%.1f\n",
                            directEngine.c_str(), Mean(fa, 0, 1, 0, 1),
                            Mean(fa, 0.10, 0.22, 0.30, 0.70), Mean(fa, 0.78, 0.90, 0.30, 0.70),
                            Mean(fa, 0.42, 0.58, 0.30, 0.45));
                std::printf("direct scheme3: engine=%s mean=%.1f left=%.1f right=%.1f center=%.1f\n",
                            bridgeEngine.c_str(), Mean(fb, 0, 1, 0, 1),
                            Mean(fb, 0.10, 0.22, 0.30, 0.70), Mean(fb, 0.78, 0.90, 0.30, 0.70),
                            Mean(fb, 0.42, 0.58, 0.30, 0.45));
                std::printf("direct MAD=%.1f/255\n", Mad(fa, fb));
                if (!linLegacy.empty() && linLegacy.size() == linBridge.size()) {
                    double sumA = 0, sumB = 0;
                    for (std::size_t i = 0; i < linLegacy.size(); ++i) {
                        sumA += linLegacy[i][0] + linLegacy[i][1] + linLegacy[i][2];
                        sumB += linBridge[i][0] + linBridge[i][1] + linBridge[i][2];
                    }
                    const double n = double(linLegacy.size()) * 3.0;
                    std::printf("direct linear: scheme2=%.5f scheme3=%.5f ratio=%.3f\n", sumA / n,
                                sumB / n, sumB > 1e-9 ? sumA / sumB : 0.0);
                }
                const auto channelMeans = [&](const Frame& frame, double* out) {
                    double acc[3] = {0.0, 0.0, 0.0};
                    std::size_t count = 0;
                    const std::uint32_t x0 = std::uint32_t(frame.width * 0.10);
                    const std::uint32_t x1 = std::uint32_t(frame.width * 0.22);
                    const std::uint32_t y0 = std::uint32_t(frame.height * 0.30);
                    const std::uint32_t y1 = std::uint32_t(frame.height * 0.70);
                    for (std::uint32_t y = y0; y < y1; ++y) {
                        for (std::uint32_t x = x0; x < x1; ++x) {
                            const std::size_t index = (std::size_t(y) * frame.width + x) * 4;
                            for (int c = 0; c < 3; ++c)
                                acc[c] += frame.rgba[index + c];
                            ++count;
                        }
                    }
                    for (int c = 0; c < 3; ++c)
                        out[c] = count ? acc[c] / double(count) : 0.0;
                };
                double leftA[3] = {0, 0, 0}, leftB[3] = {0, 0, 0};
                channelMeans(fa, leftA);
                channelMeans(fb, leftB);
                std::printf("direct left rgb: scheme2=(%.1f,%.1f,%.1f) scheme3=(%.1f,%.1f,%.1f)\n",
                            leftA[0], leftA[1], leftA[2], leftB[0], leftB[1], leftB[2]);
            } else {
                std::printf("direct comparison unavailable: %s\n", reason.c_str());
            }
        }
    }

    Frame legacy, bridged;
    if (!runOnce("0", legacy))
        return 1;
    if (!runOnce("1", bridged))
        return 1;
    Frame defaulted;
    if (!runOnce("", defaulted))
        return 1;
    // With the environment variable unset the editor must already prefer scheme 3.
    std::printf("default: MAD-vs-scheme3=%.1f/255 MAD-vs-scheme2=%.1f/255\n",
                Mad(defaulted, bridged), Mad(defaulted, legacy));
    _putenv_s("MDS_RT_SCHEME3_PREVIEW", "0");

    std::printf("frame %ux%u\n", legacy.width, legacy.height);
    std::printf("scheme2: mean=%.1f left=%.1f right=%.1f center=%.1f\n",
                Mean(legacy, 0, 1, 0, 1), Mean(legacy, 0.10, 0.22, 0.30, 0.70),
                Mean(legacy, 0.78, 0.90, 0.30, 0.70), Mean(legacy, 0.42, 0.58, 0.30, 0.45));
    std::printf("scheme3: mean=%.1f left=%.1f right=%.1f center=%.1f\n",
                Mean(bridged, 0, 1, 0, 1), Mean(bridged, 0.10, 0.22, 0.30, 0.70),
                Mean(bridged, 0.78, 0.90, 0.30, 0.70), Mean(bridged, 0.42, 0.58, 0.30, 0.45));
    std::printf("MAD=%.1f/255\n", Mad(legacy, bridged));

    const std::string outputDir = PreviewOutputDir();
    if (EnsurePreviewOutputDir(outputDir)) {
        rt::WriteRtPng(PreviewOutputPath(outputDir, "rt_preview_ab_scheme2.png"), legacy.width,
                       legacy.height, legacy.rgba, reason);
        rt::WriteRtPng(PreviewOutputPath(outputDir, "rt_preview_ab_scheme3.png"), bridged.width,
                       bridged.height, bridged.rgba, reason);
    }

    if (std::getenv("MDS_PREVIEW_AB_CHECK")) {
        // The editor preview now defaults to scheme 3. Glass/gloss stages still
        // differ because scheme 3 has no caustic particles or SVG denoise, so
        // the acceptance bound covers structure and a brightness window rather
        // than exact parity.
        const double legacyMean = Mean(legacy, 0, 1, 0, 1);
        const double bridgedMean = Mean(bridged, 0, 1, 0, 1);
        const double ratio = legacyMean > 1e-6 ? bridgedMean / legacyMean : 0.0;
        const double mad = Mad(legacy, bridged);
        if (!(legacyMean > 2.0) || !(bridgedMean > 2.0)) {
            std::fprintf(stderr, "preview A/B check: empty frame\n");
            return 1;
        }
        if (ratio < 0.6 || ratio > 1.6 || mad > 40.0) {
            std::fprintf(stderr,
                         "preview A/B check: ratio=%.2f (want 0.6..1.6) MAD=%.1f (want <=40)\n",
                         ratio, mad);
            return 1;
        }
        std::printf("preview A/B check passed: ratio=%.2f MAD=%.1f\n", ratio, mad);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const bool cameraReuse = argc > 1 && std::string_view(argv[1]) == "--camera-reuse";
    if (cameraReuse ? (argc != 6 || argv[5][0] == '\0') : (argc < 2 || argc > 4)) {
        std::fprintf(stderr,
                     "usage: rt_preview_ab <scene.pmm> [width] [height]\n"
                     "       rt_preview_ab --camera-reuse <scene.pmm> <width> <height> "
                     "<config.ray.txt>\n"
                     "       (PNG dumps default to out/scratch/rt-preview-ab; set "
                     "MDS_PREVIEW_AB_OUT_DIR to override)\n");
        return 2;
    }
    const int sceneArg = cameraReuse ? 2 : 1;
    const std::uint32_t width =
        argc > sceneArg + 1 ? std::uint32_t(std::atoi(argv[sceneArg + 1])) : 320;
    const std::uint32_t height =
        argc > sceneArg + 2 ? std::uint32_t(std::atoi(argv[sceneArg + 2])) : 180;
    try {
        return Run(std::filesystem::u8path(argv[sceneArg]), width, height,
                   cameraReuse ? argv[5] : nullptr);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "rt_preview_ab failed: %s\n", error.what());
        return 1;
    }
}
