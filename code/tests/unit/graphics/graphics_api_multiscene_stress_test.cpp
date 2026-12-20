#include "mikudancestudio/graphics_scene.hpp"
#include "graphics_runtime.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_multiscene_stress: line %d: %s\n", line, what);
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
        std::printf("graphics_api_multiscene_stress skipped: inputs not found\n");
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
    if (!host) {
        std::printf("graphics_api_multiscene_stress skipped: %s\n", reason.c_str());
        return 77;
    }
    GraphicsCamera cameraA;
    cameraA.position = {0, 10, -30};
    GraphicsCamera cameraB = cameraA;
    cameraB.position = {-10, 10, -30};
    CHECK(first->SetCameraKey(0, cameraA, reason));
    CHECK(second->SetCameraKey(0, cameraB, reason));
    CHECK(first->SetCameraKey(110, cameraA, reason));
    CHECK(second->SetCameraKey(110, cameraB, reason));

    for (std::uint32_t i = 0; i < 12; ++i) {
        RenderTargetReadback firstReadback;
        RenderTargetReadback secondReadback;
        for (auto* scene : {first.get(), second.get()}) {
            CHECK(scene->Seek(i * 10, reason));
            SceneFrame frame;
            CHECK(scene->Build(frame, reason));
            auto& readback = scene == first.get() ? firstReadback : secondReadback;
            CHECK(Render(*host, frame, readback, reason));
            CHECK(!readback.bytes.empty());
        }
        CHECK(firstReadback.bytes.size() == secondReadback.bytes.size());
        CHECK(firstReadback.bytes != secondReadback.bytes);
    }
    CHECK(host->LiveFrameCount() == 0);
    CHECK(host->PendingFrameCount() == 0);
    const auto* runtime = detail::ActiveRuntime();
    CHECK(runtime != nullptr);
    CHECK(runtime->sceneFrames.empty());
    const auto memory = host->MemoryStats();
    CHECK(memory.peakAllocatedBytes > 0);
    std::printf("graphics_api_multiscene_stress passed (2 scenes x 12 frames, peak=%llu KiB)\n",
                (unsigned long long)(memory.peakAllocatedBytes / 1024));
    return 0;
}
