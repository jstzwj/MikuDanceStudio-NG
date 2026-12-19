#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_scene_lifetime: line %d: %s\n", line, what);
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

} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (const char* configured = std::getenv("MDS_TEST_MODEL"))
        model = configured;
    if (model.empty() || !std::filesystem::exists(model) || !assets ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_scene_lifetime skipped: model/assets not found\n");
        return 77;
    }

    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 96;
    description.height = 96;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_api_scene_lifetime load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }
    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_scene_lifetime skipped: %s\n", reason.c_str());
        return 77;
    }

    SceneFrame frame;
    CHECK(scene->Build(frame, reason));
    GraphicsFence fence;
    CHECK(host->SubmitFrame(frame, &fence, reason));
    CHECK(fence.Wait(10000));
    RenderTargetReadback readback;
    CHECK(host->ReadTarget(frame.FinalTarget(), readback, reason));

    const auto target = frame.FinalTarget();
    const auto sceneId = scene->SceneId();
    scene.reset();
    RenderTargetReadback afterUnload;
    CHECK(!host->ReadTarget(target, afterUnload, reason));
    CHECK(reason == "read_target_failed");
    CHECK(!host->UnloadScene(sceneId, reason));
    CHECK(reason == "scene_not_loaded");
    std::printf("graphics_api_scene_lifetime passed (auto-unloaded scene %llu)\n",
                (unsigned long long)sceneId);
    return 0;
}
