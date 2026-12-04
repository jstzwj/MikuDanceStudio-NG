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
    std::printf("graphics_api_pmm_command_ab: line %d: %s\n", line, what);
    return line;
}
#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)
bool RenderOld(GraphicsHost& host, const SceneFrame& frame, RenderTargetReadback& readback,
               std::string& reason) {
    GraphicsFence fence;
    return host.SubmitFrame(frame, &fence, reason) && fence.Wait(10000) &&
           host.ReadTarget(frame, readback, reason);
}
} // namespace

int main() {
    const char* pmm = std::getenv("MDS_TEST_PMM");
    const char* model = std::getenv("MDS_TEST_MODEL");
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    if (!pmm || !model || !assets || !std::filesystem::exists(pmm) ||
        !std::filesystem::exists(model) || !std::filesystem::exists(assets)) {
        std::printf("graphics_api_pmm_command_ab skipped: inputs not found\n");
        return 77;
    }
    GraphicsSceneDesc description;
    description.scenePath = pmm;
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
        std::printf("graphics_api_pmm_command_ab skipped: %s\n", reason.c_str());
        return 77;
    }
    const auto frameCount = scene->FrameCount();
    const std::uint32_t lastFrame = frameCount > 0 ? frameCount - 1 : 30;
    for (std::uint32_t frame = 0; frame <= lastFrame; ++frame) {
        CHECK(scene->Seek(frame, reason));
        SceneFrame oldFrame;
        CHECK(scene->Build(oldFrame, reason));
        RenderTargetReadback oldReadback;
        CHECK(RenderOld(*host, oldFrame, oldReadback, reason));

        CommandBuffer commands;
        RenderTextureHandle newTarget;
        CHECK(scene->BuildCommandBuffer(commands, newTarget, reason));
        GraphicsFence fence;
        CHECK(host->SubmitCommandBuffer(commands, &fence, reason));
        CHECK(fence.Wait(10000));
        RenderTargetReadback newReadback;
        CHECK(host->ReadTarget(newTarget, newReadback, reason));
        CHECK(oldReadback.bytes.size() == newReadback.bytes.size());
        CHECK(!oldReadback.bytes.empty());
        CHECK(oldReadback.bytes == newReadback.bytes);
    }
    std::printf("graphics_api_pmm_command_ab passed (frames 0..%u)\n", lastFrame);
    return 0;
}
