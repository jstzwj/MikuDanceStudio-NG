// The interactive path-traced preview follows the document's output size
// (renderWidth/renderHeight) while the presented frame stays at viewport size.
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/scene_display_options.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

int failures = 0;

void Check(bool value, const char* what) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

} // namespace

int main() {
#ifdef _WIN32
    _putenv_s("MDS_RT_PREVIEW_EDGE", "");
#else
    unsetenv("MDS_RT_PREVIEW_EDGE");
#endif
    mikudancestudio::render::SceneRenderList list;
    list.camera.width = 2220;
    list.camera.height = 1668;
    mikudancestudio::SceneDisplayOptions display;
    display.renderPath = mikudancestudio::SceneRenderPath::RayTracing;
    mikudancestudio::rhi::BackendOptions backend;
    backend.backend = mikudancestudio::rhi::Backend::Null;
    mikudancestudio::rt::ReferencePreview preview;
    mikudancestudio::rhi::RenderFrame frame;
    std::string reason;
    const bool traced = mikudancestudio::render::TraceSceneFrame(
        list, display, {}, mikudancestudio::render::ReferenceQuality::Preview, frame, reason,
        backend, false, nullptr, &preview, true, false, {}, 640, 480);
    if (!traced) {
        std::fprintf(stderr, "FAIL: CPU preview trace failed: %s\n", reason.c_str());
        return 1;
    }
    std::printf("trace=%ux%u target=%ux%u\n", preview.frameOptions.width,
                preview.frameOptions.height,
                frame.targets.empty() ? 0u : frame.targets.front().description.width,
                frame.targets.empty() ? 0u : frame.targets.front().description.height);
    Check(preview.frameOptions.width == 640 && preview.frameOptions.height == 480,
          "interactive trace must use the requested document output size");
    Check(frame.targets.size() == 1 && frame.targets.front().description.width == 2220 &&
              frame.targets.front().description.height == 1668,
          "presented frame must remain at viewport size");
    if (failures)
        return 1;
    std::puts("rt_preview_resolution: ok");
    return 0;
}
