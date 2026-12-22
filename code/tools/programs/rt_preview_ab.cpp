// Headless A/B for the editor GPU preview path (TraceSceneFrame).
//
// Runs the same SceneRenderList through the CPU reference integrator and the
// Scheme 3 GPU preview path, then compares the produced frames. Also verifies
// camera-only preview reuse (--camera-reuse).
#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/pmm_scene_evaluation.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/rhi_assets.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/scene_display_options.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"
#include "mikudancestudio/scene_render_list.hpp"

#include <algorithm>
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
        out.valid = true;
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
         std::filesystem::equivalent(std::filesystem::u8path(display.rayConfigPath),
                                     alternatePath))) {
        std::fprintf(stderr, "camera check: expected a different ray config, got '%s'\n",
                     alternateConfig);
        return false;
    }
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
        !trace("cached orthographic", cached, actual, true, true, 1, false) ||
        !equal("orthographic"))
        return false;
    list.camera.width = list.camera.width > 1 ? list.camera.width - 1 : 2;
    if (!trace("fresh resize", rebuilt, expected, true, false, 1, true) ||
        !trace("cached resize", cached, actual, true, true, 1, true) || !equal("resized"))
        return false;
    display.rayConfigPath = alternateConfig;
    if (!trace("fresh config change", rebuilt, expected, true, false, 1, true) ||
        !trace("cached config change", cached, actual, true, true, 1, true) ||
        !equal("config changed"))
        return false;

    const std::atomic_bool cancelled{true};
    rhi::RenderFrame unused;
    if (render::TraceSceneFrame(list, display, scenePath, render::ReferenceQuality::Preview, unused,
                                reason, backend, false, &cancelled, &cached, true, true) ||
        reason != "reference-render-cancelled") {
        std::fprintf(stderr, "camera check: cancelled advance was not rejected\n");
        return false;
    }
    std::puts("Scheme 3 camera reuse: perspective, refinement, orthographic, resize and config "
              "match; cancellation rejected");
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

    // CPU reference on the same RtScene the GPU path consumes.
    Frame cpuReference;
    {
        ray::RayConfig config;
        std::filesystem::path sidecarPath = scenePath;
        sidecarPath.replace_extension(".ray.txt");
        if (std::filesystem::is_regular_file(sidecarPath))
            ray::LoadRayConfigFile(sidecarPath, config);
        else
            ray::LoadRayConfigForScene(scenePath, config, &sidecarPath);
        rt::RtScene referenceScene;
        if (!render::BuildReferenceScene(list, config, referenceScene, reason) ||
            !render::ReadReferenceSettings(sidecarPath, false, referenceScene, reason, nullptr,
                                           nullptr)) {
            std::fprintf(stderr, "BuildReferenceScene failed: %s\n", reason.c_str());
            return 1;
        }
        rt::RtRenderOptions cpuOptions;
        cpuOptions.width = width;
        cpuOptions.height = height;
        cpuOptions.samples = 16;
        cpuOptions.exposure = config.exposure;
        std::vector<std::uint8_t> cpuFrame;
        if (!rt::RenderRtScene(referenceScene, cpuOptions, cpuFrame, reason)) {
            std::fprintf(stderr, "CPU RenderRtScene failed: %s\n", reason.c_str());
            return 1;
        }
        cpuReference.width = cpuOptions.width;
        cpuReference.height = cpuOptions.height;
        cpuReference.rgba = std::move(cpuFrame);
        cpuReference.valid = !cpuReference.rgba.empty();
    }

    // Scheme 3 editor preview path through TraceSceneFrame.
    Frame scheme3Frame;
    {
        rt::ReferencePreview preview;
        rhi::RenderFrame frame;
        std::string localReason;
        const auto quality = std::getenv("MDS_PREVIEW_AB_EXPORT")
                                 ? render::ReferenceQuality::Export
                                 : render::ReferenceQuality::Preview;
        bool ok = render::TraceSceneFrame(list, display, scenePath, quality, frame, localReason,
                                          backend, false, nullptr, &preview, true, false, nullptr);
        unsigned advances = 1;
        if (const char* value = std::getenv("MDS_PREVIEW_AB_ADVANCES"))
            advances = (std::max)(1u, unsigned(std::atoi(value)));
        const unsigned batch = preview.scheme3.samples;
        for (unsigned step = 1; ok && step < advances; ++step) {
            ok = render::TraceSceneFrame(list, display, scenePath, quality, frame, localReason,
                                         backend, false, nullptr, &preview, false, false, nullptr);
            if (ok && batch && preview.scheme3.samples != batch * (step + 1)) {
                std::fprintf(stderr,
                             "Scheme-3 preview changed batch size: %u samples after %u "
                             "advances, expected %u\n",
                             preview.scheme3.samples, step + 1, batch * (step + 1));
                return 1;
            }
        }
        if (!ok) {
            std::fprintf(stderr, "TraceSceneFrame(scheme3) failed: %s\n", localReason.c_str());
            return 1;
        }
        if (!ExtractFrame(frame, scheme3Frame)) {
            std::fprintf(stderr, "TraceSceneFrame(scheme3) produced no frame pixels\n");
            return 1;
        }
    }

    std::printf("frame %ux%u\n", scheme3Frame.width, scheme3Frame.height);
    std::printf("cpu:     mean=%.1f left=%.1f right=%.1f center=%.1f\n",
                Mean(cpuReference, 0, 1, 0, 1), Mean(cpuReference, 0.10, 0.22, 0.30, 0.70),
                Mean(cpuReference, 0.78, 0.90, 0.30, 0.70),
                Mean(cpuReference, 0.42, 0.58, 0.30, 0.45));
    std::printf("scheme3: mean=%.1f left=%.1f right=%.1f center=%.1f\n",
                Mean(scheme3Frame, 0, 1, 0, 1), Mean(scheme3Frame, 0.10, 0.22, 0.30, 0.70),
                Mean(scheme3Frame, 0.78, 0.90, 0.30, 0.70),
                Mean(scheme3Frame, 0.42, 0.58, 0.30, 0.45));
    std::printf("MAD=%.1f/255\n", Mad(cpuReference, scheme3Frame));

    const std::string outputDir = PreviewOutputDir();
    if (EnsurePreviewOutputDir(outputDir)) {
        rt::WriteRtPng(PreviewOutputPath(outputDir, "rt_preview_ab_cpu.png"), cpuReference.width,
                       cpuReference.height, cpuReference.rgba, reason);
        rt::WriteRtPng(PreviewOutputPath(outputDir, "rt_preview_ab_scheme3.png"),
                       scheme3Frame.width, scheme3Frame.height, scheme3Frame.rgba, reason);
    }

    if (std::getenv("MDS_PREVIEW_AB_CHECK")) {
        const double cpuMean = Mean(cpuReference, 0, 1, 0, 1);
        const double gpuMean = Mean(scheme3Frame, 0, 1, 0, 1);
        const double ratio = cpuMean > 1e-6 ? gpuMean / cpuMean : 0.0;
        const double mad = Mad(cpuReference, scheme3Frame);
        if (!(cpuMean > 2.0) || !(gpuMean > 2.0)) {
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
        std::fprintf(stderr, "usage: rt_preview_ab <scene.pmm> [width] [height]\n"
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
