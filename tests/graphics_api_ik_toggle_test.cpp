#include "mikudancestudio/graphics_scene.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_ik_toggle: line %d: %s\n", line, what);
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
           host.ReadTarget(frame.FinalTarget(), readback, reason);
}

} // namespace

int main() {
    const char* model = std::getenv("MDS_TEST_MODEL");
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    if (!model || !assets || !std::filesystem::exists(model) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_ik_toggle skipped: inputs not found\n");
        return 77;
    }

    const auto vmdPath = std::filesystem::temp_directory_path() / "mds_ik_toggle.vmd";
    format::VmdDocument motion;
    motion.hasCameraSection = false;
    format::VmdIkKey frame0;
    frame0.frame = 0;
    frame0.visible = 1;
    format::VmdIkEntry disabled;
    std::memcpy(disabled.name.data(), "I", 2);
    disabled.enabled = 0;
    frame0.entries = {disabled};
    format::VmdIkKey frame10 = frame0;
    frame10.frame = 10;
    frame10.entries[0].enabled = 1;
    motion.ik = {frame0, frame10};
    std::FILE* file = std::fopen(vmdPath.string().c_str(), "wb");
    CHECK(file != nullptr);
    CHECK(format::WriteVmd(file, motion));
    std::fclose(file);

    GraphicsSceneDesc description;
    description.modelPath = model;
    if (const char* pmm = std::getenv("MDS_TEST_PMM_IK"))
        description.scenePath = pmm;
    description.modelMotionPath = vmdPath;
    description.assetsDirectory = assets;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    std::filesystem::remove(vmdPath);
    if (!scene) {
        std::printf("graphics_api_ik_toggle load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }
    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_ik_toggle skipped: %s\n", reason.c_str());
        return 77;
    }

    CHECK(scene->Seek(0, reason));
    SceneFrame first;
    CHECK(scene->Build(first, reason));
    RenderTargetReadback a;
    CHECK(Render(*host, first, a, reason));
    CHECK(scene->Seek(10, reason));
    SceneFrame second;
    CHECK(scene->Build(second, reason));
    RenderTargetReadback b;
    CHECK(Render(*host, second, b, reason));
    CHECK(a.bytes.size() == b.bytes.size());
    CHECK(a.bytes != b.bytes);
    std::printf("graphics_api_ik_toggle passed (ik=I off/on, bytes=%zu)\n", a.bytes.size());
    return 0;
}
