// W-28/W-340: viewport-only display backdrop pass-through. The viewport keeps
// it as display state (never in the session, document or SceneDisplayOptions),
// passes it only to Legacy/RayDefault frame builds, invalidates the cached
// frame when it changes, and is exactly the old build when absent.
#include "viewport.hpp"
#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/viewport_display_background.hpp"

#include <QApplication>
#include <QGuiApplication>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace mikudancestudio;

namespace {
void Check(bool ok, const char* what, const std::string& reason = {}) {
    if (!ok)
        throw std::runtime_error(std::string(what) + (reason.empty() ? "" : " (" + reason + ")"));
}
const rhi::FramePass* ScenePass(const rhi::RenderFrame& frame) {
    for (const auto& pass : frame.passes)
        if (pass.name == "scene")
            return &pass;
    return nullptr;
}
bool Near(float a, float b) {
    return std::fabs(a - b) < 1e-4f;
}
bool ClearIs(const rhi::FrameAttachment& attachment, float r, float g, float b, float a) {
    return Near(attachment.clear.red, r) && Near(attachment.clear.green, g) &&
           Near(attachment.clear.blue, b) && Near(attachment.clear.alpha, a);
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    Check(argc >= 2, "usage: qt_viewport_display_background_test <assets>");
    Check(QGuiApplication::platformName() == "offscreen", "offscreen platform required");
    qunsetenv("MDS_RENDER_PATH");

    editor::EditorSession session;
    session.SetRenderPath(SceneRenderPath::Legacy);
    qt::Viewport viewport(session, std::filesystem::u8path(argv[1]));
    std::string reason;

    Check(!viewport.StageDisplayOnlyBackground().has_value(),
          "the display backdrop is absent by default");
    Check(viewport.PrepareFrame(64, 48, reason), "baseline Legacy frame prepares", reason);
    const auto baselineBuilds = viewport.FrameBuilds();
    const auto* basePass = ScenePass(viewport.PreparedFrame());
    Check(basePass && basePass->color, "Legacy frame has a scene colour attachment");
    Check(ClearIs(*basePass->color, 1.0f, 1.0f, 1.0f, 0.0f),
          "baseline Legacy clear is the original white");
    const auto revisionBefore = session.Revision();
    const auto displayBefore = session.DisplayOptions();

    // Setting the Velvet B backdrop only touches viewport display state.
    const auto b = DefaultVelvetStageBackground();
    Check(b.enabled && b.rgb == std::array<std::uint8_t, 3>{0x56, 0x50, 0x56},
          "Velvet default is B #565056");
    viewport.SetStageDisplayOnlyBackground(b);
    Check(viewport.StageDisplayOnlyBackground() == std::optional<ViewportDisplayBackground>(b),
          "getter returns the backdrop");
    Check(session.Revision() == revisionBefore && !session.Dirty(),
          "the backdrop does not edit the session/document");
    Check(session.DisplayOptions().renderPath == displayBefore.renderPath &&
              session.DisplayOptions().wireframe == displayBefore.wireframe,
          "SceneDisplayOptions is untouched");
    Check(viewport.PrepareFrame(64, 48, reason), "Legacy frame with B prepares", reason);
    Check(viewport.FrameBuilds() > baselineBuilds, "changing the backdrop rebuilds the frame");
    const auto* bPass = ScenePass(viewport.PreparedFrame());
    Check(bPass && bPass->color, "backdrop frame has a scene colour attachment");
    Check(ClearIs(*bPass->color, 0x56 / 255.0f, 0x50 / 255.0f, 0x56 / 255.0f, 1.0f),
          "Legacy clear is the B backdrop (sRGB/255, opaque)");

    // The same backdrop keeps the cached frame.
    const auto bBuilds = viewport.FrameBuilds();
    viewport.SetStageDisplayOnlyBackground(b);
    Check(viewport.PrepareFrame(64, 48, reason), "cached Legacy frame prepares", reason);
    Check(viewport.FrameBuilds() == bBuilds, "an identical backdrop does not rebuild");

    // Another colour rebuilds and reaches the clear colour.
    viewport.SetStageDisplayOnlyBackground(ViewportDisplayBackground{true, {0x26, 0x21, 0x27}});
    Check(viewport.PrepareFrame(64, 48, reason), "Legacy frame with C prepares", reason);
    Check(viewport.FrameBuilds() > bBuilds, "a different backdrop rebuilds the frame");
    const auto* cPass = ScenePass(viewport.PreparedFrame());
    Check(cPass && cPass->color &&
              ClearIs(*cPass->color, 0x26 / 255.0f, 0x21 / 255.0f, 0x27 / 255.0f, 1.0f),
          "Legacy clear follows the requested backdrop colour");

    // Disabled normalizes to absent and restores the original clear.
    viewport.SetStageDisplayOnlyBackground(ViewportDisplayBackground{false, {0x56, 0x50, 0x56}});
    Check(!viewport.StageDisplayOnlyBackground().has_value(),
          "disabled is normalized to no backdrop");
    Check(viewport.PrepareFrame(64, 48, reason), "Legacy frame after clearing prepares", reason);
    const auto* clearedPass = ScenePass(viewport.PreparedFrame());
    Check(clearedPass && clearedPass->color && ClearIs(*clearedPass->color, 1.0f, 1.0f, 1.0f, 0.0f),
          "clearing the backdrop restores the original Legacy clear");

    // An explicit project background wins over the display backdrop.
    Check(session.Edit(
              "black-background",
              [](format::PmmSceneDocument& document, std::string&) {
                  document.appearance.blackBackground = true;
                  return true;
              },
              reason),
          "black background edit applies", reason);
    viewport.SetStageDisplayOnlyBackground(b);
    Check(viewport.PrepareFrame(64, 48, reason), "Legacy frame with project black prepares",
          reason);
    const auto* blackPass = ScenePass(viewport.PreparedFrame());
    Check(blackPass && blackPass->color && ClearIs(*blackPass->color, 0.0f, 0.0f, 0.0f, 0.0f),
          "project blackBackground wins over the display backdrop");

    // nullopt clears the display state and is equivalent to the old build.
    viewport.SetStageDisplayOnlyBackground(std::nullopt);
    Check(!viewport.StageDisplayOnlyBackground().has_value(), "nullopt clears the backdrop");

    std::cout << "qt_viewport_display_background PASS\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
}
