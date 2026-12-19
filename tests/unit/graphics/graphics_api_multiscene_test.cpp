#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_multiscene: line %d: %s\n", line, what);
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
           host.ReadTarget(frame.FinalTarget(), readback, reason);
}

} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (const char* configured = std::getenv("MDS_TEST_MODEL"))
        model = configured;
    if (model.empty() || !std::filesystem::exists(model) || !assets ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_multiscene skipped: model/assets not found\n");
        return 77;
    }

    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 96;
    description.height = 96;
    std::string reason;
    auto firstScene = GraphicsScene::Load(description, reason);
    auto secondScene = GraphicsScene::Load(description, reason);
    if (!firstScene || !secondScene) {
        std::printf("graphics_api_multiscene load: %s\n", reason.c_str());
        return 77;
    }
    CHECK(firstScene->SceneId() != secondScene->SceneId());

    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_multiscene skipped: %s\n", reason.c_str());
        return 77;
    }

    SceneFrame firstFrame;
    SceneFrame secondFrame;
    CHECK(firstScene->Seek(0, reason));
    CHECK(firstScene->Build(firstFrame, reason));
    CHECK(secondScene->Seek(30, reason));
    CHECK(secondScene->Build(secondFrame, reason));
    CHECK(firstFrame.SceneId() == firstScene->SceneId());
    CHECK(secondFrame.SceneId() == secondScene->SceneId());

    RenderTargetReadback firstReadback;
    RenderTargetReadback secondReadback;
    RenderTargetReadback repeatedReadback;
    CHECK(Render(*host, firstFrame, firstReadback, reason));
    CHECK(Render(*host, secondFrame, secondReadback, reason));
    GraphicsFence firstFence;
    GraphicsFence secondFence;
    CHECK(host->SubmitFrame(firstFrame, &firstFence, reason));
    CHECK(host->SubmitFrame(secondFrame, &secondFence, reason));
    CHECK(firstFence.Wait(10000));
    CHECK(secondFence.Wait(10000));
    RenderTargetReadback inflightFirst;
    RenderTargetReadback inflightSecond;
    CHECK(host->ReadTarget(firstFrame, inflightFirst, reason));
    CHECK(host->ReadTarget(secondFrame, inflightSecond, reason));
    CHECK(!inflightFirst.bytes.empty());
    CHECK(!inflightSecond.bytes.empty());

    RenderTargetReadback explicitFirst;
    CHECK(host->ReadTarget(firstFrame, explicitFirst, reason));
    CHECK(Render(*host, firstFrame, repeatedReadback, reason));
    RenderTargetReadback explicitSecond;
    CHECK(host->ReadTarget(secondFrame, explicitSecond, reason));
    CHECK(explicitFirst.bytes == firstReadback.bytes);
    CHECK(explicitSecond.bytes == secondReadback.bytes);
    CHECK(firstReadback.bytes.size() == secondReadback.bytes.size());
    CHECK(firstReadback.bytes.size() == repeatedReadback.bytes.size());
    CHECK(!firstReadback.bytes.empty());

    CHECK(host->UnloadScene(secondScene->SceneId(), reason));
    CHECK(!host->UnloadScene(secondScene->SceneId(), reason));
    CHECK(reason == "scene_not_loaded");
    CHECK(host->UnloadScene(firstScene->SceneId(), reason));
    RenderTargetReadback unloadedReadback;
    CHECK(!host->ReadTarget(firstFrame.FinalTarget(), unloadedReadback, reason));
    CHECK(reason == "read_target_failed");
    std::printf("graphics_api_multiscene passed (scenes=%llu/%llu, bytes=%zu)\n",
                (unsigned long long)firstScene->SceneId(),
                (unsigned long long)secondScene->SceneId(), firstReadback.bytes.size());
    return 0;
}
