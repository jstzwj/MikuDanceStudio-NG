#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_scene_order: line %d: %s\n", line, what);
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
        std::printf("graphics_api_scene_order skipped: inputs not found\n");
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
    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host)
        return 77;
    CHECK(first->Seek(0, reason));
    SceneFrame firstFrame;
    CHECK(first->Build(firstFrame, reason));
    RenderTargetReadback a1;
    CHECK(Render(*host, firstFrame, a1, reason));
    CHECK(second->Seek(0, reason));
    SceneFrame secondFrame;
    CHECK(second->Build(secondFrame, reason));
    RenderTargetReadback b;
    CHECK(Render(*host, secondFrame, b, reason));
    SceneFrame firstAgain;
    CHECK(first->Build(firstAgain, reason));
    RenderTargetReadback a2;
    CHECK(Render(*host, firstAgain, a2, reason));
    CHECK(a1.bytes.size() == a2.bytes.size());
    CHECK(a1.bytes == a2.bytes);
    std::printf("graphics_api_scene_order passed (bytes=%zu)\n", a1.bytes.size());
    return 0;
}
