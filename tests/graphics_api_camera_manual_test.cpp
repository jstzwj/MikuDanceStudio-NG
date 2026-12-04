#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_camera_manual: line %d: %s\n", line, what);
    return line;
}
#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)
std::filesystem::path HomePath(const char* relative) {
    if (const char* home = std::getenv("HOME"))
        return std::filesystem::path(home) / relative;
    return {};
}
bool Render(GraphicsHost& host, const SceneFrame& frame, RenderTargetReadback& readback,
            std::string& reason) {
    GraphicsFence fence;
    return host.SubmitFrame(frame, &fence, reason) && fence.Wait(10000) &&
           host.ReadTarget(frame, readback, reason);
}
} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (!assets || model.empty() || !std::filesystem::exists(model) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_camera_manual skipped: inputs not found\n");
        return 77;
    }
    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 96;
    description.height = 96;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene)
        return Fail(__LINE__, "scene load");
    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_camera_manual skipped: %s\n", reason.c_str());
        return 77;
    }

    SceneFrame defaultFrame;
    CHECK(scene->Build(defaultFrame, reason));
    RenderTargetReadback defaultReadback;
    CHECK(Render(*host, defaultFrame, defaultReadback, reason));

    GraphicsCamera camera;
    camera.position = {0, 10, -30};
    camera.rotation = {0, 0, 0};
    camera.distance = -45;
    camera.fov = 45;
    CHECK(scene->SetCamera(camera, reason));
    SceneFrame cameraFrame;
    CHECK(scene->Build(cameraFrame, reason));
    RenderTargetReadback cameraReadback;
    CHECK(Render(*host, cameraFrame, cameraReadback, reason));
    CHECK(defaultReadback.bytes.size() == cameraReadback.bytes.size());
    CHECK(defaultReadback.bytes != cameraReadback.bytes);

    GraphicsCamera perspective = camera;
    perspective.perspective = 1;
    CHECK(scene->SetCamera(perspective, reason));
    SceneFrame perspectiveFrame;
    CHECK(scene->Build(perspectiveFrame, reason));
    RenderTargetReadback perspectiveReadback;
    CHECK(Render(*host, perspectiveFrame, perspectiveReadback, reason));
    CHECK(perspectiveReadback.bytes.size() == cameraReadback.bytes.size());
    CHECK(perspectiveReadback.bytes != cameraReadback.bytes);

    GraphicsCamera invalid = camera;
    invalid.fov = 0;
    CHECK(!scene->SetCamera(invalid, reason));
    CHECK(reason == "graphics_camera_invalid");

    GraphicsCamera parented = camera;
    parented.parentModel = 0;
    parented.parentBone = 0;
    CHECK(scene->HasCameraOverride());
    CHECK(scene->SetCamera(parented, reason));
    CHECK(scene->HasFixedCamera());
    CHECK(!scene->HasCameraKeys());
    GraphicsCamera current;
    CHECK(scene->CurrentCamera(current));
    CHECK(current.parentModel == 0);
    CHECK(current.parentBone == 0);
    SceneFrame parentFrame;
    CHECK(scene->Build(parentFrame, reason));
    RenderTargetReadback parentReadback;
    CHECK(Render(*host, parentFrame, parentReadback, reason));
    CHECK(parentReadback.bytes.size() == cameraReadback.bytes.size());
    std::printf("graphics_api_camera_manual passed (bytes=%zu)\n", cameraReadback.bytes.size());
    return 0;
}
