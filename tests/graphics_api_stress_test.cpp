#include "mikudancestudio/graphics_scene.hpp"
#include "graphics_runtime.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_stress: line %d: %s\n", line, what);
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
std::optional<std::size_t> OpenFdCount() {
    std::error_code error;
    std::filesystem::directory_iterator iterator("/proc/self/fd", error);
    if (error)
        return std::nullopt;
    std::size_t count = 0;
    for (const auto& entry : iterator) {
        (void)entry;
        ++count;
    }
    return count;
}

std::optional<std::uint64_t> CurrentRssBytes() {
    std::ifstream statm("/proc/self/statm");
    std::uint64_t total = 0, resident = 0;
    if (!(statm >> total >> resident))
        return std::nullopt;
    return resident * 4096ull;
}

} // namespace

int main() {
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (!assets || model.empty() || !std::filesystem::exists(model) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_stress skipped: inputs not found\n");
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
    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_stress skipped: %s\n", reason.c_str());
        return 77;
    }

    const auto rssBefore = CurrentRssBytes();
    const auto fdBefore = OpenFdCount();
    constexpr std::uint32_t frames = 12;
    for (std::uint32_t i = 0; i < frames; ++i) {
        CHECK(scene->Seek(i * 10, reason));
        SceneFrame frame;
        CHECK(scene->Build(frame, reason));
        GraphicsFence fence;
        CHECK(host->SubmitFrame(frame, &fence, reason));
        CHECK(fence.Wait(10000));
        RenderTargetReadback readback;
        CHECK(host->ReadTarget(frame, readback, reason));
        CHECK(!readback.bytes.empty());
    }
    const auto* runtime = detail::ActiveRuntime();
    CHECK(runtime != nullptr);
    CHECK(runtime->sceneFrames.empty());
    CHECK(host->LiveFrameCount() == 0);
    CHECK(host->PendingFrameCount() == 0);
    if (fdBefore) {
        const auto fdAfter = OpenFdCount();
        CHECK(fdAfter.has_value());
        CHECK(*fdAfter <= *fdBefore + 8);
        std::printf("graphics_api_stress fds %zu -> %zu\n", *fdBefore, *fdAfter);
    }
    if (rssBefore) {
        const auto rssAfter = CurrentRssBytes();
        CHECK(rssAfter.has_value());
        CHECK(*rssAfter >= *rssBefore);
        CHECK(*rssAfter - *rssBefore < (128ull << 20));
        std::printf("graphics_api_stress rss +%llu KiB\n",
                    (unsigned long long)((*rssAfter - *rssBefore) / 1024));
    }
    const auto memory = host->MemoryStats();
    CHECK(memory.peakAllocatedBytes > 0);
    std::printf("graphics_api_stress gpu memory=%llu KiB peak=%llu KiB\n",
                (unsigned long long)(memory.allocatedBytes / 1024),
                (unsigned long long)(memory.peakAllocatedBytes / 1024));
    std::printf("graphics_api_stress passed (%u frames, no scene frame leaks)\n", frames);
    return 0;
}
