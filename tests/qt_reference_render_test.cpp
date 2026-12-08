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
    auto trace = [&] {
        session.SetRenderPath(SceneRenderPath::RayTracing);
        require(viewport.PrepareFrame(96, 64, reason), "prepare reference");
        const auto& frame = viewport.PreparedFrame();
        require(viewport.ActivePath() == SceneRenderPath::RayTracing && frame.passes.size() == 1 &&
                    frame.passes.front().name == "RayTracing" &&
                    frame.passes.front().copy.has_value(),
                "reference pass");
        const auto& pixels = frame.resources.front().texture.levels.front().pixels;
        require(pixels.size() == 96 * 64 * 4, "image extent");
        return std::vector<std::uint8_t>(pixels.begin(), pixels.end());
    };
    auto empty = trace();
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
