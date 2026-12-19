#include "mikudancestudio/graphics_scene.hpp"
#include "graphics_scene_internal.hpp"
#include "mikudancestudio/scene_runtime.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_physics: line %d: %s\n", line, what);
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
           host.ReadTarget(frame.FinalTarget(), readback, reason);
}

std::vector<std::array<float, 3>> BonePositions(const runtime::SceneRuntime& runtime) {
    std::vector<std::array<float, 3>> positions;
    const auto* snapshot = runtime.Snapshot(1);
    if (!snapshot)
        snapshot = runtime.Snapshot(0);
    if (snapshot)
        for (const auto& bone : snapshot->bones)
            positions.push_back(bone.worldPosition);
    return positions;
}

} // namespace

int main() {
    const char* pmm = std::getenv("MDS_TEST_PMM_PHYSICS");
    const char* model = std::getenv("MDS_TEST_MODEL");
    const char* model2 = std::getenv("MDS_TEST_MODEL2");
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    if (!pmm || !model || !model2 || !assets || !std::filesystem::exists(pmm) ||
        !std::filesystem::exists(model) || !std::filesystem::exists(model2) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_physics skipped: inputs not found\n");
        return 77;
    }

    GraphicsSceneDesc description;
    description.scenePath = pmm;
    description.modelPath = model;
    description.modelSlots = {{1, model}, {2, model2}};
    description.assetsDirectory = assets;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_api_physics load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }
    CHECK(scene->SetPhysicsMode(0, reason));
    CHECK(scene->SetPhysicsFloor(false, reason));
    CHECK(scene->SetPhysicsFloor(true, reason));
    CHECK(scene->Seek(0, reason));

    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_physics skipped: %s\n", reason.c_str());
        return 77;
    }
    SceneFrame first;
    CHECK(scene->Build(first, reason));
    RenderTargetReadback readback;
    CHECK(Render(*host, first, readback, reason));
    CHECK(!readback.bytes.empty());

    CHECK(scene->SetPhysicsMode(1, reason));
    CHECK(scene->Seek(10, reason));
    SceneFrame second;
    CHECK(scene->Build(second, reason));
    RenderTargetReadback secondReadback;
    CHECK(Render(*host, second, secondReadback, reason));
    CHECK(secondReadback.bytes.size() == readback.bytes.size());
    const auto* runtime = detail::GraphicsSceneRuntime(*scene);
    CHECK(runtime != nullptr);
    const auto physicsOnBones = BonePositions(*runtime);
    CHECK(!physicsOnBones.empty());

    CHECK(scene->SetPhysicsMode(0, reason));
    CHECK(scene->Seek(10, reason));
    SceneFrame noPhysics;
    CHECK(scene->Build(noPhysics, reason));
    RenderTargetReadback noPhysicsReadback;
    CHECK(Render(*host, noPhysics, noPhysicsReadback, reason));
    CHECK(noPhysicsReadback.bytes.size() == secondReadback.bytes.size());
    CHECK(secondReadback.bytes != noPhysicsReadback.bytes);
    const auto physicsOffBones = BonePositions(*runtime);
    CHECK(physicsOffBones.size() == physicsOnBones.size());
    bool trajectoryDiffers = false;
    for (std::size_t i = 0; i < physicsOnBones.size(); ++i)
        for (int k = 0; k < 3; ++k)
            if (std::fabs(physicsOnBones[i][k] - physicsOffBones[i][k]) > 1.0e-5f)
                trajectoryDiffers = true;
    CHECK(trajectoryDiffers);
    std::printf("graphics_api_physics passed (frame10 physics on != off, bytes=%zu)\n",
                readback.bytes.size());
    return 0;
}
