#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_post_process.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;
namespace rhi = mikudancestudio::rhi;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_ab: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc PublicDescription() {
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

rhi::RenderTextureDesc NativeDescription() {
    rhi::RenderTextureDesc description;
    description.width = 64;
    description.height = 64;
    description.format = rhi::TextureFormat::Rgba8;
    description.access = std::uint32_t(rhi::TextureAccess::ColorAttachment) |
                         std::uint32_t(rhi::TextureAccess::Sampled) |
                         std::uint32_t(rhi::TextureAccess::CopySource);
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

rhi::RenderFrame NativeClearCopyFrame() {
    rhi::RenderFrame frame;
    frame.targets.push_back({1, NativeDescription(), std::nullopt});
    frame.targets.push_back({2, NativeDescription(), std::nullopt});

    rhi::FramePass clear;
    clear.name = "clear";
    rhi::FrameAttachment attachment;
    attachment.target = 1;
    attachment.load = rhi::AttachmentLoad::Clear;
    attachment.store = rhi::AttachmentStore::Store;
    attachment.clear = {1, 0, 0, 1};
    clear.colors.push_back(attachment);
    frame.passes.push_back(clear);
    frame.finalColor = 1;

    if (!rhi::AppendPostProcess(frame, 1, 2, 64, 64, {rhi::PostProcessMode::Copy}))
        return {};
    return frame;
}

} // namespace

int main() {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_ab skipped: %s\n", reason.c_str());
        return 77;
    }

    const auto first = Graphics::CreateRenderTexture(PublicDescription(), reason);
    const auto second = Graphics::CreateRenderTexture(PublicDescription(), reason);
    CHECK(first.value != 0 && second.value != 0);

    CHECK(host->BeginFrame(reason));
    CommandBuffer commands;
    commands.SetRenderTarget(first);
    commands.ClearRenderTarget(true, false, false, Color{1, 0, 0, 1}, 1, 0);
    commands.Blit(first, second);
    CHECK(Graphics::ExecuteCommandBuffer(commands));
    CHECK(Graphics::Submit());
    CHECK(host->EndFrame(reason));

    RenderTargetReadback graphicsReadback;
    CHECK(host->ReadTarget(second, graphicsReadback, reason));

    rhi::BackendOptions options;
    options.backend = rhi::Backend::Vulkan;
    auto native = rhi::CreateOffscreenBackendDevice(64, 64, options);
    if (!native) {
        std::printf("graphics_api_ab skipped: native device unavailable\n");
        return 77;
    }
    rhi::SceneRenderer renderer(*native.device);
    rhi::PreparedModelFrame prepared;
    const auto frame = NativeClearCopyFrame();
    CHECK(!frame.passes.empty());
    const auto preparedResult =
        renderer.Prepare(1, frame, prepared, rhi::FrameOutput::Offscreen);
    CHECK(preparedResult.success);
    rhi::CompletionToken token;
    const auto submitted = renderer.Submit(prepared, token);
    CHECK(submitted.success);
    CHECK(native.device->WaitCompletion(token, 5000));
    CHECK(renderer.Collect());
    rhi::AttachmentReadback nativeReadback;
    CHECK(renderer.ReadTarget(1, 2, nativeReadback));

    CHECK(graphicsReadback.width == nativeReadback.description.width);
    CHECK(graphicsReadback.height == nativeReadback.description.height);
    CHECK(graphicsReadback.bytes == nativeReadback.bytes);
    std::printf("graphics_api_ab passed\n");
    return 0;
}
