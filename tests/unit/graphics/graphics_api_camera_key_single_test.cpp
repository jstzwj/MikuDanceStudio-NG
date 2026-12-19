#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_camera_key_single: line %d: %s\n", line, what);
    return line;
}
#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)
bool Render(GraphicsHost& host, const SceneFrame& frame, RenderTargetReadback& readback,
            std::string& reason) {
    GraphicsFence fence;
    return host.SubmitFrame(frame, &fence, reason) && fence.Wait(10000) &&
           host.ReadTarget(frame, readback, reason);
}
std::filesystem::path HomePath(const char* relative) {
    if (const char* home = std::getenv("HOME"))
        return std::filesystem::path(home) / relative;
    return {};
}
} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (!assets || model.empty() || !std::filesystem::exists(model) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_camera_key_single skipped: inputs not found\n");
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
    CHECK(scene->AdvanceFrameLimit() == GraphicsScene::kDefaultAdvanceFrameLimit);
    GraphicsCamera camera;
    camera.position = {0, 10, -30};
    CHECK(scene->SetCameraKey(10, camera, reason));
    CHECK(scene->FrameCount() == 11);
    CHECK(!scene->Seek(11, reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");

    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_camera_key_single skipped: %s\n", reason.c_str());
        return 77;
    }
    CHECK(scene->Seek(0, reason));
    GraphicsCamera current;
    CHECK(scene->CurrentCamera(current));
    for (int i = 0; i < 3; ++i) {
        CHECK(std::fabs(current.position[i] - camera.position[i]) < 1.0e-5f);
        CHECK(std::fabs(current.rotation[i] - camera.rotation[i]) < 1.0e-5f);
    }
    CHECK(std::fabs(current.distance - camera.distance) < 1.0e-5f);
    CHECK(std::fabs(current.fov - camera.fov) < 1.0e-5f);
    SceneFrame before;
    CHECK(scene->Build(before, reason));
    RenderTargetReadback beforeReadback;
    CHECK(Render(*host, before, beforeReadback, reason));
    CHECK(scene->Seek(10, reason));
    CHECK(!scene->Advance(reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");
    scene->SetPlaybackLoop(true);
    CHECK(scene->Advance(reason));
    CHECK(scene->CurrentFrame() == 0);
    scene->SetPlaybackLoop(false);
    CHECK(scene->CurrentCamera(current));
    SceneFrame wrapped;
    CHECK(scene->Build(wrapped, reason));
    RenderTargetReadback wrappedReadback;
    CHECK(Render(*host, wrapped, wrappedReadback, reason));
    CHECK(!wrappedReadback.bytes.empty());
    CHECK(!scene->SaveScene("/tmp/mds_standalone.pmm", reason));
    CHECK(reason == "graphics_scene_pmm_required");
    CHECK(scene->SetPlaybackRange(2, 5, reason));
    CHECK(scene->CurrentFrame() == 2);
    CHECK(!scene->AdvanceTime(0.5 / 60.0, reason));
    CHECK(reason == "playback_time_too_short");
    CHECK(scene->Seek(2, reason));
    CHECK(scene->Advance(reason));
    CHECK(scene->CurrentFrame() == 3);
    scene->ClearPlaybackRange();
    std::uint32_t clearedStart = 0, clearedEnd = 0;
    CHECK(!scene->PlaybackRange(clearedStart, clearedEnd));
    CHECK(scene->Seek(0, reason));
    CHECK(scene->CurrentFrame() == 0);
    scene->SetPlaybackLoop(true);
    for (int i = 0; i < 20; ++i) {
        CHECK(scene->Advance(reason));
        CHECK(scene->CurrentFrame() <= 10);
        SceneFrame looped;
        CHECK(scene->Build(looped, reason));
    }
    scene->SetPlaybackLoop(false);
    CHECK(std::fabs(current.position[0] - camera.position[0]) < 1.0e-5f);
    SceneFrame atKey;
    CHECK(scene->Build(atKey, reason));
    RenderTargetReadback atKeyReadback;
    CHECK(Render(*host, atKey, atKeyReadback, reason));
    CHECK(beforeReadback.bytes.size() == atKeyReadback.bytes.size());
    CHECK(!beforeReadback.bytes.empty() && !atKeyReadback.bytes.empty());
    std::printf("graphics_api_camera_key_single passed (bounds, bytes=%zu)\n",
                beforeReadback.bytes.size());
    return 0;
}
