#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_camera_keys: line %d: %s\n", line, what);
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
        std::printf("graphics_api_camera_keys skipped: inputs not found\n");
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

    GraphicsCamera a;
    a.position = {0, 10, -30};
    GraphicsCamera b = a;
    b.position = {10, 10, -30};
    CHECK(scene->SetCameraKey(0, a, reason));
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->FrameCount() > 30);
    CHECK(scene->HasFrameRange());
    CHECK(scene->HasCameraKeys());
    CHECK(!scene->HasFixedCamera());
    GraphicsCamera invalid = a;
    invalid.fov = 0;
    CHECK(!scene->SetCameraKey(60, invalid, reason));
    CHECK(reason == "graphics_camera_invalid");

    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_camera_keys skipped: %s\n", reason.c_str());
        return 77;
    }
    CHECK(scene->Seek(0, reason));
    SceneFrame first;
    CHECK(scene->Build(first, reason));
    RenderTargetReadback aReadback;
    CHECK(Render(*host, first, aReadback, reason));
    CHECK(scene->Seek(30, reason));
    SceneFrame second;
    CHECK(scene->Build(second, reason));
    RenderTargetReadback bReadback;
    CHECK(Render(*host, second, bReadback, reason));
    CHECK(aReadback.bytes.size() == bReadback.bytes.size());
    CHECK(aReadback.bytes != bReadback.bytes);
    CHECK(scene->Seek(15, reason));
    SceneFrame middle;
    CHECK(scene->Build(middle, reason));
    RenderTargetReadback middleReadback;
    CHECK(Render(*host, middle, middleReadback, reason));
    CHECK(middleReadback.bytes.size() == aReadback.bytes.size());
    CHECK(middleReadback.bytes != aReadback.bytes);
    CHECK(middleReadback.bytes != bReadback.bytes);

    b.interpolation[0] = {0, 0, 127, 127};
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->Seek(15, reason));
    SceneFrame easedFrame;
    CHECK(scene->Build(easedFrame, reason));
    RenderTargetReadback easedReadback;
    CHECK(Render(*host, easedFrame, easedReadback, reason));
    CHECK(easedReadback.bytes.size() == middleReadback.bytes.size());
    CHECK(easedReadback.bytes != middleReadback.bytes);

    b.interpolation = {};
    b.fov = 90;
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->Seek(15, reason));
    SceneFrame fovLinearFrame;
    CHECK(scene->Build(fovLinearFrame, reason));
    RenderTargetReadback fovLinearReadback;
    CHECK(Render(*host, fovLinearFrame, fovLinearReadback, reason));
    b.interpolation[5] = {0, 0, 127, 127};
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->Seek(15, reason));
    SceneFrame fovCurveFrame;
    CHECK(scene->Build(fovCurveFrame, reason));
    RenderTargetReadback fovCurveReadback;
    CHECK(Render(*host, fovCurveFrame, fovCurveReadback, reason));
    CHECK(fovCurveReadback.bytes.size() == fovLinearReadback.bytes.size());
    CHECK(fovCurveReadback.bytes != fovLinearReadback.bytes);

    b.interpolation = {};
    b.fov = 45;
    b.distance = -90;
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->Seek(15, reason));
    SceneFrame distanceLinearFrame;
    CHECK(scene->Build(distanceLinearFrame, reason));
    RenderTargetReadback distanceLinearReadback;
    CHECK(Render(*host, distanceLinearFrame, distanceLinearReadback, reason));
    b.interpolation[4] = {0, 0, 127, 127};
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->Seek(15, reason));
    SceneFrame distanceCurveFrame;
    CHECK(scene->Build(distanceCurveFrame, reason));
    RenderTargetReadback distanceCurveReadback;
    CHECK(Render(*host, distanceCurveFrame, distanceCurveReadback, reason));
    CHECK(distanceCurveReadback.bytes.size() == distanceLinearReadback.bytes.size());
    CHECK(distanceCurveReadback.bytes != distanceLinearReadback.bytes);

    b.interpolation = {};
    b.position = a.position;
    b.fov = 45;
    b.distance = -45;
    b.rotation = {0, 0.6f, 0};
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->Seek(15, reason));
    SceneFrame rotationLinearFrame;
    CHECK(scene->Build(rotationLinearFrame, reason));
    RenderTargetReadback rotationLinearReadback;
    CHECK(Render(*host, rotationLinearFrame, rotationLinearReadback, reason));
    b.interpolation[3] = {0, 0, 127, 127};
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->Seek(15, reason));
    SceneFrame rotationCurveFrame;
    CHECK(scene->Build(rotationCurveFrame, reason));
    RenderTargetReadback rotationCurveReadback;
    CHECK(Render(*host, rotationCurveFrame, rotationCurveReadback, reason));
    CHECK(rotationCurveReadback.bytes.size() == rotationLinearReadback.bytes.size());
    CHECK(rotationCurveReadback.bytes != rotationLinearReadback.bytes);

    b.interpolation = {};
    b.rotation = {0.4f, 0.6f, 0.2f};
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->Seek(15, reason));
    SceneFrame multiAxisLinearFrame;
    CHECK(scene->Build(multiAxisLinearFrame, reason));
    RenderTargetReadback multiAxisLinearReadback;
    CHECK(Render(*host, multiAxisLinearFrame, multiAxisLinearReadback, reason));
    b.interpolation[3] = {0, 0, 127, 127};
    CHECK(scene->SetCameraKey(30, b, reason));
    CHECK(scene->Seek(15, reason));
    SceneFrame multiAxisCurveFrame;
    CHECK(scene->Build(multiAxisCurveFrame, reason));
    RenderTargetReadback multiAxisCurveReadback;
    CHECK(Render(*host, multiAxisCurveFrame, multiAxisCurveReadback, reason));
    CHECK(multiAxisCurveReadback.bytes.size() == multiAxisLinearReadback.bytes.size());
    CHECK(multiAxisCurveReadback.bytes != multiAxisLinearReadback.bytes);

    CHECK(scene->RemoveCameraKey(30, reason));
    CHECK(!scene->RemoveCameraKey(30, reason));
    CHECK(reason == "camera_key_not_found");
    CHECK(scene->FrameCount() == 1);
    CHECK(!scene->Seek(30, reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");

    // A fixed camera must clear prior keyframes and reproduce the same pose.
    CHECK(scene->SetCamera(a, reason));
    CHECK(scene->Seek(0, reason));
    SceneFrame fixed;
    CHECK(scene->Build(fixed, reason));
    RenderTargetReadback fixedReadback;
    CHECK(Render(*host, fixed, fixedReadback, reason));
    CHECK(scene->FrameCount() == 0);
    CHECK(!scene->HasFrameRange());
    CHECK(scene->Seek(30, reason));
    CHECK(scene->SetCameraKey(0, a, reason));
    CHECK(!scene->HasFixedCamera());
    CHECK(scene->HasCameraKeys());
    CHECK(scene->ClearCameraKeys());
    CHECK(scene->HasFixedCamera());
    CHECK(!scene->HasCameraKeys());
    CHECK(!scene->ClearCameraKeys());
    CHECK(scene->Seek(0, reason));
    SceneFrame restoredFrame;
    CHECK(scene->Build(restoredFrame, reason));
    RenderTargetReadback restoredReadback;
    CHECK(Render(*host, restoredFrame, restoredReadback, reason));
    CHECK(restoredReadback.bytes == fixedReadback.bytes);
    for (std::uint32_t frame = 0; frame <= 30; ++frame) {
        CHECK(scene->Seek(frame, reason));
        SceneFrame restoreLater;
        CHECK(scene->Build(restoreLater, reason));
        RenderTargetReadback restoreLaterReadback;
        CHECK(Render(*host, restoreLater, restoreLaterReadback, reason));
        CHECK(restoreLaterReadback.bytes == fixedReadback.bytes);
    }
    std::printf("graphics_api_camera_keys passed (0/15/30 differ, fixed camera clears keys, "
                "bytes=%zu)\n",
                aReadback.bytes.size());
    return 0;
}
