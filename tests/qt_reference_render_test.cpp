#include "viewport.hpp"
#include "mikudancestudio/export_job.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QThread>
#include <cstdio>
#include <stdexcept>

using namespace mikudancestudio;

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
    if (qEnvironmentVariableIsSet("MDS_TEST_REFERENCE_RESIDENT_PRESENT")) {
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
        require(session.Open(std::filesystem::u8path(argv[2]), reason), "open presentation scene");
        session.SetRenderPath(SceneRenderPath::RayTracingGpu);
        auto options = viewport.Options();
        options.backend = rhi::Backend::Vulkan;
        viewport.SetOptions(options);
        viewport.resize(96, 64);
        viewport.changed = [&](bool ok, const std::string& error) {
            if (!ok)
                asyncError = error;
        };
        viewport.show();
        QElapsedTimer timer;
        timer.start();
        unsigned firstSamples = 0;
        const bool expectResident = !qEnvironmentVariableIsSet("MDS_SCHEME3_NO_RESIDENT");
        do {
            app.processEvents();
            reason = asyncError;
            require(reason.empty() && viewport.QueueFrame(reason), "queue native preview");
            if (viewport.PreviewDevicePresentations() && viewport.PresentedReferenceSamples()) {
                const auto& engine = viewport.ReferenceEngine();
                require(viewport.isExposed() && viewport.BackendType() == int(rhi::Backend::Vulkan),
                        "preview reached native Vulkan surface");
                require(engine.find("scheme3 ") != std::string::npos &&
                            viewport.ReferenceResident() == expectResident,
                        "expected Scheme 3 presentation mode");
                if (expectResident)
                    require(viewport.PreviewDeviceReadbacks() == 0, "resident preview readback");
                if (!firstSamples)
                    firstSamples = viewport.PresentedReferenceSamples();
                if (viewport.PresentedReferenceSamples() > firstSamples) {
                    std::printf(
                        "%s: %u -> %u spp, %llu presents, %llu presentation-device reads\n",
                        engine.c_str(), firstSamples, viewport.PresentedReferenceSamples(),
                        static_cast<unsigned long long>(viewport.PreviewDevicePresentations()),
                        static_cast<unsigned long long>(viewport.PreviewDeviceReadbacks()));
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
