#include "viewport.hpp"
#include <QApplication>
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
    auto trace = [&] {
        session.SetRenderPath(SceneRenderPath::RayTracing);
        require(viewport.PrepareFrame(96, 64, reason), "prepare reference");
        const auto& frame = viewport.PreparedFrame();
        const bool info = session.Document().view.fpsOverlay;
        require(viewport.ActivePath() == SceneRenderPath::RayTracing &&
                    frame.passes.size() == (info ? 2u : 1u) &&
                    frame.passes.front().name == "RayTracing" &&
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
    auto camera = session.Runtime().Session()->Pose().camera;
    camera.rotation[1] += .35f;
    require(session.SetCamera(camera, reason), "edit camera");
    require(first != trace(), "camera changes reference");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
