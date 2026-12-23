#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <array>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_inflight: line %d: %s\n", line, what);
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
        std::printf("graphics_api_inflight skipped: inputs not found\n");
        return 77;
    }
    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 96;
    description.height = 96;
    if (const char* camera = std::getenv("MDS_TEST_CAMERA")) {
        if (std::filesystem::exists(camera))
            description.cameraMotionPath = camera;
    }
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene)
        return Fail(__LINE__, "scene load");
    std::array<SceneFrame, 4> frames;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        CHECK(scene->Seek(static_cast<std::uint32_t>(i * 20), reason));
        CHECK(scene->Build(frames[i], reason));
    }

    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_inflight skipped: %s\n", reason.c_str());
        return 77;
    }
    const auto statsBefore = Graphics::Stats();
    std::array<GraphicsFence, 4> fences;
    for (std::size_t i = 0; i < frames.size(); ++i)
        CHECK(host->SubmitFrame(frames[i], &fences[i], reason));
    const auto statsAfter = Graphics::Stats();
    CHECK(statsAfter.executions >= statsBefore.executions + frames.size());
    CHECK(statsAfter.compiledPasses >= statsBefore.compiledPasses + frames.size());
    CHECK(host->LiveFrameCount() == frames.size());
    CHECK(host->PendingFrameCount() == frames.size());
    for (auto& fence : fences)
        CHECK(fence.Wait(10000));

    std::array<RenderTargetReadback, 4> readbacks;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        CHECK(host->ReadTarget(frames[i], readbacks[i], reason));
        CHECK(!readbacks[i].bytes.empty());
    }
    if (!description.cameraMotionPath.empty()) {
        for (std::size_t i = 1; i < readbacks.size(); ++i) {
            CHECK(readbacks[i - 1].bytes.size() == readbacks[i].bytes.size());
            CHECK(readbacks[i - 1].bytes != readbacks[i].bytes);
        }
    }
    for (std::size_t i = 1; i < frames.size(); ++i)
        CHECK(host->ReleaseFrame(frames[i], reason));
    CHECK(host->LiveFrameCount() == 1);
    RenderTargetReadback releasedReadback;
    CHECK(!host->ReadTarget(frames[1], releasedReadback, reason));
    CHECK(reason == "read_target_failed");
    CHECK(host->UnloadScene(scene->SceneId(), reason));
    CHECK(host->LiveFrameCount() == 0);
    RenderTargetReadback afterUnload;
    CHECK(!host->ReadTarget(frames.front(), afterUnload, reason));
    CHECK(reason == "read_target_failed");

    std::printf("graphics_api_inflight passed (same scene 4 frames%s, unloaded)\n",
                description.cameraMotionPath.empty() ? "" : ", camera differs");
    return 0;
}
