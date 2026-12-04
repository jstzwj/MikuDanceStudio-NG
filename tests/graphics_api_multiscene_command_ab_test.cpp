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
    std::printf("graphics_api_multiscene_command_ab: line %d: %s\n", line, what);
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
} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (!assets || model.empty() || !std::filesystem::exists(model) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_multiscene_command_ab skipped: inputs not found\n");
        return 77;
    }
    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 96;
    description.height = 96;
    std::string reason;
    auto first = GraphicsScene::Load(description, reason);
    auto second = GraphicsScene::Load(description, reason);
    if (!first || !second)
        return Fail(__LINE__, "scene load");
    GraphicsCamera cameraA;
    cameraA.position = {0, 10, -30};
    GraphicsCamera cameraB = cameraA;
    cameraB.position = {-10, 10, -30};
    CHECK(first->SetCameraKey(0, cameraA, reason));
    CHECK(second->SetCameraKey(0, cameraB, reason));
    CHECK(first->SetCameraKey(30, cameraA, reason));
    CHECK(second->SetCameraKey(30, cameraB, reason));
    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_multiscene_command_ab skipped: %s\n", reason.c_str());
        return 77;
    }
    for (auto* scene : {first.get(), second.get()}) {
        for (std::uint32_t frame = 0; frame <= 30; frame += 10) {
            CHECK(scene->Seek(frame, reason));
            SceneFrame oldFrame;
            CHECK(scene->Build(oldFrame, reason));
            RenderTargetReadback oldReadback;
            CHECK(RenderOld(*host, oldFrame, oldReadback, reason));

            CommandBuffer commands;
            RenderTextureHandle target;
            CHECK(scene->BuildCommandBuffer(commands, target, reason));
            GraphicsFence fence;
            CHECK(host->SubmitCommandBuffer(commands, &fence, reason));
            CHECK(fence.Wait(10000));
            RenderTargetReadback newReadback;
            CHECK(host->ReadTarget(target, newReadback, reason));
            CHECK(oldReadback.bytes == newReadback.bytes);
        }
    }
    std::printf("graphics_api_multiscene_command_ab passed\n");
    return 0;
}
