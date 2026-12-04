#include "mikudancestudio/graphics_scene.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_pmm_multi: line %d: %s\n", line, what);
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

bool WriteMotion(const std::filesystem::path& path, float x) {
    format::VmdDocument motion;
    motion.hasCameraSection = false;
    format::VmdBoneKey first, second;
    std::memcpy(first.name.data(), "B", 2);
    second.name = first.name;
    first.rotation[3] = second.rotation[3] = 1;
    second.frame = 10;
    second.position[0] = x;
    motion.bones = {first, second};
    std::FILE* file = std::fopen(path.string().c_str(), "wb");
    if (!file)
        return false;
    const bool wrote = format::WriteVmd(file, motion);
    std::fclose(file);
    return wrote;
}

} // namespace

int main() {
    const char* pmm = std::getenv("MDS_TEST_PMM");
    const char* singlePmm = std::getenv("MDS_TEST_PMM_SINGLE");
    const char* model = std::getenv("MDS_TEST_MODEL");
    const char* model2 = std::getenv("MDS_TEST_MODEL2");
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    if (!pmm || !singlePmm || !model || !model2 || !assets ||
        !std::filesystem::exists(pmm) || !std::filesystem::exists(singlePmm) ||
        !std::filesystem::exists(model) || !std::filesystem::exists(model2) ||
        !std::filesystem::exists(assets)) {
        std::printf("graphics_api_pmm_multi skipped: inputs not found\n");
        return 77;
    }

    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_pmm_multi skipped: %s\n", reason.c_str());
        return 77;
    }

    GraphicsSceneDesc singleDescription;
    singleDescription.scenePath = singlePmm;
    singleDescription.modelPath = model;
    singleDescription.assetsDirectory = assets;
    singleDescription.width = 128;
    singleDescription.height = 128;
    auto singleScene = GraphicsScene::Load(singleDescription, reason);
    if (!singleScene) {
        std::printf("graphics_api_pmm_multi single load: %s\n", reason.c_str());
        return Fail(__LINE__, "single scene load");
    }
    SceneFrame singleFrame;
    CHECK(singleScene->Seek(0, reason));
    CHECK(singleScene->Build(singleFrame, reason));
    RenderTargetReadback singleReadback;
    CHECK(Render(*host, singleFrame, singleReadback, reason));

    GraphicsSceneDesc description;
    description.scenePath = pmm;
    description.modelPath = model;
    description.modelSlots = {{1, model}, {2, model2}};
    description.assetsDirectory = assets;
    description.width = 128;
    description.height = 128;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_api_pmm_multi load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }
    CHECK(scene->Seek(0, reason));

    SceneFrame frame;
    CHECK(scene->Build(frame, reason));
    RenderTargetReadback readback;
    CHECK(Render(*host, frame, readback, reason));
    CHECK(!readback.bytes.empty());
    CHECK(readback.bytes.size() == singleReadback.bytes.size());
    CHECK(readback.bytes != singleReadback.bytes);

    CHECK(scene->Seek(10, reason));
    SceneFrame multiFrame10;
    CHECK(scene->Build(multiFrame10, reason));
    RenderTargetReadback multiReadback10;
    CHECK(Render(*host, multiFrame10, multiReadback10, reason));

    const auto vmd1 = std::filesystem::temp_directory_path() / "mds_multi_slot1.vmd";
    const auto vmd2 = std::filesystem::temp_directory_path() / "mds_multi_slot2.vmd";
    CHECK(WriteMotion(vmd1, 3));
    CHECK(WriteMotion(vmd2, -3));
    GraphicsSceneDesc actionDescription = description;
    actionDescription.modelMotions = {{1, vmd1}, {2, vmd2}};
    auto actionScene = GraphicsScene::Load(actionDescription, reason);
    std::filesystem::remove(vmd1);
    std::filesystem::remove(vmd2);
    if (!actionScene) {
        std::printf("graphics_api_pmm_multi action load: %s\n", reason.c_str());
        return Fail(__LINE__, "action scene load");
    }
    CHECK(actionScene->FrameCount() > 10);
    CHECK(actionScene->Seek(0, reason));
    SceneFrame actionFirst;
    CHECK(actionScene->Build(actionFirst, reason));
    RenderTargetReadback actionA;
    CHECK(Render(*host, actionFirst, actionA, reason));
    CHECK(actionScene->Seek(10, reason));
    SceneFrame actionSecond;
    CHECK(actionScene->Build(actionSecond, reason));
    RenderTargetReadback actionB;
    CHECK(Render(*host, actionSecond, actionB, reason));
    CHECK(actionA.bytes.size() == actionB.bytes.size());
    CHECK(actionA.bytes != actionB.bytes);
    CHECK(actionB.bytes != multiReadback10.bytes);

    std::printf("graphics_api_pmm_multi passed (slots=2, two-model frame differs, "
                "two-slot actions differ, bytes=%zu)\n",
                readback.bytes.size());
    return 0;
}
