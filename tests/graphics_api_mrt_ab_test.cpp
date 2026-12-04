#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include <cstdio>
#include <cstring>
#include <string>

using namespace mikudancestudio::graphics;
namespace rhi = mikudancestudio::rhi;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_mrt_ab: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc ColorDesc() {
    RenderTextureDesc d;
    d.width = 64;
    d.height = 64;
    d.format = GraphicsFormat::Rgba8Unorm;
    d.access = TextureAccess::ColorAttachment | TextureAccess::Sampled |
               TextureAccess::CopySource;
    d.mips = 1;
    d.layers = 1;
    d.samples = 1;
    return d;
}

RenderTextureDesc DepthDesc() {
    RenderTextureDesc d;
    d.width = 64;
    d.height = 64;
    d.format = GraphicsFormat::Depth32FloatStencil8;
    d.access = std::uint32_t(TextureAccess::DepthStencilAttachment);
    d.mips = 1;
    d.layers = 1;
    d.samples = 1;
    return d;
}

rhi::RenderTextureDesc NativeColor() {
    rhi::RenderTextureDesc d;
    d.width = 64;
    d.height = 64;
    d.format = rhi::TextureFormat::Rgba8;
    d.access = std::uint32_t(rhi::TextureAccess::ColorAttachment) |
               std::uint32_t(rhi::TextureAccess::Sampled) |
               std::uint32_t(rhi::TextureAccess::CopySource);
    return d;
}

rhi::RenderTextureDesc NativeDepth() {
    rhi::RenderTextureDesc d;
    d.width = 64;
    d.height = 64;
    d.format = rhi::TextureFormat::DepthStencil;
    d.access = std::uint32_t(rhi::TextureAccess::DepthStencilAttachment);
    return d;
}

rhi::RenderFrame NativeFrame() {
    rhi::RenderFrame frame;
    frame.targets.push_back({1, NativeColor(), std::nullopt});
    frame.targets.push_back({2, NativeColor(), std::nullopt});
    frame.targets.push_back({3, NativeDepth(), std::nullopt});

    rhi::FramePass pass;
    pass.name = "graphics_target";
    for (std::uint64_t target : {1ull, 2ull}) {
        rhi::FrameAttachment color;
        color.target = target;
        color.load = rhi::AttachmentLoad::Clear;
        color.store = rhi::AttachmentStore::Store;
        color.clear = {0.25f, 0.5f, 0.75f, 1};
        pass.colors.push_back(color);
    }
    rhi::FrameAttachment depth;
    depth.target = 3;
    depth.load = rhi::AttachmentLoad::Clear;
    depth.store = rhi::AttachmentStore::Store;
    depth.clearDepth = 1;
    pass.depthStencil = depth;

    frame.passes.push_back(pass);
    frame.finalColor = 2;
    return frame;
}

} // namespace

int main() {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_mrt_ab skipped: %s\n", reason.c_str());
        return 77;
    }
    const auto first = Graphics::CreateRenderTexture(ColorDesc(), reason);
    const auto second = Graphics::CreateRenderTexture(ColorDesc(), reason);
    const auto depth = Graphics::CreateRenderTexture(DepthDesc(), reason);
    CHECK(first.value == 1 && second.value == 2 && depth.value == 3);

    RenderTargetBinding colors[2];
    colors[0].texture = first;
    colors[0].clear = {0, 0, 0, 1};
    colors[1].texture = second;
    colors[1].clear = {0, 0, 0, 1};
    RenderTargetBinding depthBinding;
    depthBinding.texture = depth;
    depthBinding.clearDepth = 1;
    CHECK(host->BeginFrame(reason));
    CommandBuffer commands;
    commands.SetRenderTargets(colors, 2, &depthBinding);
    commands.ClearRenderTarget(true, true, false, Color{0.25f, 0.5f, 0.75f, 1}, 1, 0);
    CHECK(Graphics::ExecuteCommandBuffer(commands));
    const auto submitResult = Graphics::Submit();
    if (!submitResult)
        std::printf("submit: %s\n", submitResult.reason.c_str());
    CHECK(submitResult);
    CHECK(host->EndFrame(reason));
    RenderTargetReadback firstPublic;
    RenderTargetReadback secondPublic;
    CHECK(host->ReadTarget(first, firstPublic, reason));
    CHECK(host->ReadTarget(second, secondPublic, reason));

    rhi::BackendOptions options;
    options.backend = rhi::Backend::Vulkan;
    auto native = rhi::CreateOffscreenBackendDevice(64, 64, options);
    if (!native) {
        std::printf("graphics_api_mrt_ab skipped: native unavailable\n");
        return 77;
    }
    rhi::SceneRenderer renderer(*native.device);
    auto frame = NativeFrame();
    rhi::PreparedModelFrame prepared;
    CHECK(renderer.Prepare(1, frame, prepared, rhi::FrameOutput::Offscreen).success);
    rhi::CompletionToken token;
    CHECK(renderer.Submit(prepared, token).success);
    CHECK(native.device->WaitCompletion(token, 5000));
    CHECK(renderer.Collect());
    rhi::AttachmentReadback firstNative;
    rhi::AttachmentReadback secondNative;
    CHECK(renderer.ReadTarget(1, 1, firstNative));
    CHECK(renderer.ReadTarget(1, 2, secondNative));
    CHECK(firstPublic.bytes == firstNative.bytes);
    CHECK(secondPublic.bytes == secondNative.bytes);
    std::printf("graphics_api_mrt_ab passed (bytes=%zu/%zu)\n", firstPublic.bytes.size(),
                secondPublic.bytes.size());
    return 0;
}
