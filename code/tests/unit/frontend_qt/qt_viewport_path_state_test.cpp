// Viewport render-path state: the path the viewport actually ran, the resolved
// request (MDS_RENDER_PATH included), and the fallback reason must be readable
// without guessing from the session's display options.
#include "viewport.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"

#include <QApplication>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

using namespace mikudancestudio;

namespace {
void Check(bool ok, const char* what, const std::string& reason = {}) {
    if (!ok)
        throw std::runtime_error(std::string(what) + (reason.empty() ? "" : " (" + reason + ")"));
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    Check(argc >= 2, "usage: qt_viewport_path_state_test <assets>");
    Check(QGuiApplication::platformName() == "offscreen", "offscreen platform required");
    qunsetenv("MDS_RENDER_PATH");

    editor::EditorSession session;
    qt::Viewport viewport(session, std::filesystem::u8path(argv[1]));
    std::string reason;

    Check(!viewport.CurrentPathState().prepared,
          "no effective render path is reported before the first prepared frame");
    Check(session.DisplayOptions().renderPath == SceneRenderPath::RayDefault,
          "session defaults to the Ray-MMD request");

    // Wireframe keeps Ray-MMD from running; the fallback names its reason.
    session.SetWireframe(true);
    Check(viewport.PrepareFrame(64, 48, reason), "wireframe frame prepares", reason);
    auto state = viewport.CurrentPathState();
    Check(state.prepared && state.requested == SceneRenderPath::RayDefault &&
              state.active == SceneRenderPath::Legacy,
          "Ray-MMD falls back to Legacy for wireframe");
    Check(state.fallbackReason == "wireframe", "fallback reason names wireframe",
          state.fallbackReason);
    Check(viewport.ActivePath() == SceneRenderPath::Legacy && !viewport.RayPathActive(),
          "ActivePath mirrors the recorded effective path");

    // Without a presentation device the headless preparation cannot build Ray
    // frames; that is reported as its own reason rather than silently assumed.
    session.SetWireframe(false);
    Check(viewport.PrepareFrame(64, 48, reason), "plain frame prepares", reason);
    state = viewport.CurrentPathState();
    Check(state.requested == SceneRenderPath::RayDefault &&
              state.active == SceneRenderPath::Legacy &&
              state.fallbackReason == "ray-pipeline-unsupported",
          "a headless Ray-MMD prepare reports the missing Ray pipeline", state.fallbackReason);

    // An explicit Legacy request is not a fallback, even with wireframe on.
    session.SetRenderPath(SceneRenderPath::Legacy);
    session.SetWireframe(true);
    Check(viewport.PrepareFrame(64, 48, reason), "explicit Legacy frame prepares", reason);
    state = viewport.CurrentPathState();
    Check(state.requested == SceneRenderPath::Legacy && state.active == SceneRenderPath::Legacy &&
              state.fallbackReason.empty(),
          "an explicit Legacy selection carries no fallback reason");

    // MDS_RENDER_PATH overrides the request the renderer and exporter resolve;
    // the viewport state must report that override, not the session choice.
    session.SetRenderPath(SceneRenderPath::RayDefault);
    qputenv("MDS_RENDER_PATH", "legacy");
    Check(viewport.PrepareFrame(64, 48, reason), "env-overridden frame prepares", reason);
    state = viewport.CurrentPathState();
    Check(state.requested == SceneRenderPath::Legacy && state.active == SceneRenderPath::Legacy &&
              state.fallbackReason.empty(),
          "MDS_RENDER_PATH=legacy is the requested and active path");
    const auto snapshotDisplay = session.DisplayOptions();
    Check(ray::ResolveSceneRenderPath(snapshotDisplay) == SceneRenderPath::Legacy,
          "export snapshot display resolves to the same overridden path");

    // Clearing the override returns to the stored request and the fallback.
    qunsetenv("MDS_RENDER_PATH");
    Check(viewport.PrepareFrame(64, 48, reason), "frame after clearing the override prepares",
          reason);
    state = viewport.CurrentPathState();
    Check(state.requested == SceneRenderPath::RayDefault &&
              state.active == SceneRenderPath::Legacy && state.fallbackReason == "wireframe",
          "clearing MDS_RENDER_PATH restores the stored Ray-MMD request");

    std::cout << "qt_viewport_path_state PASS\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
}
