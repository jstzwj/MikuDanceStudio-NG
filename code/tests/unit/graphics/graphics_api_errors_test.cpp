#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/graphics_scene.hpp"
#include <cstdio>
#include <filesystem>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_errors: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc Description() {
    RenderTextureDesc description;
    description.width = 64;
    description.height = 64;
    description.format = GraphicsFormat::Rgba8Unorm;
    description.access = TextureAccess::ColorAttachment | TextureAccess::Sampled |
                          TextureAccess::CopySource;
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

} // namespace

int main() {
    std::string reason;

    GraphicsSceneDesc invalidScene;
    invalidScene.modelPath = "/missing/model.pmx";
    invalidScene.assetsDirectory = "/missing/assets";
    CHECK(!GraphicsScene::Load(invalidScene, reason));
    CHECK(reason == "graphics_scene_assets_missing");

    if (const char* model = std::getenv("MDS_TEST_MODEL")) {
        if (std::filesystem::exists(model)) {
            GraphicsSceneDesc missingPmm;
            missingPmm.modelPath = model;
            missingPmm.assetsDirectory = std::getenv("MDS_TEST_ASSETS");
            missingPmm.scenePath = "/missing/scene.pmm";
            CHECK(!GraphicsScene::Load(missingPmm, reason));
            CHECK(reason == "graphics_scene_pmm_open_failed");

            const auto badPmm = std::filesystem::temp_directory_path() / "mds_bad.pmm";
            std::FILE* file = std::fopen(badPmm.string().c_str(), "wb");
            CHECK(file != nullptr);
            std::fputs("not a pmm", file);
            std::fclose(file);
            missingPmm.scenePath = badPmm;
            CHECK(!GraphicsScene::Load(missingPmm, reason));
            CHECK(reason == "graphics_scene_pmm_parse_failed");
            std::filesystem::remove(badPmm);

            GraphicsSceneDesc badCamera;
            badCamera.modelPath = model;
            badCamera.assetsDirectory = std::getenv("MDS_TEST_ASSETS");
            badCamera.cameraMotionPath = "/missing/camera.vmd";
            CHECK(!GraphicsScene::Load(badCamera, reason));
            CHECK(reason == "graphics_scene_camera_open_failed");

            GraphicsSceneDesc badModelMotion;
            badModelMotion.modelPath = model;
            badModelMotion.assetsDirectory = std::getenv("MDS_TEST_ASSETS");
            badModelMotion.modelMotionPath = "/missing/motion.vmd";
            CHECK(!GraphicsScene::Load(badModelMotion, reason));
            CHECK(reason == "graphics_scene_motion_open_failed");
        }
    }

    std::string invalidReason;
    CHECK(!GraphicsHost::CreateOffscreen(0, 64, GraphicsDeviceType::Vulkan, invalidReason));
    CHECK(invalidReason == "invalid_target_size");
    GraphicsWindowDesc window;
    CHECK(!GraphicsHost::CreateForWindow(window, GraphicsDeviceType::Vulkan, invalidReason));
    CHECK(invalidReason == "window_surface_invalid");
    window.handle = 1;
    window.display = 1;
    CHECK(!GraphicsHost::CreateForWindow(window, GraphicsDeviceType::Vulkan, invalidReason));
    CHECK(invalidReason == "invalid_target_size");

    auto host = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_errors skipped: %s\n", reason.c_str());
        return 77;
    }
    // Multiple GraphicsHost instances may coexist in the same process. Creating
    // a second host preserves the calling thread's existing current binding
    // until Bind() / MakeCurrent() explicitly switches it.
    std::string secondReason;
    auto secondHost = GraphicsHost::CreateOffscreen(32, 32, GraphicsDeviceType::Vulkan, secondReason);
    CHECK(secondHost);
    CHECK(host->IsCurrent());
    CHECK(!secondHost->IsCurrent());
    {
        auto scopedBind = secondHost->Bind();
        CHECK(secondHost->IsCurrent());
        CHECK(!host->IsCurrent());
        std::string texReason;
        RenderTextureDesc desc;
        desc.width = 16;
        desc.height = 16;
        desc.format = GraphicsFormat::Rgba8Unorm;
        const auto secondTex = Graphics::CreateRenderTexture(desc, texReason);
        CHECK(secondTex);
        Graphics::Destroy(secondTex);
    }
    CHECK(host->IsCurrent());
    CHECK(!secondHost->IsCurrent());
    secondHost.reset();

    CHECK(!host->EndFrame(reason));
    CHECK(reason == "frame_not_begun");

    CommandBuffer outside;
    const auto outsideSubmit = Graphics::Submit();
    CHECK(!outsideSubmit);
    CHECK(outsideSubmit.reason == "frame_not_begun");
    const auto outsideExecute = Graphics::ExecuteCommandBuffer(outside);
    CHECK(!outsideExecute);
    CHECK(outsideExecute.reason == "frame_not_begun");
    CHECK(host->BeginFrame(reason));
    CHECK(!host->BeginFrame(reason));
    CHECK(reason == "frame_already_begun");

    SceneFrame empty;
    CHECK(empty.Empty());
    RenderTargetReadback emptyReadback;
    CHECK(!host->ReadTarget(empty, emptyReadback, reason));
    CHECK(reason == "empty_scene_frame");
    CHECK(!host->ReleaseFrame(empty, reason));
    CHECK(reason == "empty_scene_frame");
    CHECK(!host->UnloadScene(9999, reason));
    CHECK(reason == "scene_not_loaded");
    CHECK(!host->SubmitFrame(empty, nullptr, reason));
    CHECK(reason == "frame_in_progress");

    CHECK(!host->Present(reason));
    CHECK(reason == "window_mode_required");
    CHECK(!host->Resize(32, 32, reason));
    CHECK(reason == "window_mode_required");

    const auto invalidTarget = Graphics::CreateRenderTexture(RenderTextureDesc{}, reason);
    CHECK(invalidTarget.value == 0);
    CHECK(!reason.empty());

    CHECK(host->EndFrame(reason));
    CHECK(!host->EndFrame(reason));
    CHECK(reason == "frame_not_begun");

    GraphicsFence invalidFence;
    CHECK(!invalidFence.IsValid());
    CHECK(!invalidFence.Wait(0));

    CHECK(host->BeginFrame(reason));
    const auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(target.value != 0);
    CommandBuffer clear;
    clear.SetRenderTarget(target);
    clear.ClearRenderTarget(true, false, false, Color{0, 0, 0, 1}, 1, 0);
    const auto statsBefore = Graphics::Stats();
    CHECK(Graphics::ExecuteCommandBuffer(clear));
    const auto statsAfter = Graphics::Stats();
    CHECK(statsAfter.commandsRecorded > statsBefore.commandsRecorded);
    CHECK(Graphics::Submit());
    CHECK(host->EndFrame(reason));
    RenderTargetReadback readback;
    CHECK(!host->ReadTarget(RenderTextureHandle{9999}, readback, reason));
    CHECK(reason == "read_target_failed");
    CHECK(host->ReadTarget(target, readback, reason));

    host.reset();
    CHECK(Graphics::CreateRenderTexture(Description(), reason).value == 0);
    CHECK(reason == "graphics_not_initialized");
    std::printf("graphics_api_errors passed\n");
    return 0;
}
