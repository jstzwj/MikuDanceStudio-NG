#include "viewport.hpp"
#include "mikudancestudio/export_job.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <cmath>
#include <cstdio>
#include <stdexcept>

using namespace mikudancestudio;

namespace {
// Resolve the image actually copied into the film, not a HUD atlas or an
// unrelated texture upload. No readback from the presentation device.
const rhi::RgbaImage& SkyImage(const rhi::RenderFrame& frame) {
    if (frame.passes.empty() || !frame.passes.front().copy ||
        frame.passes.front().copy->destination != frame.finalColor)
        throw std::runtime_error("empty preview has no copy to final color");
    const auto key = frame.passes.front().copy->source;
    for (const auto& resource : frame.resources) {
        if (resource.key.id != key.id || resource.key.version != key.version ||
            resource.texture.levels.empty())
            continue;
        const auto& image = resource.texture.levels.front();
        if (!image.width || !image.height ||
            image.pixels.size() != 4ull * image.width * image.height)
            break;
        for (std::size_t i = 3; i < image.pixels.size(); i += 4)
            if (image.pixels[i] != 255)
                throw std::runtime_error("empty sky is not opaque");
        return image;
    }
    throw std::runtime_error("empty preview has no valid RGBA film upload");
}

void CheckEmptySkyBuilder() {
    render::SceneRenderList list;
    list.camera.width = 96;
    list.camera.height = 64;
    // LH perspective, vertical FOV 90 degrees, near 1 and far 100.
    list.camera.projection = {2.f / 3, 0, 0,          0, 0, 1, 0,           0,
                              0,       0, 100.f / 99, 1, 0, 0, -100.f / 99, 0};
    list.light.enabled = false;
    SceneDisplayOptions display;
    display.renderPath = SceneRenderPath::RayTracingGpu;
    rhi::RenderFrame film;
    if (!render::TryBuildEmptyReferencePreview(list, display, {}, film, 24, 16))
        throw std::runtime_error("default empty GPU preview not handled");
    const auto& image = SkyImage(film);
    if (!rhi::ValidateRenderFrame(film) || image.width != 96 || image.height != 64 ||
        film.passes.size() != 1)
        throw std::runtime_error("empty sky must fill viewport without a baked HUD");
    const auto* top = image.pixels.data() + 4 * (image.width / 2);
    const auto* horizon = top + 4 * (image.height / 2) * image.width;
    const auto* bottom = top + 4 * (image.height - 1) * image.width;
    if (top[2] <= top[0] || horizon[0] <= top[0] || horizon[0] <= bottom[0])
        throw std::runtime_error("expected blue sky, brighter horizon and darker ground");

    // Every miss must leave the caller's previous frame usable.
    const auto source = film.passes.front().copy->source;
    const auto rejected = [&] {
        if (render::TryBuildEmptyReferencePreview(list, display, {}, film) || film.passes.empty() ||
            !film.passes.front().copy || film.passes.front().copy->source.id != source.id ||
            film.passes.front().copy->source.version != source.version)
            throw std::runtime_error("ineligible sky shortcut replaced prior frame");
    };
    list.draws.emplace_back().indexCount = 3;
    rejected();
    list.draws.clear();
    list.groundGrid.lineDraws.emplace_back();
    rejected();
    list.groundGrid.lineDraws.clear();
    display.rayConfigPath = "custom.ray.txt";
    rejected();
    display.rayConfigPath.clear();
    display.renderPath = SceneRenderPath::RayTracing;
    rejected();

    display.renderPath = SceneRenderPath::RayTracingGpu;
    QTemporaryDir dir;
    if (!dir.isValid())
        throw std::runtime_error("cannot make sidecar test directory");
    const auto project = std::filesystem::u8path(dir.filePath("empty.pmm").toUtf8().constData());
    for (const auto* name : {"empty.ray.txt", "empty.pmm.ray.txt", "ray.txt"}) {
        QFile sidecar(dir.filePath(name));
        if (!sidecar.open(QIODevice::WriteOnly) || sidecar.write("exposure = 2\n") < 0)
            throw std::runtime_error("cannot write test sidecar");
        sidecar.close();
        if (render::CanUseDefaultReferenceSky(display, project))
            throw std::runtime_error(std::string("new sidecar did not invalidate sky: ") + name);
        if (!sidecar.remove() || !render::CanUseDefaultReferenceSky(display, project))
            throw std::runtime_error(std::string("sky still ineligible after removing ") + name);
    }
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    if (argc != 3)
        return 2;
    editor::EditorSession session;
    std::string asyncError;
    qt::Viewport viewport(session, std::filesystem::u8path(argv[1]));
    std::string reason;
    auto require = [&](bool ok, const char* label) {
        if (!ok)
            throw std::runtime_error(std::string(label) + " " + reason);
    };
    const bool emptyPresent = qEnvironmentVariableIsSet("MDS_TEST_REFERENCE_EMPTY_PRESENT");
    if (emptyPresent || qEnvironmentVariableIsSet("MDS_TEST_REFERENCE_RESIDENT_PRESENT")) {
        const auto platform = QGuiApplication::platformName();
#ifdef _WIN32
        require(platform == "windows", "Vulkan presentation test requires native Qt windows");
        // A mapped Win32 surface without drawing over the desktop or taking input.
        viewport.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus |
                          Qt::WindowTransparentForInput);
        viewport.setOpacity(0);
#else
        require(qEnvironmentVariable("MDS_QT_ISOLATED_DISPLAY") == "1" &&
                    (platform == "xcb" || platform.startsWith("wayland")),
                "Vulkan presentation test requires an isolated native display");
#endif
        session.SetRenderPath(SceneRenderPath::RayTracingGpu);
        auto options = viewport.Options();
        options.backend = rhi::Backend::Vulkan;
        viewport.SetOptions(options);
        viewport.resize(96, 64);
        viewport.changed = [&](bool ok, const std::string& error) {
            if (!ok)
                asyncError = error;
        };
        QElapsedTimer timer;
        if (emptyPresent) {
            viewport.show();
            const auto present = [&] {
                const auto before = viewport.PreviewDevicePresentations();
                timer.restart();
                do {
                    app.processEvents();
                    reason = asyncError;
                    require(reason.empty() && viewport.QueueFrame(reason),
                            "queue native empty sky");
                    if (viewport.PreviewDevicePresentations() > before)
                        break;
                    QThread::msleep(5);
                } while (timer.elapsed() < 30'000);
                require(viewport.PreviewDevicePresentations() > before && viewport.Submissions() &&
                            viewport.isExposed() &&
                            viewport.BackendType() == int(rhi::Backend::Vulkan),
                        "empty sky reached Vulkan surface");
                require(viewport.ActivePath() == SceneRenderPath::RayTracingGpu &&
                            viewport.ReferenceEngine() == "RayTracing (analytic sky)" &&
                            !viewport.ReferenceSamples() && !viewport.PresentedReferenceSamples() &&
                            !viewport.ReferenceResident() && !viewport.PreviewDeviceReadbacks(),
                        "empty GPU sky is not a traced sample");
                const auto& frame = viewport.PreparedFrame();
                require(frame.passes.size() == 2 && frame.passes.back().color &&
                            frame.passes.back().color->target == frame.finalColor &&
                            frame.passes.back().color->load == rhi::AttachmentLoad::Load &&
                            !frame.passes.back().draws.empty(),
                        "empty sky keeps viewport HUD as a separate pass");
                return SkyImage(frame);
            };
            const auto initial = present();
            require(viewport.PrepareFrame(initial.width, initial.height, reason) &&
                        viewport.ReferenceSamples() > 0 &&
                        viewport.PreparedFrame().passes.front().name.find("RayTracing (GPU,") == 0,
                    "synchronous empty GPU preparation still traces");
            require(viewport.Render(reason, true) && viewport.PresentedReferenceSamples() > 0 &&
                        viewport.ReferenceEngine().find("RayTracing (GPU,") == 0,
                    "hidden acceptance still presents a traced frame");
            auto camera = session.Runtime().Session()->Pose().camera;
            camera.rotation[0] += .65f;
            require(session.SetCamera(camera, reason), "pitch empty scene camera");
            const auto moved = present();
            require(initial.width == moved.width && initial.height == moved.height,
                    "orbit preserves film extent");
            std::size_t changed = 0;
            for (std::size_t i = 0; i < moved.pixels.size(); i += 4)
                changed += std::abs(int(initial.pixels[i]) - int(moved.pixels[i])) > 2;
            require(changed > moved.pixels.size() / 16, "orbit changes sky across the viewport");
            std::printf("Empty sky %ux%u: %zu changed pixels after pitch, %llu presents, %u spp\n",
                        moved.width, moved.height, changed,
                        static_cast<unsigned long long>(viewport.PreviewDevicePresentations()),
                        viewport.PresentedReferenceSamples());
        }
        const auto baseline = viewport.PreviewDevicePresentations();
        std::uint64_t firstPresent = 0;
        unsigned firstSamples = 0;
        bool firstTraced = false;
        // Observe at frame boundaries as well as after event dispatch: a nested render must
        // not hide a provisional raster present behind a subsequent traced frame.
        const auto observe = [&] {
            const auto n = viewport.PreviewDevicePresentations();
            if (firstPresent || n <= baseline)
                return;
            firstPresent = n;
            firstSamples = viewport.PresentedReferenceSamples();
            const auto& passes = viewport.PreparedFrame().passes;
            const auto& engine = viewport.ReferenceEngine();
            firstTraced = viewport.ActivePath() == SceneRenderPath::RayTracingGpu &&
                          engine.find("RayTracing (GPU,") == 0 && !passes.empty() &&
                          passes.front().name == engine && firstSamples > 0;
            std::printf("First geometry frame (%s): present %llu -> %llu, %s, %u spp\n",
                        emptyPresent ? "after analytic sky" : "cold open",
                        static_cast<unsigned long long>(baseline),
                        static_cast<unsigned long long>(n), engine.c_str(), firstSamples);
        };
        viewport.presentationBlocked = [&] {
            observe();
            return false;
        };
        require(session.Open(std::filesystem::u8path(argv[2]), reason), "open presentation scene");
        require(!session.Assets().models.empty() || !session.Assets().accessories.empty(),
                "presentation fixture has geometry");
        session.SetRenderPath(SceneRenderPath::RayTracingGpu);
        if (!emptyPresent)
            viewport.show();
        const bool expectResident = !qEnvironmentVariableIsSet("MDS_SCHEME3_NO_RESIDENT");
        timer.start();
        do {
            app.processEvents();
            observe();
            reason = asyncError;
            require(reason.empty() && viewport.QueueFrame(reason), "queue native preview");
            observe();
            if (firstPresent) {
                require(firstPresent == baseline + 1 && firstTraced,
                        "first geometry presentation must be GPU traced, with no raster prelude");
                const auto& engine = viewport.ReferenceEngine();
                require(viewport.isExposed() && viewport.BackendType() == int(rhi::Backend::Vulkan),
                        "preview reached native Vulkan surface");
                require(engine.find("scheme3 ") != std::string::npos &&
                            viewport.ReferenceResident() == expectResident,
                        "expected Scheme 3 presentation mode");
                if (expectResident)
                    require(viewport.PreviewDeviceReadbacks() == 0, "resident preview readback");
                if (viewport.PresentedReferenceSamples() > firstSamples) {
                    std::printf(
                        "%s: %u -> %u spp, %llu presents, %llu presentation-device reads\n",
                        engine.c_str(), firstSamples, viewport.PresentedReferenceSamples(),
                        static_cast<unsigned long long>(viewport.PreviewDevicePresentations()),
                        static_cast<unsigned long long>(viewport.PreviewDeviceReadbacks()));
                    viewport.presentationBlocked = {};
                    return 0;
                }
            }
            QThread::msleep(5);
        } while (timer.elapsed() < 30'000);
        reason = viewport.isExposed() ? viewport.PresentationReason() : "surface not exposed";
        require(false, "timed out waiting for native Vulkan presentation and refinement");
    }
    if (qEnvironmentVariableIsSet("MDS_TEST_REFERENCE_BENCH")) {
        require(session.Open(std::filesystem::u8path(argv[2]), reason), "open benchmark scene");
        session.SetRenderPath(SceneRenderPath::RayTracingGpu);
        for (int i = 0; i < 6; ++i) {
            if (i >= 3) {
                auto camera = session.Runtime().Session()->Pose().camera;
                camera.rotation[1] += .05f;
                require(session.SetCamera(camera, reason), "rotate benchmark camera");
            }
            QElapsedTimer timer;
            timer.start();
            require(viewport.PrepareFrame(960, 540, reason), "trace benchmark scene");
            std::printf("frame %d: %.1f ms\n", i, timer.nsecsElapsed() / 1.e6);
        }
        return 0;
    }
    CheckEmptySkyBuilder();
    auto setInformation = [&](bool enabled) {
        require(session.Edit(
                    "information",
                    [&](auto& doc, auto&) {
                        doc.view.fpsOverlay = enabled;
                        return true;
                    },
                    reason),
                "toggle information");
    };
    auto trace = [&](SceneRenderPath path = SceneRenderPath::RayTracing) {
        session.SetRenderPath(path);
        require(viewport.PrepareFrame(96, 64, reason), "prepare reference");
        const auto& frame = viewport.PreparedFrame();
        const bool info = session.Document().view.fpsOverlay;
        const bool controls = !session.Playing();
        require(viewport.ActivePath() == path &&
                    frame.passes.size() == (info || controls ? 2u : 1u) &&
                    (path == SceneRenderPath::RayTracing
                         ? frame.passes.front().name == "RayTracing"
                         : frame.passes.front().name.find("RayTracing (GPU,") == 0) &&
                    frame.passes.front().copy.has_value(),
                "reference pass");
        if (info || controls) {
            const auto& overlay = frame.passes.back();
            require(overlay.color && overlay.color->target == frame.finalColor &&
                        overlay.color->load == rhi::AttachmentLoad::Load &&
                        overlay.draws.size() == unsigned(controls) + 2u * unsigned(info),
                    "HUD loads completed trace");
            if (controls) {
                const auto& panel = overlay.draws.front();
                require(panel.textures[0].id == 0x7000000000000000ull &&
                            panel.drawVertexCount == 18,
                        "coordinate label and both XYZ rows over trace");
            }
            if (info)
                require(overlay.draws[unsigned(controls)].textures[0].id == 0x7000000000000007ull &&
                            overlay.draws.back().textures[0].id == 0x7000000000000009ull,
                        "FPS and shadow over trace");
        }
        const auto& pixels = frame.resources.front().texture.levels.front().pixels;
        require(pixels.size() == 96 * 64 * 4, "image extent");
        return std::vector<std::uint8_t>(pixels.begin(), pixels.end());
    };
    setInformation(false);
    auto exported = [&] {
        QImage image;
        require(qt::RenderImage(session.Runtime(), session.Assets(),
                                std::filesystem::u8path(argv[1]), viewport.Options(), 96, 64, image,
                                reason, session.DisplayOptions(), session.Effects(), session.Path(),
                                session.Selected().model),
                "export reference still");
        return image;
    };
    auto empty = trace();
    const auto firstPanelVersion =
        viewport.PreparedFrame().passes.back().draws.front().vertices.version;
    const auto clean = exported();
    require(viewport.ReferenceSamples() == 4, "first CPU preview batch");
    setInformation(true);
    session.CycleCoordinateSystem();
    trace();
    require(viewport.ReferenceSamples() == 8, "HUD changes preserve accumulated CPU samples");
    require(viewport.PreparedFrame().passes.back().draws.front().vertices.version >
                firstPanelVersion,
            "coordinate switch updates displayed atlas cells");
    require(!clean.isNull() && clean == exported(), "still export omits viewport HUD");
    setInformation(false);
    trace();
    require(viewport.ReferenceSamples() == 12, "hide FPS without resetting CPU history");
    require(session.Open(std::filesystem::u8path(argv[2]), reason), "open example");
    auto first = trace();
    require(viewport.ReferenceSamples() == 4 && first != empty, "new scene starts a new CPU film");
    auto refined = first;
    for (int i = 0; i < 16; ++i)
        refined = trace();
    require(viewport.ReferenceSamples() == 68 && refined != first,
            "CPU refinement past 64 samples");
    session.SetRenderPath(SceneRenderPath::Legacy);
    require(viewport.PrepareFrame(96, 64, reason) &&
                viewport.ActivePath() == SceneRenderPath::Legacy,
            "switch to fixed");
    require(first == trace(), "repeat after switching back");
    if (qEnvironmentVariableIsSet("MDS_TEST_REFERENCE_GPU")) {
        if (qEnvironmentVariable("MDS_TEST_REFERENCE_GPU") == "vulkan") {
            auto options = viewport.Options();
            options.backend = rhi::Backend::Vulkan;
            viewport.SetOptions(options);
        }
        const auto cpuStill = exported().convertToFormat(QImage::Format_RGBA8888);
        const auto gpu = trace(SceneRenderPath::RayTracingGpu);
        // Legacy starts with a single sample; Scheme 3 starts with a full batch.
        const bool scheme3 =
            viewport.PreparedFrame().passes.front().name.find("scheme3 ") != std::string::npos;
        const unsigned initialSamples = scheme3 ? 4 : 1;
        require(viewport.ReferenceSamples() == initialSamples, "first GPU preview batch");
        auto gpuAbove64 = gpu;
        for (int i = 0; i < 16; ++i)
            gpuAbove64 = trace(SceneRenderPath::RayTracingGpu);
        require(viewport.ReferenceSamples() == initialSamples + 64 && gpuAbove64 != gpu,
                "stationary GPU preview refines past 64");
        auto gpuAbove256 = gpuAbove64;
        for (int i = 0; i < 48; ++i)
            gpuAbove256 = trace(SceneRenderPath::RayTracingGpu);
        require(viewport.ReferenceSamples() == initialSamples + 256 && gpuAbove256 != gpuAbove64,
                "GPU refinement continues");
        auto reference = gpuAbove256;
        for (int i = 0; i < 192; ++i)
            reference = trace(SceneRenderPath::RayTracingGpu);
        const auto referenceSamples = initialSamples + 1024;
        require(viewport.ReferenceSamples() == referenceSamples,
                "uninterrupted stationary refinement");
        auto meanError = [&](const std::vector<std::uint8_t>& image) {
            double error = 0;
            for (size_t i = 0; i < image.size(); ++i)
                if (i % 4 != 3)
                    error += std::abs(int(image[i]) - reference[i]);
            return error / (image.size() / 4 * 3);
        };
        const auto firstError = meanError(gpu), error64 = meanError(gpuAbove64),
                   error256 = meanError(gpuAbove256);
        std::printf("Cornell RGB MAE against %u spp, at %u / %u / %u spp: %.3f / %.3f / %.3f\n",
                    referenceSamples, initialSamples, initialSamples + 64, initialSamples + 256,
                    firstError, error64, error256);
        require(firstError > error64 && error64 > error256, "static scene noise decreases");
        const auto gpuStill = exported().convertToFormat(QImage::Format_RGBA8888);
        require(gpu != empty && !gpuStill.isNull() && cpuStill.size() == gpuStill.size(),
                "GPU model preview and still");
        double absoluteError = 0;
        for (int y = 0; y < cpuStill.height(); ++y) {
            for (int x = 0; x < cpuStill.width(); ++x) {
                for (int c = 0; c < 3; ++c) {
                    const int i = 4 * x + c;
                    absoluteError +=
                        std::abs(int(cpuStill.constScanLine(y)[i]) - gpuStill.constScanLine(y)[i]);
                }
            }
        }
        std::printf("CPU/GPU still RGB mean absolute error: %.3f / 255\n",
                    absoluteError / (3 * cpuStill.width() * cpuStill.height()));
        render::ExportSettings sequence;
        sequence.width = 64;
        sequence.height = 48;
        sequence.last = 1;
        unsigned received = 0;
        auto sink = [&](const render::ExportFrame& frame, std::string&) {
            return frame.index == received++ && frame.rgba.size() == 64 * 48 * 4;
        };
        require(render::RunExport(render::CaptureExport(session), std::filesystem::u8path(argv[1]),
                                  viewport.Options(), sequence, sink, {}, reason) &&
                    received == 2,
                "GPU sequence export");
        setInformation(true);
        trace(SceneRenderPath::RayTracingGpu);
        require(viewport.ReferenceSamples() == referenceSamples + 4,
                "GPU FPS overlay preserves sampling history");
        setInformation(false);
        require(first == trace(), "CPU reference after GPU");
        require(session.Play(reason), "play static scene");
        trace(SceneRenderPath::RayTracingGpu);
        const unsigned playingSamples = viewport.ReferenceSamples();
        require(session.Advance(1.0 / 30.0, reason), "advance static scene");
        trace(SceneRenderPath::RayTracingGpu);
        require(viewport.ReferenceSamples() == playingSamples + 4,
                "static playback accumulates across frames");
        session.Pause();
    }
    const auto beforeCamera = trace();
    auto camera = session.Runtime().Session()->Pose().camera;
    camera.rotation[1] += .35f;
    require(session.SetCamera(camera, reason), "edit camera");
    require(beforeCamera != trace() && viewport.ReferenceSamples() == 4,
            "camera resets CPU accumulation");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
