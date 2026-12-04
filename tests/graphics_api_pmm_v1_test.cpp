#include "mikudancestudio/graphics_scene.hpp"
#include "graphics_scene_internal.hpp"
#include "mikudancestudio/scene_runtime.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_pmm_v1: line %d: %s\n", line, what);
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
std::optional<std::array<float, 3>> ParentBonePosition(const runtime::SceneRuntime& runtime,
                                                       int slot, int bone) {
    const auto* snapshot = runtime.Snapshot(std::uint8_t(slot));
    if (!snapshot && slot != 1)
        snapshot = runtime.Snapshot(1);
    if (!snapshot || bone < 0 || std::size_t(bone) >= snapshot->bones.size())
        return std::nullopt;
    return snapshot->bones[std::size_t(bone)].worldPosition;
}

} // namespace

int main() {
    const char* pmm = std::getenv("MDS_TEST_PMM_V1");
    const char* model = std::getenv("MDS_TEST_MODEL");
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    if (!pmm || !model || !assets || !std::filesystem::exists(pmm) ||
        !std::filesystem::exists(model) || !std::filesystem::exists(assets)) {
        std::printf("graphics_api_pmm_v1 skipped: inputs not found\n");
        return 77;
    }
    GraphicsSceneDesc description;
    description.scenePath = pmm;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_api_pmm_v1 load: %s\n", reason.c_str());
        return 77;
    }
    CHECK(scene->Seek(0, reason));
    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_pmm_v1 skipped: %s\n", reason.c_str());
        return 77;
    }
    SceneFrame frame;
    if (!scene->Build(frame, reason)) {
        std::printf("graphics_api_pmm_v1 build: %s\n", reason.c_str());
        return Fail(__LINE__, "build");
    }
    RenderTargetReadback readback;
    CHECK(Render(*host, frame, readback, reason));
    CHECK(!readback.bytes.empty());
    const auto* runtime = detail::GraphicsSceneRuntime(*scene);
    CHECK(runtime != nullptr);
    const auto camera = runtime->Session()->Pose().camera;
    CHECK(camera.parentModel >= 0);
    const auto& cameraKeys = runtime->Session()->Document().cameraKeys;
    CHECK(!cameraKeys.dense.empty());
    CHECK(camera.parentModel == cameraKeys.dense.front().parentModel);
    CHECK(camera.parentBone == cameraKeys.dense.front().parentBone);
    GraphicsCamera current;
    CHECK(scene->CurrentCamera(current));
    for (int i = 0; i < 3; ++i) {
        CHECK(std::fabs(current.position[i] - camera.position[i]) < 1.0e-4f);
        CHECK(std::fabs(current.rotation[i] - camera.rotation[i]) < 1.0e-4f);
    }
    CHECK(std::fabs(current.distance - camera.distance) < 1.0e-4f);
    CHECK(std::fabs(current.fov - camera.fov) < 1.0e-4f);
    CHECK(current.perspective == camera.perspective);
    CHECK(current.parentModel == camera.parentModel);
    CHECK(current.parentBone == camera.parentBone);
    GraphicsCamera manual;
    manual.position = {0, 20, -40};
    CHECK(scene->SetCamera(manual, reason));
    scene->ClearCameraOverride();
    GraphicsCamera restored;
    CHECK(scene->CurrentCamera(restored));
    CHECK(std::fabs(restored.position[0] - camera.position[0]) < 1.0e-4f);
    CHECK(std::fabs(restored.position[1] - camera.position[1]) < 1.0e-4f);
    CHECK(restored.parentModel == camera.parentModel);
    CHECK(restored.parentBone == camera.parentBone);
    for (int i = 0; i < 3; ++i)
        CHECK(std::fabs(restored.rotation[i] - camera.rotation[i]) < 1.0e-4f);
    CHECK(std::fabs(restored.distance - camera.distance) < 1.0e-4f);
    CHECK(std::fabs(restored.fov - camera.fov) < 1.0e-4f);
    CHECK(restored.perspective == camera.perspective);
    for (const auto& sparse : cameraKeys.sparse) {
        CHECK(scene->Seek(sparse.value.frame, reason));
        const auto sparseCamera = runtime->Session()->Pose().camera;
        CHECK(sparseCamera.parentModel == sparse.value.parentModel);
        CHECK(sparseCamera.parentBone == sparse.value.parentBone);
    }
    CHECK(scene->Seek(0, reason));
    const auto parentBefore =
        ParentBonePosition(*runtime, camera.parentModel, camera.parentBone);
    CHECK(parentBefore.has_value());
    render::SceneRenderSettings settings;
    settings.width = 128;
    settings.height = 128;
    render::ModelFrameInputs inputsBefore;
    CHECK(render::SceneViewInputs(*runtime, settings, inputsBefore, reason));
    const auto worldBefore = inputsBefore.world;
    CHECK(scene->FrameCount() > 10);
    CHECK(!scene->Seek(scene->FrameCount(), reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");
    CHECK(scene->Seek(10, reason));
    SceneFrame later;
    CHECK(scene->Build(later, reason));
    RenderTargetReadback laterReadback;
    CHECK(Render(*host, later, laterReadback, reason));
    CHECK(readback.bytes.size() == laterReadback.bytes.size());
    CHECK(readback.bytes != laterReadback.bytes);
    const auto parentAfter =
        ParentBonePosition(*runtime, camera.parentModel, camera.parentBone);
    CHECK(parentAfter.has_value());
    CHECK(std::fabs((*parentAfter)[0] - (*parentBefore)[0]) +
              std::fabs((*parentAfter)[1] - (*parentBefore)[1]) +
              std::fabs((*parentAfter)[2] - (*parentBefore)[2]) >
          1.0e-5f);
    render::ModelFrameInputs inputsAfter;
    CHECK(render::SceneViewInputs(*runtime, settings, inputsAfter, reason));
    bool cameraWorldDiffers = false;
    for (std::size_t i = 0; i < worldBefore.size(); ++i)
        if (std::fabs(inputsAfter.world[i] - worldBefore[i]) > 1.0e-5f)
            cameraWorldDiffers = true;
    CHECK(cameraWorldDiffers);
    GraphicsSceneDesc enforcedDescription = description;
    enforcedDescription.enforcePlaybackRange = true;
    auto enforcedScene = GraphicsScene::Load(enforcedDescription, reason);
    CHECK(enforcedScene != nullptr);
    std::uint32_t enforcedStart = 0, enforcedEnd = 0;
    CHECK(enforcedScene->PlaybackRange(enforcedStart, enforcedEnd));
    CHECK(enforcedScene->Seek(enforcedStart, reason));
    CHECK(enforcedScene->Seek(enforcedEnd, reason));
    CHECK(!enforcedScene->Seek(enforcedEnd + 1, reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");
    const auto savedPath = std::filesystem::temp_directory_path() / "mds_v1_save.pmm";
    CHECK(scene->SaveScene(savedPath, reason));
    CHECK(std::filesystem::file_size(savedPath) > 0);
    std::filesystem::remove(savedPath);
    std::filesystem::remove(savedPath);
    std::printf("graphics_api_pmm_v1 passed (frame0 != frame10, bytes=%zu)\n",
                readback.bytes.size());
    return 0;
}
