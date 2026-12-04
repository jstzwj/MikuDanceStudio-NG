#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_pmm_accessory: line %d: %s\n", line, what);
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
} // namespace

int main() {
    const char* pmm = std::getenv("MDS_TEST_PMM_ACCESSORY");
    const char* model = std::getenv("MDS_TEST_MODEL");
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    if (!pmm || !model || !assets || !std::filesystem::exists(pmm) ||
        !std::filesystem::exists(model) || !std::filesystem::exists(assets)) {
        std::printf("graphics_api_pmm_accessory skipped: inputs not found\n");
        return 77;
    }
    GraphicsSceneDesc description;
    description.scenePath = pmm;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_api_pmm_accessory load: %s\n", reason.c_str());
        return 77;
    }

    const auto accessoryPath = std::filesystem::path(assets) / "bound.x";
    if (std::filesystem::exists(accessoryPath)) {
        std::filesystem::remove(accessoryPath);
        GraphicsSceneDesc missing = description;
        std::string missingReason;
        CHECK(!GraphicsScene::Load(missing, missingReason));
        CHECK(missingReason == "accessory_source_missing");

        std::ofstream invalidAccessory(accessoryPath, std::ios::binary);
        invalidAccessory << "not an accessory";
        invalidAccessory.close();
        GraphicsSceneDesc invalid = description;
        std::string invalidReason;
        CHECK(!GraphicsScene::Load(invalid, invalidReason));
        CHECK(!invalidReason.empty());
        CHECK(invalidReason != "accessory_source_missing");
    }
    CHECK(scene->Seek(0, reason));
    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_pmm_accessory skipped: %s\n", reason.c_str());
        return 77;
    }
    SceneFrame frame;
    if (!scene->Build(frame, reason)) {
        std::printf("graphics_api_pmm_accessory build: %s\n", reason.c_str());
        return Fail(__LINE__, "build");
    }
    RenderTargetReadback readback;
    CHECK(Render(*host, frame, readback, reason));
    CHECK(!readback.bytes.empty());
    CHECK(scene->FrameCount() > 10);
    CHECK(scene->Seek(10, reason));
    SceneFrame later;
    CHECK(scene->Build(later, reason));
    RenderTargetReadback laterReadback;
    CHECK(Render(*host, later, laterReadback, reason));
    CHECK(readback.bytes.size() == laterReadback.bytes.size());
    CHECK(readback.bytes != laterReadback.bytes);
    std::printf("graphics_api_pmm_accessory passed (frame0 != frame10, bytes=%zu)\n",
                readback.bytes.size());
    return 0;
}
