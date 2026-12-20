#include "mikudancestudio/graphics_scene.hpp"
#include "graphics_scene_internal.hpp"
#include "mikudancestudio/scene_runtime.hpp"
#include "mikudancestudio/vmd_format.hpp"
#include <cstdio>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_pmm: line %d: %s\n", line, what);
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

bool Render(GraphicsHost& host, const SceneFrame& frame, RenderTargetReadback& readback,
            std::string& reason) {
    GraphicsFence fence;
    return host.SubmitFrame(frame, &fence, reason) && fence.Wait(10000) &&
           host.ReadTarget(frame.FinalTarget(), readback, reason);
}

} // namespace

int main() {
    const char* pmmPath = std::getenv("MDS_TEST_PMM");
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    auto model = HomePath("Public/mmd_resource/sour-miku/miku/miku.pmx");
    if (const char* configured = std::getenv("MDS_TEST_MODEL"))
        model = configured;
    if (!pmmPath || !assets || model.empty() || !std::filesystem::exists(pmmPath) ||
        !std::filesystem::exists(model) || !std::filesystem::exists(assets)) {
        std::printf("graphics_api_pmm skipped: pmm/model/assets not found\n");
        return 77;
    }

    GraphicsSceneDesc description;
    description.scenePath = pmmPath;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 128;
    description.height = 128;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_api_pmm load: %s\n", reason.c_str());
        return Fail(__LINE__, "scene load");
    }
    CHECK(scene->FrameCount() > 10);
    GraphicsSceneDesc enforcedDescription = description;
    enforcedDescription.enforcePlaybackRange = true;
    auto enforcedScene = GraphicsScene::Load(enforcedDescription, reason);
    CHECK(enforcedScene != nullptr);
    std::uint32_t enforcedStart = 0, enforcedEnd = 0;
    CHECK(enforcedScene->PlaybackRange(enforcedStart, enforcedEnd));
    CHECK(enforcedScene->Seek(enforcedStart, reason));
    CHECK(enforcedScene->Seek(enforcedEnd, reason));
    CHECK(!enforcedScene->Seek(enforcedEnd + 1, reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");
    enforcedScene->ClearPlaybackRange();
    std::uint32_t clearedStart = 0, clearedEnd = 0;
    CHECK(!enforcedScene->PlaybackRange(clearedStart, clearedEnd));
    CHECK(enforcedScene->Seek(0, reason));
    std::uint32_t playbackStart = 0, playbackEnd = 0;
    CHECK(scene->PlaybackRange(playbackStart, playbackEnd));
    CHECK(playbackEnd >= playbackStart);
    CHECK(scene->SetFpsLimit(60, reason));
    CHECK(!scene->SetFpsLimit(45, reason));
    CHECK(reason == "scene_fps_limit_invalid");
    CHECK(scene->Seek(0, reason));

    auto host = GraphicsHost::CreateOffscreen(128, 128, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_pmm skipped: %s\n", reason.c_str());
        return 77;
    }
    SceneFrame frame;
    CHECK(scene->Build(frame, reason));
    RenderTargetReadback readback;
    CHECK(Render(*host, frame, readback, reason));
    CHECK(!readback.bytes.empty());

    CHECK(scene->Seek(10, reason));
    SceneFrame later;
    CHECK(scene->Build(later, reason));
    RenderTargetReadback laterReadback;
    CHECK(Render(*host, later, laterReadback, reason));
    CHECK(readback.bytes.size() == laterReadback.bytes.size());
    CHECK(readback.bytes != laterReadback.bytes);
    CHECK(scene->SetPlaybackRange(2, 5, reason));
    CHECK(scene->PlaybackRange(playbackStart, playbackEnd));
    CHECK(playbackStart == 2);
    CHECK(playbackEnd == 5);
    CHECK(!scene->SetPlaybackRange(6, 5, reason));
    CHECK(reason == "playback_range_invalid");
    CHECK(!scene->Seek(1, reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");
    CHECK(scene->Seek(2, reason));
    CHECK(scene->Seek(5, reason));
    CHECK(!scene->Seek(6, reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");
    CHECK(scene->Seek(2, reason));
    CHECK(scene->Advance(reason));
    CHECK(scene->CurrentFrame() == 3);
    CHECK(scene->Advance(reason));
    CHECK(scene->CurrentFrame() == 4);
    CHECK(scene->Advance(reason));
    CHECK(scene->CurrentFrame() == 5);
    CHECK(!scene->Advance(reason));
    CHECK(reason == "playback_end_reached");
    CHECK(scene->CurrentFrame() == 5);
    scene->SetPlaybackLoop(true);
    CHECK(scene->PlaybackLoop());
    CHECK(scene->Advance(reason));
    CHECK(scene->CurrentFrame() == 2);
    scene->SetPlaybackLoop(false);
    CHECK(scene->SetFpsLimit(30, reason));
    CHECK(scene->Seek(2, reason));
    CHECK(!scene->AdvanceTime(-1.0, reason));
    CHECK(reason == "playback_time_invalid");
    CHECK(!scene->AdvanceTime(std::numeric_limits<double>::quiet_NaN(), reason));
    CHECK(reason == "playback_time_invalid");
    CHECK(!scene->AdvanceTime(std::numeric_limits<double>::infinity(), reason));
    CHECK(reason == "playback_time_invalid");
    CHECK(!scene->AdvanceTime(1.0e12, reason));
    CHECK(reason == "playback_time_too_long");
    scene->SetAdvanceFrameLimit(2);
    CHECK(scene->AdvanceFrameLimit() == 2);
    CHECK(!scene->AdvanceTime(3.0 / 30.0, reason));
    CHECK(reason == "playback_time_too_long");
    scene->SetAdvanceFrameLimit(0);
    CHECK(scene->AdvanceFrameLimit() == 2);
    scene->SetAdvanceFrameLimit(1000000);
    CHECK(scene->AdvanceTime(2.0 / 30.0, reason));
    CHECK(scene->CurrentFrame() == 4);
    CHECK(!scene->AdvanceTime(0.0, reason));
    CHECK(reason == "playback_time_too_short");
    CHECK(scene->Seek(2, reason));
    CHECK(!scene->AdvanceTime(0.5 / 30.0, reason));
    CHECK(reason == "playback_time_too_short");
    CHECK(scene->AdvanceTime(0.5 / 30.0, reason));
    CHECK(scene->CurrentFrame() == 3);
    CHECK(scene->Seek(4, reason));
    scene->SetPlaybackLoop(true);
    CHECK(scene->AdvanceTime(3.0 / 30.0, reason));
    CHECK(scene->CurrentFrame() == 3);
    CHECK(scene->Seek(2, reason));
    CHECK(scene->AdvanceTime(10.0 / 30.0, reason));
    CHECK(scene->CurrentFrame() == 4);
    const auto liveBeforeLoop = host->LiveFrameCount();
    const auto pendingBeforeLoop = host->PendingFrameCount();
    for (int i = 0; i < 24; ++i) {
        CHECK(scene->Advance(reason));
        SceneFrame looped;
        CHECK(scene->Build(looped, reason));
        RenderTargetReadback loopedReadback;
        CHECK(Render(*host, looped, loopedReadback, reason));
        CHECK(!loopedReadback.bytes.empty());
    }
    CHECK(host->LiveFrameCount() <= liveBeforeLoop);
    CHECK(host->PendingFrameCount() <= pendingBeforeLoop);
    const auto memory = host->MemoryStats();
    CHECK(memory.peakAllocatedBytes > 0);
    CHECK(memory.allocatedBytes <= memory.peakAllocatedBytes);
    scene->SetPlaybackLoop(false);
    scene->ResetPlaybackClock();
    CHECK(!scene->AdvanceTime(0.5 / 30.0, reason));
    CHECK(reason == "playback_time_too_short");
    CHECK(scene->Seek(2, reason));
    CHECK(!scene->AdvanceTime(0.5 / 30.0, reason));
    CHECK(reason == "playback_time_too_short");

    scene->ClearPlaybackRange();
    CHECK(!scene->PlaybackRange(clearedStart, clearedEnd));
    CHECK(scene->Seek(0, reason));
    CHECK(scene->CurrentFrame() == 0);
    CHECK(scene->SetPlaybackRange(0, 5, reason));
    scene->SetPlaybackLoop(true);
    CHECK(scene->PlaybackRange(clearedStart, clearedEnd));
    CHECK(clearedStart == 0 && clearedEnd == 5);
    const auto savedPath = std::filesystem::temp_directory_path() / "mds_saved_scene.pmm";
    CHECK(!scene->SaveScene("", reason));
    CHECK(reason == "graphics_scene_save_empty_path");
    CHECK(!scene->SaveScene("/missing/dir/scene.pmm", reason));
    CHECK(reason == "graphics_scene_save_path_not_found");
    // A real directory under the cross-platform temp root. "/tmp" resolves to
    // "\tmp" on Windows, where it may be missing or a regular file instead.
    // Windows CRT reports EACCES when fopen opens a directory; POSIX reports
    // EISDIR, so accept the platform's directory rejection code.
    const auto directoryPath =
        std::filesystem::temp_directory_path() / "mds_scene_save_directory_probe";
    std::filesystem::create_directories(directoryPath);
    CHECK(!scene->SaveScene(directoryPath, reason));
#ifdef _WIN32
    CHECK(reason == "graphics_scene_save_permission_denied");
#else
    CHECK(reason == "graphics_scene_save_is_directory");
#endif
    std::filesystem::remove(directoryPath);
    if (std::filesystem::exists("/sys")) {
        CHECK(!scene->SaveScene("/sys/mds_scene.pmm", reason));
        CHECK(reason == "graphics_scene_save_permission_denied" ||
              reason == "graphics_scene_save_read_only");
    }
    if (std::filesystem::exists("/dev/full")) {
        CHECK(!scene->SaveScene("/dev/full", reason));
        CHECK(reason == "graphics_scene_save_failed");
    }
    CHECK(scene->SaveScene(savedPath, reason));
    const auto savedPath2 = std::filesystem::temp_directory_path() / "mds_saved_scene2.pmm";
    CHECK(scene->SaveScene(savedPath2, reason));
    {
        std::ifstream first(savedPath, std::ios::binary), second(savedPath2, std::ios::binary);
        std::string firstBytes((std::istreambuf_iterator<char>(first)),
                               std::istreambuf_iterator<char>());
        std::string secondBytes((std::istreambuf_iterator<char>(second)),
                                std::istreambuf_iterator<char>());
        CHECK(!firstBytes.empty());
        CHECK(firstBytes == secondBytes);
    }
    std::filesystem::remove(savedPath2);
    GraphicsSceneDesc savedDescription = description;
    savedDescription.scenePath = savedPath;
    savedDescription.enforcePlaybackRange = true;
    auto savedScene = GraphicsScene::Load(savedDescription, reason);
    GraphicsSceneDesc selfContained = description;
    selfContained.scenePath = savedPath;
    selfContained.modelPath.clear();
    auto selfContainedScene = GraphicsScene::Load(selfContained, reason);
    if (!selfContainedScene)
        std::printf("self-contained: %s\n", reason.c_str());
    std::filesystem::remove(savedPath);
    CHECK(savedScene != nullptr);
    CHECK(selfContainedScene != nullptr);
    std::uint32_t savedStart = 0, savedEnd = 0;
    CHECK(savedScene->PlaybackRange(savedStart, savedEnd));
    CHECK(savedStart == 0 && savedEnd == 5);
    CHECK(savedScene->PlaybackLoop());
    CHECK(!savedScene->Seek(6, reason));
    CHECK(reason == "graphics_scene_frame_out_of_range");
    CHECK(savedScene->Seek(5, reason));
    CHECK(savedScene->Advance(reason));
    CHECK(savedScene->CurrentFrame() == 0);
    CHECK(savedScene->Seek(0, reason));
    SceneFrame savedFrame;
    CHECK(savedScene->Build(savedFrame, reason));
    RenderTargetReadback savedReadback;
    CHECK(Render(*host, savedFrame, savedReadback, reason));
    CHECK(savedReadback.bytes.size() == readback.bytes.size());
    CHECK(savedReadback.bytes == readback.bytes);
    CHECK(selfContainedScene->Seek(0, reason));
    SceneFrame selfFrame;
    CHECK(selfContainedScene->Build(selfFrame, reason));
    RenderTargetReadback selfReadback;
    CHECK(Render(*host, selfFrame, selfReadback, reason));
    CHECK(!selfReadback.bytes.empty());
    for (std::uint32_t frameIndex = 0; frameIndex <= 5; ++frameIndex) {
        CHECK(scene->Seek(frameIndex, reason));
        SceneFrame originalFrame;
        CHECK(scene->Build(originalFrame, reason));
        RenderTargetReadback originalReadback;
        CHECK(Render(*host, originalFrame, originalReadback, reason));
        CHECK(savedScene->Seek(frameIndex, reason));
        SceneFrame persistedFrame;
        CHECK(savedScene->Build(persistedFrame, reason));
        RenderTargetReadback persistedReadback;
        CHECK(Render(*host, persistedFrame, persistedReadback, reason));
        CHECK(originalReadback.bytes == persistedReadback.bytes);
    }
    scene->ClearPlaybackRange();
    savedScene->ClearPlaybackRange();
    for (std::uint32_t frameIndex = 6; frameIndex <= 10; ++frameIndex) {
        CHECK(scene->Seek(frameIndex, reason));
        SceneFrame originalFrame;
        CHECK(scene->Build(originalFrame, reason));
        RenderTargetReadback originalReadback;
        CHECK(Render(*host, originalFrame, originalReadback, reason));
        CHECK(savedScene->Seek(frameIndex, reason));
        SceneFrame persistedFrame;
        CHECK(savedScene->Build(persistedFrame, reason));
        RenderTargetReadback persistedReadback;
        CHECK(Render(*host, persistedFrame, persistedReadback, reason));
        CHECK(originalReadback.bytes == persistedReadback.bytes);
    }

    const auto vmdPath = std::filesystem::temp_directory_path() / "mds_pmm_action.vmd";
    format::VmdDocument motion;
    motion.hasCameraSection = false;
    format::VmdBoneKey boneFirst, boneSecond;
    std::memcpy(boneFirst.name.data(), "B", 2);
    boneSecond.name = boneFirst.name;
    boneFirst.rotation[3] = boneSecond.rotation[3] = 1;
    boneSecond.frame = 10;
    boneSecond.position[0] = 3;
    motion.bones = {boneFirst, boneSecond};
    std::FILE* vmd = std::fopen(vmdPath.string().c_str(), "wb");
    CHECK(vmd != nullptr);
    CHECK(format::WriteVmd(vmd, motion));
    std::fclose(vmd);

    GraphicsSceneDesc actionDescription = description;
    actionDescription.modelMotions = {{1, vmdPath}};
    auto actionScene = GraphicsScene::Load(actionDescription, reason);
    if (!actionScene) {
        std::printf("graphics_api_pmm action load: %s\n", reason.c_str());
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

    GraphicsSceneDesc legacyDescription = description;
    legacyDescription.modelMotionPath = vmdPath;
    auto legacyScene = GraphicsScene::Load(legacyDescription, reason);
    std::filesystem::remove(vmdPath);
    if (!legacyScene) {
        std::printf("graphics_api_pmm legacy motion load: %s\n", reason.c_str());
        return Fail(__LINE__, "legacy motion scene load");
    }
    CHECK(legacyScene->FrameCount() > 10);
    CHECK(legacyScene->Seek(0, reason));
    SceneFrame legacyFirst;
    CHECK(legacyScene->Build(legacyFirst, reason));
    RenderTargetReadback legacyA;
    CHECK(Render(*host, legacyFirst, legacyA, reason));
    CHECK(legacyScene->Seek(10, reason));
    SceneFrame legacySecond;
    CHECK(legacyScene->Build(legacySecond, reason));
    RenderTargetReadback legacyB;
    CHECK(Render(*host, legacySecond, legacyB, reason));
    CHECK(legacyA.bytes.size() == legacyB.bytes.size());
    CHECK(legacyA.bytes != legacyB.bytes);

    const auto morphPath = std::filesystem::temp_directory_path() / "mds_pmm_morph.vmd";
    format::VmdDocument morphMotion;
    morphMotion.hasCameraSection = false;
    format::VmdMorphKey morphFirst, morphSecond;
    std::memcpy(morphFirst.name.data(), "F", 2);
    morphSecond.name = morphFirst.name;
    morphSecond.frame = 10;
    morphSecond.value = 1;
    morphMotion.morphs = {morphFirst, morphSecond};
    std::FILE* morphFile = std::fopen(morphPath.string().c_str(), "wb");
    CHECK(morphFile != nullptr);
    CHECK(format::WriteVmd(morphFile, morphMotion));
    std::fclose(morphFile);

    GraphicsSceneDesc morphDescription = description;
    morphDescription.modelMotionPath = morphPath;
    auto morphScene = GraphicsScene::Load(morphDescription, reason);
    std::filesystem::remove(morphPath);
    if (!morphScene) {
        std::printf("graphics_api_pmm morph load: %s\n", reason.c_str());
        return Fail(__LINE__, "morph scene load");
    }
    CHECK(morphScene->Seek(0, reason));
    SceneFrame morphFirstFrame;
    CHECK(morphScene->Build(morphFirstFrame, reason));
    RenderTargetReadback morphA;
    CHECK(Render(*host, morphFirstFrame, morphA, reason));
    CHECK(morphScene->Seek(10, reason));
    SceneFrame morphSecondFrame;
    CHECK(morphScene->Build(morphSecondFrame, reason));
    RenderTargetReadback morphB;
    CHECK(Render(*host, morphSecondFrame, morphB, reason));
    CHECK(morphA.bytes.size() == morphB.bytes.size());
    CHECK(morphA.bytes != morphB.bytes);

    const auto displayPath = std::filesystem::temp_directory_path() / "mds_pmm_display.vmd";
    format::VmdDocument displayMotion;
    displayMotion.hasCameraSection = false;
    format::VmdIkKey visible;
    visible.frame = 0;
    visible.visible = 1;
    format::VmdIkKey hidden;
    hidden.frame = 10;
    hidden.visible = 0;
    displayMotion.ik = {visible, hidden};
    std::FILE* displayFile = std::fopen(displayPath.string().c_str(), "wb");
    CHECK(displayFile != nullptr);
    CHECK(format::WriteVmd(displayFile, displayMotion));
    std::fclose(displayFile);

    GraphicsSceneDesc displayDescription = description;
    displayDescription.modelMotionPath = displayPath;
    auto displayScene = GraphicsScene::Load(displayDescription, reason);
    std::filesystem::remove(displayPath);
    if (!displayScene) {
        std::printf("graphics_api_pmm display load: %s\n", reason.c_str());
        return Fail(__LINE__, "display scene load");
    }
    CHECK(displayScene->Seek(0, reason));
    SceneFrame displayFirstFrame;
    CHECK(displayScene->Build(displayFirstFrame, reason));
    RenderTargetReadback displayA;
    CHECK(Render(*host, displayFirstFrame, displayA, reason));
    CHECK(displayScene->Seek(10, reason));
    SceneFrame displaySecondFrame;
    CHECK(displayScene->Build(displaySecondFrame, reason));
    RenderTargetReadback displayB;
    CHECK(Render(*host, displaySecondFrame, displayB, reason));
    CHECK(displayA.bytes.size() == displayB.bytes.size());
    CHECK(displayA.bytes != displayB.bytes);

    if (const char* camera = std::getenv("MDS_TEST_CAMERA")) {
        if (std::filesystem::exists(camera)) {
            GraphicsSceneDesc cameraDescription = description;
            cameraDescription.cameraMotionPath = camera;
            auto cameraScene = GraphicsScene::Load(cameraDescription, reason);
            if (!cameraScene) {
                std::printf("graphics_api_pmm camera load: %s\n", reason.c_str());
                return Fail(__LINE__, "camera scene load");
            }
            CHECK(cameraScene->FrameCount() > scene->FrameCount());
            format::VmdDocument cameraMotion;
            std::FILE* cameraFile = std::fopen(camera, "rb");
            CHECK(cameraFile != nullptr);
            CHECK(format::ReadVmd(cameraFile, cameraMotion));
            std::fclose(cameraFile);
            const auto* cameraRuntime = detail::GraphicsSceneRuntime(*cameraScene);
            CHECK(cameraRuntime != nullptr);
            const auto expected0 =
                detail::EvaluateVmdCamera(cameraMotion, 0, format::PmmCameraInterpolation::Seek);
            const auto expected60 =
                detail::EvaluateVmdCamera(cameraMotion, 60, format::PmmCameraInterpolation::Seek);
            const auto compareCamera = [](const format::PmmEvaluatedCamera& actual,
                                          const format::PmmEvaluatedCamera& expected) {
                for (int i = 0; i < 3; ++i)
                    if (std::fabs(actual.position[i] - expected.position[i]) > 1.0e-3f ||
                        std::fabs(actual.rotation[i] - expected.rotation[i]) > 1.0e-3f)
                        return false;
                return std::fabs(actual.distance - expected.distance) <= 1.0e-3f &&
                       std::fabs(actual.fov - expected.fov) <= 1.0e-3f &&
                       actual.perspective == expected.perspective;
            };
            CHECK(cameraScene->Seek(0, reason));
            CHECK(compareCamera(cameraRuntime->Session()->Pose().camera, expected0));
            SceneFrame cameraFrame;
            CHECK(cameraScene->Build(cameraFrame, reason));
            RenderTargetReadback cameraReadback;
            CHECK(Render(*host, cameraFrame, cameraReadback, reason));
            CHECK(cameraReadback.bytes.size() == readback.bytes.size());
            CHECK(cameraScene->Seek(60, reason));
            CHECK(compareCamera(cameraRuntime->Session()->Pose().camera, expected60));
            SceneFrame cameraLater;
            CHECK(cameraScene->Build(cameraLater, reason));
            RenderTargetReadback cameraLaterReadback;
            CHECK(Render(*host, cameraLater, cameraLaterReadback, reason));
            CHECK(cameraReadback.bytes.size() == cameraLaterReadback.bytes.size());
            CHECK(cameraReadback.bytes != cameraLaterReadback.bytes);
        }
    }

    std::printf("graphics_api_pmm passed (frames=%u, frame0 != frame10, vmd slot1, bytes=%zu)\n",
                scene->FrameCount(), readback.bytes.size());
    return 0;
}
