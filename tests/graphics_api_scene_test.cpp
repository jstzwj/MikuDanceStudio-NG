#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_scene: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

std::filesystem::path ModelPath() {
    if (const char* configured = std::getenv("MDS_TEST_MODEL"))
        return configured;
    if (const char* home = std::getenv("HOME"))
        return std::filesystem::path(home) / "Public/mmd_resource/sour-miku/miku/miku.pmx";
    return {};
}

} // namespace

int main() {
    const auto model = ModelPath();
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    if (model.empty() || !std::filesystem::exists(model) || !assets ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_scene skipped: model or assets not found\n");
        return 77;
    }

    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_api_scene load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }

    SceneFrame frame;
    CHECK(scene->Build(frame, reason));
    CHECK(!frame.Empty());
    CHECK(frame.FinalTarget().value != 0);

    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_scene skipped: %s\n", reason.c_str());
        return 77;
    }
    GraphicsFence fence;
    CHECK(host->SubmitFrame(frame, &fence, reason));
    CHECK(fence.Wait(10000));
    RenderTargetReadback readback;
    CHECK(host->ReadTarget(frame.FinalTarget(), readback, reason));
    CHECK(readback.width == 128 && readback.height == 128 && !readback.bytes.empty());
    bool nonEmpty = false;
    for (std::size_t i = 3; i < readback.bytes.size(); i += 4)
        nonEmpty |= readback.bytes[i] != 0;
    CHECK(nonEmpty);
    std::printf("graphics_api_scene passed (bytes=%zu)\n", readback.bytes.size());
    return 0;
}
