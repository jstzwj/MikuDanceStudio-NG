#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_frame_lifetime: line %d: %s\n", line, what);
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
    if (!assets || model.empty() || !std::filesystem::exists(model) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_frame_lifetime skipped: inputs not found\n");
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
        std::printf("graphics_api_frame_lifetime skipped: %s\n", reason.c_str());
        return 77;
    }

    auto frame = std::make_unique<SceneFrame>();
    CHECK(scene->Seek(0, reason));
    CHECK(scene->Build(*frame, reason));
    const auto target = frame->FinalTarget();
    GraphicsFence fence;
    CHECK(host->SubmitFrame(*frame, &fence, reason));
    CHECK(fence.Wait(10000));
    RenderTargetReadback readback;
    CHECK(host->ReadTarget(*frame, readback, reason));
    frame.reset();

    RenderTargetReadback afterDestroy;
    CHECK(!host->ReadTarget(target, afterDestroy, reason));
    CHECK(reason == "read_target_failed");
    std::printf("graphics_api_frame_lifetime passed\n");
    return 0;
}
