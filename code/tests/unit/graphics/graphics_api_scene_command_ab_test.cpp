#include "mikudancestudio/graphics/command_buffer.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_scene_command_ab: line %d: %s\n", line, what);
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
bool RenderOld(GraphicsHost& host, const SceneFrame& frame, RenderTargetReadback& readback,
               std::string& reason) {
    GraphicsFence fence;
    return host.SubmitFrame(frame, &fence, reason) && fence.Wait(10000) &&
           host.ReadTarget(frame, readback, reason);
}
bool RenderNew(GraphicsHost& host, CommandBuffer& commands, RenderTextureHandle target,
               RenderTargetReadback& readback, std::string& reason) {
    GraphicsFence fence;
    if (!host.SubmitCommandBuffer(commands, &fence, reason)) {
        std::printf("graphics_api_scene_command_ab submit: %s\n", reason.c_str());
        return false;
    }
    CHECK(fence.Wait(10000));
    return host.ReadTarget(target, readback, reason);
}
} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (!assets || model.empty() || !std::filesystem::exists(model) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_scene_command_ab skipped: inputs not found\n");
        return 77;
    }
    const char* camera = std::getenv("MDS_TEST_CAMERA");
    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 96;
    description.height = 96;
    if (camera && std::filesystem::exists(camera))
        description.cameraMotionPath = camera;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene)
        return Fail(__LINE__, "scene load");
    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_scene_command_ab skipped: %s\n", reason.c_str());
        return 77;
    }
    const bool hasCamera = camera && std::filesystem::exists(camera);
    const std::uint32_t lastFrame = hasCamera ? 60 : 10;
    const std::uint32_t step = hasCamera ? 60 : 1;
    std::size_t bytes = 0;
    for (std::uint32_t frame = 0; frame <= lastFrame; frame += step) {
        CHECK(scene->Seek(frame, reason));
        SceneFrame oldFrame;
        CHECK(scene->Build(oldFrame, reason));
        RenderTargetReadback oldReadback;
        CHECK(RenderOld(*host, oldFrame, oldReadback, reason));

        CommandBuffer commands;
        RenderTextureHandle newTarget;
        CHECK(scene->BuildCommandBuffer(commands, newTarget, reason));
        CHECK(newTarget.value != 0);
        const auto statsBefore = Graphics::Stats();
        RenderTargetReadback newReadback;
        CHECK(RenderNew(*host, commands, newTarget, newReadback, reason));
        const auto statsAfter = Graphics::Stats();
        CHECK(statsAfter.compiledPasses > statsBefore.compiledPasses);

        CHECK(oldReadback.width == newReadback.width);
        CHECK(oldReadback.height == newReadback.height);
        CHECK(!oldReadback.bytes.empty());
        CHECK(oldReadback.bytes == newReadback.bytes);
        bytes = oldReadback.bytes.size();
    }
    CHECK(scene->Seek(0, reason));
    CommandBuffer firstCommands, secondCommands;
    RenderTextureHandle firstTarget, secondTarget;
    CHECK(scene->BuildCommandBuffer(firstCommands, firstTarget, reason));
    CHECK(scene->Seek(10, reason));
    CHECK(scene->BuildCommandBuffer(secondCommands, secondTarget, reason));
    GraphicsFence firstFence, secondFence;
    CHECK(host->SubmitCommandBuffer(firstCommands, &firstFence, reason));
    CHECK(host->SubmitCommandBuffer(secondCommands, &secondFence, reason));
    CHECK(firstFence.Wait(10000));
    CHECK(secondFence.Wait(10000));
    RenderTargetReadback firstReadback, secondReadback;
    CHECK(host->ReadTarget(firstTarget, firstReadback, reason));
    CHECK(host->ReadTarget(secondTarget, secondReadback, reason));
    CHECK(!firstReadback.bytes.empty() && !secondReadback.bytes.empty());
    std::printf("graphics_api_scene_command_ab passed (bytes=%zu)\n", bytes);
    return 0;
}
