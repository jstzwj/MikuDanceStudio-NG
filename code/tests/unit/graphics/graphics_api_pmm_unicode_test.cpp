#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;

int main() {
    const char* pmm = std::getenv("MDS_TEST_PMM_UNICODE");
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    if (!pmm || !assets || !std::filesystem::exists(pmm) || !std::filesystem::exists(assets)) {
        std::printf("graphics_api_pmm_unicode skipped: inputs not found\n");
        return 77;
    }
    GraphicsSceneDesc description;
    description.scenePath = pmm;
    description.assetsDirectory = assets;
    description.width = 96;
    description.height = 96;
    std::string reason;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_api_pmm_unicode load: %s\n", reason.c_str());
        return 1;
    }
    auto host = GraphicsHost::CreateOffscreen(96, 96, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_pmm_unicode skipped: %s\n", reason.c_str());
        return 77;
    }
    if (!scene->Seek(0, reason)) {
        std::printf("graphics_api_pmm_unicode seek: %s\n", reason.c_str());
        return 1;
    }
    SceneFrame frame;
    if (!scene->Build(frame, reason)) {
        std::printf("graphics_api_pmm_unicode build: %s\n", reason.c_str());
        return 1;
    }
    GraphicsFence fence;
    RenderTargetReadback readback;
    if (!host->SubmitFrame(frame, &fence, reason) || !fence.Wait(10000) ||
        !host->ReadTarget(frame, readback, reason) || readback.bytes.empty()) {
        std::printf("graphics_api_pmm_unicode render: %s\n", reason.c_str());
        return 1;
    }
    const char* accessoryPmm = std::getenv("MDS_TEST_PMM_UNICODE_ACCESSORY");
    if (accessoryPmm && std::filesystem::exists(accessoryPmm)) {
        if (scene->Seek(0, reason)) {
            SceneFrame afterAccessory;
            if (scene->Build(afterAccessory, reason)) {
                GraphicsFence afterFence;
                RenderTargetReadback afterReadback;
                if (host->SubmitFrame(afterAccessory, &afterFence, reason) &&
                    afterFence.Wait(10000) &&
                    host->ReadTarget(afterAccessory, afterReadback, reason) &&
                    afterReadback.bytes != readback.bytes) {
                    std::printf("graphics_api_pmm_unicode order effect detected\n");
                    return 1;
                }
            }
        }
    }
    scene->SetPlaybackLoop(true);
    if (scene->PlaybackLoop() != true) {
        std::printf("graphics_api_pmm_unicode loop not set\n");
        return 1;
    }
    const auto unicodePath = std::filesystem::path(pmm).parent_path() / "保存 (1) [a,b].pmm";
    if (!scene->SaveScene(unicodePath, reason)) {
        std::printf("graphics_api_pmm_unicode save: %s\n", reason.c_str());
        return 1;
    }
    const auto unicodePath2 = std::filesystem::path(pmm).parent_path() / "保存2.pmm";
    if (!scene->SaveScene(unicodePath2, reason)) {
        return 1;
    }
    {
        std::ifstream first(unicodePath, std::ios::binary), second(unicodePath2, std::ios::binary);
        std::string firstBytes((std::istreambuf_iterator<char>(first)),
                               std::istreambuf_iterator<char>());
        std::string secondBytes((std::istreambuf_iterator<char>(second)),
                                std::istreambuf_iterator<char>());
        if (firstBytes.empty() || firstBytes != secondBytes) {
            std::printf("graphics_api_pmm_unicode save not deterministic\n");
            return 1;
        }
    }
    // Windows refuses to delete a file while the ifstream above still holds it;
    // remove only after both streams have closed.
    {
        std::error_code removeError;
        std::filesystem::remove(unicodePath2, removeError);
        if (removeError) {
            std::printf("graphics_api_pmm_unicode cleanup: %s\n", removeError.message().c_str());
            return 1;
        }
    }
    GraphicsSceneDesc unicodeSaved;
    unicodeSaved.scenePath = unicodePath;
    unicodeSaved.assetsDirectory = assets;
    auto unicodeSavedScene = GraphicsScene::Load(unicodeSaved, reason);
    if (!unicodeSavedScene) {
        std::printf("graphics_api_pmm_unicode save load: %s\n", reason.c_str());
        return 1;
    }
    GraphicsCamera originalCamera, savedCamera;
    if (!scene->CurrentCamera(originalCamera) || !unicodeSavedScene->CurrentCamera(savedCamera)) {
        std::printf("graphics_api_pmm_unicode camera unavailable\n");
        return 1;
    }
    if (originalCamera.position != savedCamera.position ||
        originalCamera.rotation != savedCamera.rotation ||
        originalCamera.distance != savedCamera.distance || originalCamera.fov != savedCamera.fov) {
        std::printf("graphics_api_pmm_unicode saved camera differs\n");
        return 1;
    }
    if (!unicodeSavedScene->PlaybackLoop()) {
        std::printf("graphics_api_pmm_unicode loop did not persist\n");
        return 1;
    }
    if (scene->FrameCount() != unicodeSavedScene->FrameCount()) {
        std::printf("graphics_api_pmm_unicode saved frame count differs\n");
        return 1;
    }
    std::uint32_t originalStart = 0, originalEnd = 0;
    std::uint32_t savedStart = 0, savedEnd = 0;
    if (scene->PlaybackRange(originalStart, originalEnd) !=
            unicodeSavedScene->PlaybackRange(savedStart, savedEnd) ||
        originalStart != savedStart || originalEnd != savedEnd) {
        std::printf("graphics_api_pmm_unicode saved playback range differs\n");
        return 1;
    }
    if (!unicodeSavedScene->Seek(0, reason)) {
        std::printf("graphics_api_pmm_unicode saved seek: %s\n", reason.c_str());
        return 1;
    }
    SceneFrame savedFrame;
    if (!unicodeSavedScene->Build(savedFrame, reason)) {
        std::printf("graphics_api_pmm_unicode saved build: %s\n", reason.c_str());
        return 1;
    }
    GraphicsFence savedFence;
    RenderTargetReadback savedReadback;
    if (!host->SubmitFrame(savedFrame, &savedFence, reason) || !savedFence.Wait(10000) ||
        !host->ReadTarget(savedFrame, savedReadback, reason) || savedReadback.bytes.empty()) {
        std::printf("graphics_api_pmm_unicode saved render failed: %s\n", reason.c_str());
        return 1;
    }
    if (accessoryPmm && std::filesystem::exists(accessoryPmm)) {
        GraphicsSceneDesc accessoryDescription;
        accessoryDescription.scenePath = accessoryPmm;
        accessoryDescription.assetsDirectory = assets;
        accessoryDescription.width = 96;
        accessoryDescription.height = 96;
        auto accessoryScene = GraphicsScene::Load(accessoryDescription, reason);
        if (accessoryScene) {
            if (!accessoryScene->Seek(0, reason))
                return 1;
            SceneFrame accessoryFrame;
            if (!accessoryScene->Build(accessoryFrame, reason))
                return 1;
            GraphicsFence accessoryFence;
            RenderTargetReadback accessoryReadback;
            if (!host->SubmitFrame(accessoryFrame, &accessoryFence, reason))
                return 1;
            if (!accessoryFence.Wait(10000))
                return 1;
            if (!host->ReadTarget(accessoryFrame, accessoryReadback, reason))
                return 1;
        }
        GraphicsSceneDesc reloadedDescription = unicodeSaved;
        auto reloaded = GraphicsScene::Load(reloadedDescription, reason);
        if (!reloaded)
            return 1;
        if (!reloaded->Seek(0, reason))
            return 1;
        SceneFrame reloadedFrame;
        if (!reloaded->Build(reloadedFrame, reason))
            return 1;
        GraphicsFence reloadedFence;
        RenderTargetReadback reloadedReadback;
        if (!host->SubmitFrame(reloadedFrame, &reloadedFence, reason))
            return 1;
        if (!reloadedFence.Wait(10000))
            return 1;
        if (!host->ReadTarget(reloadedFrame, reloadedReadback, reason))
            return 1;
        if (reloadedReadback.bytes != savedReadback.bytes) {
            std::printf("graphics_api_pmm_unicode accessory-after-load differs\n");
            return 1;
        }
    }
    std::printf("graphics_api_pmm_unicode passed (bytes=%zu)\n", readback.bytes.size());
    return 0;
}
