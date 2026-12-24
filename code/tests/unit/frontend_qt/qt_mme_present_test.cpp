#include "viewport.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QThread>
#include <fstream>
#include <iostream>
using namespace mikudancestudio;
std::string reason;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << __LINE__ << ": " << #x << ": " << reason << '\n';                         \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)
int main(int argc, char** argv) {
#ifndef _WIN32
    CHECK(qEnvironmentVariable("MDS_QT_ISOLATED_DISPLAY") == "1");
#endif
    QApplication app(argc, argv);
#ifdef _WIN32
    CHECK(QGuiApplication::platformName() == "windows");
#endif
    if (argc == 4 && std::string(argv[1]) == "--hybrid") {
        editor::EditorSession session;
        CHECK(session.Open(std::filesystem::absolute(argv[2]), reason));
        CHECK(session.Document().view.captureMode != 0);
        session.SetRenderPath(SceneRenderPath::RayDefault);
        auto hybrid = session.DisplayOptions().hybridRt;
        hybrid.overrideActive = hybrid.enabled = true;
        hybrid.quality = HybridRtQuality::Balanced;
        session.SetHybridRtOptions(hybrid);
        qt::Viewport viewport(session, std::filesystem::absolute(argv[3]));
        rhi::BackendOptions options;
        options.backend = rhi::Backend::Vulkan;
        viewport.SetOptions(options);
        viewport.resize(512, 384);
#ifndef _WIN32
        viewport.show();
        app.processEvents();
#endif
        for (unsigned n = 0; n < 12; ++n) {
            CHECK(session.Seek(n, reason));
            CHECK(viewport.QueueFrame(reason, true));
            CHECK(viewport.FramesInFlight() == (n == 0 ? 1u : 2u));
        }
        CHECK(viewport.FlushFrames(reason));
        CHECK(viewport.Submissions() == 12 && viewport.PreparedFrame().source.frame == 11);
        const auto& passes = viewport.PreparedFrame().passes;
        CHECK(!passes.empty() && passes.front().name == "ray_hybrid_rt" && passes.front().copy);
        std::cout << "frames=12 inflight=2 shared=" << bool(passes.front().copy->shared) << '\n';
        viewport.resize(397, 301);
        CHECK(session.Seek(0, reason) && viewport.QueueFrame(reason, true));
        CHECK(viewport.FlushFrames(reason) && viewport.Submissions() == 13);
        CHECK(viewport.PreparedFrame().source.frame == 0);
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "--reference") {
        editor::EditorSession session;
        CHECK(session.Open(std::filesystem::absolute(argv[2]), reason));
        session.SetRenderPath(SceneRenderPath::RayTracingGpu);
        qt::Viewport viewport(session, std::filesystem::absolute(argv[3]));
        rhi::BackendOptions options;
        options.backend = qEnvironmentVariable("MDS_GPU_BACKEND") == "d3d12" ? rhi::Backend::D3D12
                                                                             : rhi::Backend::Vulkan;
        viewport.SetOptions(options);
        viewport.resize(808, 606);
        for (unsigned frame = 0; frame < 2; ++frame) {
            if (frame) {
                // A paused PMM can have continuously settling hair and cloth.
                // Idle simulation must not restart the progressive film.
                const auto firstSamples = viewport.PresentedReferenceSamples();
                CHECK(firstSamples > 0);
                const auto before = viewport.Submissions();
                QElapsedTimer refinement;
                refinement.start();
                while (viewport.Submissions() == before && refinement.elapsed() < 90000) {
                    CHECK(session.TickIdle(1. / 60., reason));
                    CHECK(viewport.QueueFrame(reason, true));
                    QThread::msleep(16);
                }
                CHECK(viewport.PresentedReferenceSamples() > firstSamples);
                std::cout << "paused_spp=" << firstSamples << " -> "
                          << viewport.PresentedReferenceSamples() << std::endl;
                // Supersede a refinement while the compute device is busy.
                CHECK(viewport.QueueFrame(reason, true));
                QThread::msleep(50);
                CHECK(session.Seek(frame, reason));
                viewport.resize(407, 303);
            }
            const auto previous = viewport.Submissions();
            QElapsedTimer timer;
            timer.start();
            CHECK(viewport.QueueFrame(reason, true));
            const auto initial = timer.elapsed();
            CHECK(viewport.Submissions() == previous);
            qint64 peak = 0;
            unsigned ticks = 0;
            while (viewport.Submissions() == previous && timer.elapsed() < 90000) {
                QThread::msleep(8);
                const auto start = timer.elapsed();
                app.processEvents();
                CHECK(viewport.QueueFrame(reason, true));
                peak = std::max(peak, timer.elapsed() - start);
                ++ticks;
            }
            CHECK(viewport.Submissions() > previous);
            const auto& output = viewport.PreparedFrame();
            CHECK(output.source.frame == frame && !output.passes.empty());
            CHECK(output.passes.front().copy);
            const auto& copy = *output.passes.front().copy;
            std::cout << "frame=" << frame << " elapsed_ms=" << timer.elapsed()
                      << " initial_ms=" << initial << " ticks=" << ticks << " peak_ms=" << peak
                      << " shared=" << bool(copy.shared)
                      << " resident=" << viewport.ReferenceResident()
                      << " readbacks=" << viewport.PreviewDeviceReadbacks() << std::endl;
            CHECK(peak < 500);
        }
        return 0;
    }
    CHECK(argc == 3);
    const auto root = std::filesystem::absolute(argv[1]);
    std::filesystem::copy(MDS_EDITOR_EFFECTS_DIR, root / "effects",
                          std::filesystem::copy_options::recursive);
    editor::EditorSession session;
    CHECK(session.ImportModel(root / "triangle.pmx", reason));
    CHECK(session.ImportAccessory(root / "bound.x", reason));
    const editor::EffectAddress model{false, 0, -1}, carrier{true, 0, -1};
    qt::Viewport viewport(session, std::filesystem::absolute(argv[2]));
    rhi::BackendOptions options;
    const auto api = qEnvironmentVariable("MDS_GPU_BACKEND");
    options.backend = api == "d3d12"    ? rhi::Backend::D3D12
                      : api == "d3d11"  ? rhi::Backend::D3D11
                      : api == "vulkan" ? rhi::Backend::Vulkan
                      : api == "metal"  ? rhi::Backend::Metal
                                        : rhi::DefaultBackend();
    if (qEnvironmentVariable("MDS_GPU_DRIVER") == "software")
        options.driver = rhi::BackendDriver::Software;
    options.vulkanLibrary = qEnvironmentVariable("MDS_TEST_VULKAN_LIBRARY").toStdString();
    viewport.SetOptions(options);
    std::thread::id renderThread, rhiThread;
    viewport.resize(127, 95);
    const auto expose = [&] {
#ifndef _WIN32
        viewport.show();
        QElapsedTimer deadline;
        deadline.start();
        while (!viewport.isExposed() && deadline.elapsed() < 5000) {
            app.processEvents();
            QThread::msleep(5);
        }
#endif
    };
    expose();
    session.SetRenderPath(SceneRenderPath::RayDefault);
    for (unsigned n = 0; n < 4; ++n) {
        CHECK(session.Seek(n, reason));
        CHECK(viewport.QueueFrame(reason, true));
        CHECK(viewport.FramesInFlight() == (n == 0 ? 1u : 2u));
    }
    CHECK(viewport.FlushFrames(reason));
    CHECK(viewport.FramesInFlight() == 0 && viewport.Submissions() == 4);
    CHECK(viewport.PreparedFrame().source.frame == 3);
    CHECK(session.Seek(4, reason));
    CHECK(viewport.QueueFrame(reason, true));
    CHECK(viewport.FramesInFlight() == 1);
    viewport.resize(133, 97);
    CHECK(session.Seek(5, reason));
    CHECK(viewport.QueueFrame(reason, true));
    CHECK(viewport.FramesInFlight() == 1 && viewport.Submissions() == 5);
    CHECK(session.AssignEffect(model, root / "effects/Material.fx", reason));
    CHECK(session.AssignEffect(carrier, root / "effects/Scene.fx", reason));
    CHECK(viewport.QueueFrame(reason, true));
    CHECK(viewport.FramesInFlight() == 0 && viewport.Submissions() == 7);
    CHECK(viewport.EffectReport().find("submitted-and-committed") == 0);
    viewport.SetFrameProfiling(true);
    for (unsigned n = 0; n < 3; ++n) {
        CHECK(session.Seek(n, reason));
        const auto updates = session.Runtime().Counters().frames;
        viewport.resize(127 + 2 * n, 95 + 2 * n);
        CHECK(viewport.Render(reason, true));
        const auto& timing = viewport.CpuTimings();
        if (!n) {
            renderThread = timing.renderThread;
            rhiThread = timing.rhiThread;
            CHECK(renderThread != std::thread::id{} && rhiThread != std::thread::id{});
            CHECK(renderThread != std::this_thread::get_id());
            CHECK(rhiThread != std::this_thread::get_id() && renderThread != rhiThread);
        }
        CHECK(timing.renderThread == renderThread && timing.rhiThread == rhiThread);
        CHECK(viewport.EffectReport().find("submitted-and-committed") == 0);
        const auto submissions = viewport.Submissions();
        CHECK(viewport.Render(reason, true));
        CHECK(viewport.Submissions() == submissions + 1);
        CHECK(session.Runtime().Counters().frames == updates);
        CHECK(viewport.Reset(reason));
        CHECK(viewport.Render(reason, true));
        CHECK(viewport.CpuTimings().rhiThread == rhiThread);
    }
    viewport.destroy();
    expose();
    CHECK(viewport.Render(reason, true));
    std::ofstream(root / "effects/broken.fx") << "unsupported syntax";
    CHECK(session.AssignEffect(model, root / "effects/broken.fx", reason));
    const auto updates = session.Runtime().Counters().frames;
    const auto beforeError = viewport.Submissions();
    CHECK(!viewport.Render(reason, true) && !reason.empty());
    // A new clear-only error surface was submitted; the old scene was not
    // reused, and the failed schedule was never reported as committed.
    CHECK(viewport.Submissions() == beforeError + 1);
    CHECK(viewport.EffectReport().find("submitted-and-committed") != 0);
    CHECK(!viewport.Render(reason, true));
    CHECK(viewport.Submissions() == beforeError + 2);
    CHECK(session.Runtime().Counters().frames == updates);
    std::filesystem::copy_file(root / "effects/Material.fx", root / "effects/broken.fx",
                               std::filesystem::copy_options::overwrite_existing);
    CHECK(session.ReloadEffect(model, reason));
    CHECK(viewport.Render(reason, true));
    CHECK(viewport.EffectReport().find("submitted-and-committed") == 0);
    CHECK(session.Runtime().Counters().frames == updates);
    CHECK(session.UnloadModel(0, reason));
    CHECK(viewport.Render(reason, true));
#ifdef _WIN32
    CHECK(!viewport.isVisible());
#endif
    std::cout
        << "Qt MME native presentation: submit/commit, resize, seek, reset, surface recreation, error surface, reload, unload passed\n";
}
