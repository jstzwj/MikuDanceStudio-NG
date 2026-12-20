#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_camera: line %d: %s\n", line, what);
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
    if (!host.SubmitFrame(frame, &fence, reason) || !fence.Wait(10000) ||
        !host.ReadTarget(frame.FinalTarget(), readback, reason))
        return false;
    return true;
}

} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (const char* configured = std::getenv("MDS_TEST_MODEL"))
        model = configured;
    auto camera = HomePath("Public/mmd_resource/mmd-vmd/一騎當千Camera.vmd");
    if (const char* configured = std::getenv("MDS_TEST_CAMERA"))
        camera = configured;
    if (model.empty() || !std::filesystem::exists(model) || !assets ||
        !std::filesystem::exists(assets) || camera.empty() ||
        !std::filesystem::exists(camera)) {
        std::printf("graphics_api_camera skipped: model/assets/camera not found\n");
        return 77;
    }

    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.cameraMotionPath = camera;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_api_camera load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }

    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_camera skipped: %s\n", reason.c_str());
        return 77;
    }

    CHECK(scene->FrameCount() > 60);
    CHECK(scene->Seek(0, reason));
    CHECK(scene->CurrentFrame() == 0);
    CHECK(!scene->Seek(scene->FrameCount(), reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");
    CHECK(scene->Seek(0, reason));
    SceneFrame first;
    CHECK(scene->Build(first, reason));
    RenderTargetReadback firstReadback;
    CHECK(Render(*host, first, firstReadback, reason));

    CHECK(scene->Seek(60, reason));
    SceneFrame second;
    const bool secondBuilt = scene->Build(second, reason);
    if (!secondBuilt)
        std::printf("second build: %s\n", reason.c_str());
    CHECK(secondBuilt);
    RenderTargetReadback secondReadback;
    CHECK(Render(*host, second, secondReadback, reason));

    CHECK(!firstReadback.bytes.empty());
    CHECK(firstReadback.bytes.size() == secondReadback.bytes.size());
    CHECK(firstReadback.bytes != secondReadback.bytes);

    GraphicsCamera manual;
    manual.position = {0, 10, -30};
    CHECK(scene->SetCameraKey(0, manual, reason));
    CHECK(scene->Seek(0, reason));
    SceneFrame manualFirst;
    CHECK(scene->Build(manualFirst, reason));
    RenderTargetReadback manualFirstReadback;
    CHECK(Render(*host, manualFirst, manualFirstReadback, reason));
    CHECK(manualFirstReadback.bytes == firstReadback.bytes);

    CHECK(scene->SetCamera(manual, reason));
    CHECK(scene->Seek(60, reason));
    SceneFrame manualSecond;
    CHECK(scene->Build(manualSecond, reason));
    RenderTargetReadback manualSecondReadback;
    CHECK(Render(*host, manualSecond, manualSecondReadback, reason));
    CHECK(manualSecondReadback.bytes == secondReadback.bytes);
    std::printf("graphics_api_camera passed (frame0 != frame60, bytes=%zu)\n",
                firstReadback.bytes.size());
    return 0;
}
