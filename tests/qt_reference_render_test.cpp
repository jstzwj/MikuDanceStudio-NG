#include "viewport.hpp"
#include "mikudancestudio/export_job.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <cstdio>
#include <stdexcept>

using namespace mikudancestudio;

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    if (argc != 3)
        return 2;
    editor::EditorSession session;
    qt::Viewport viewport(session, std::filesystem::u8path(argv[1]));
    std::string reason;
    auto require = [&](bool ok, const char* label) {
        if (!ok)
            throw std::runtime_error(std::string(label) + " " + reason);
    };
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
        require(viewport.ActivePath() == path &&
                    frame.passes.size() == (info ? 2u : 1u) &&
                    (path == SceneRenderPath::RayTracing ? frame.passes.front().name == "RayTracing"
                                                        : frame.passes.front().name.find("RayTracing (GPU,") == 0) &&
                    frame.passes.front().copy.has_value(),
                "reference pass");
        if (info) {
            const auto& overlay = frame.passes.back();
            require(overlay.color && overlay.color->target == frame.finalColor &&
                        overlay.color->load == rhi::AttachmentLoad::Load &&
                        overlay.draws.size() == 2 &&
                        overlay.draws[0].textures[0].id == 0x7000000000000007ull &&
                        overlay.draws[1].textures[0].id == 0x7000000000000009ull,
                    "font and shadow over trace");
        }
        const auto& pixels = frame.resources.front().texture.levels.front().pixels;
        require(pixels.size() == 96 * 64 * 4, "image extent");
        return std::vector<std::uint8_t>(pixels.begin(), pixels.end());
    };
    setInformation(false);
    auto exported = [&] {
        QImage image;
        require(qt::RenderImage(session.Runtime(), session.Assets(), std::filesystem::u8path(argv[1]),
                                viewport.Options(), 96, 64, image, reason, session.DisplayOptions(),
                                session.Effects(), session.Path(), session.Selected().model), "export reference still");
        return image;
    };
    auto empty = trace();
    const auto clean = exported();
    setInformation(true);
    require(empty == trace(), "FPS preserves reference pixels");
    require(!clean.isNull() && clean == exported(), "still export omits viewport FPS");
    const auto builds = viewport.FrameBuilds();
    require(empty == trace() && viewport.FrameBuilds() == builds,
            "reuse static reference with FPS");
    setInformation(false);
    require(empty == trace(), "hide FPS");
    require(session.Open(std::filesystem::u8path(argv[2]), reason), "open example");
    auto first = trace();
    require(first != empty, "geometry visible");
    session.SetRenderPath(SceneRenderPath::Legacy);
    require(viewport.PrepareFrame(96, 64, reason) &&
                viewport.ActivePath() == SceneRenderPath::Legacy,
            "switch to fixed");
    require(first == trace(), "repeat after switching back");
    if (qEnvironmentVariableIsSet("MDS_TEST_REFERENCE_GPU")) {
        const auto cpuStill = exported().convertToFormat(QImage::Format_RGBA8888);
        const auto gpu = trace(SceneRenderPath::RayTracingGpu);
        require(trace(SceneRenderPath::RayTracingGpu) != gpu, "stationary GPU preview refines");
        const auto gpuStill = exported().convertToFormat(QImage::Format_RGBA8888);
        require(gpu != empty && !gpuStill.isNull() && cpuStill.size() == gpuStill.size(),
                "GPU model preview and still");
        double absoluteError = 0;
        for (int y = 0; y < cpuStill.height(); ++y) {
            for (int x = 0; x < cpuStill.width(); ++x) {
                for (int c = 0; c < 3; ++c) {
                    const int i = 4 * x + c;
                    absoluteError += std::abs(int(cpuStill.constScanLine(y)[i]) - gpuStill.constScanLine(y)[i]);
                }
            }
        }
        std::printf("CPU/GPU still RGB mean absolute error: %.3f / 255\n",
                    absoluteError / (3 * cpuStill.width() * cpuStill.height()));
        render::ExportSettings sequence;
        sequence.width=64; sequence.height=48; sequence.last=1;
        unsigned received=0;
        auto sink=[&](const render::ExportFrame& frame,std::string&) {
            return frame.index==received++ && frame.rgba.size()==64*48*4;
        };
        require(render::RunExport(render::CaptureExport(session),std::filesystem::u8path(argv[1]),
                                  viewport.Options(),sequence,sink,{},reason) && received==2,
                "GPU sequence export");
        setInformation(true);
        require(trace(SceneRenderPath::RayTracingGpu) == gpu, "GPU FPS preserves pixels");
        setInformation(false);
        require(first == trace(), "CPU reference after GPU");
    }
    auto camera = session.Runtime().Session()->Pose().camera;
    camera.rotation[1] += .35f;
    require(session.SetCamera(camera, reason), "edit camera");
    require(first != trace(), "camera changes reference");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
