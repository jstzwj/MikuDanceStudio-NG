#include "mikudancestudio/graphics_host.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_host: line %d: %s\n", line, what);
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

bool CheckRed(const RenderTargetReadback& readback, std::string& reason) {
    if (readback.width != 64 || readback.height != 64 ||
        readback.format != GraphicsFormat::Rgba8Unorm || readback.bytes.size() < 4) {
        reason = "unexpected_readback_shape";
        return false;
    }
    const auto& p = readback.bytes;
    if (p[0] < 250 || p[1] > 5 || p[2] > 5 || p[3] < 250) {
        reason = "unexpected_pixel";
        return false;
    }
    return true;
}

} // namespace

int main() {
    std::string reason;
    auto host =
        GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_host skipped: %s\n", reason.c_str());
        return 77;
    }
    CHECK(host->DeviceType() == GraphicsDeviceType::Vulkan);
    CHECK(host->Info().deviceType == GraphicsDeviceType::Vulkan);

    auto first = Graphics::CreateRenderTexture(Description(), reason);
    auto second = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(first.value != 0);
    CHECK(second.value != 0);

    CommandBuffer outside;
    outside.SetRenderTarget(first);
    outside.ClearRenderTarget(true, false, false, Color{1, 0, 0, 1}, 1, 0);
    const auto outsideResult = Graphics::ExecuteCommandBuffer(outside);
    CHECK(!outsideResult);
    CHECK(outsideResult.reason == "frame_not_begun");

    CHECK(host->BeginFrame(reason));
    CommandBuffer clear;
    clear.SetRenderTarget(first);
    clear.ClearRenderTarget(true, false, false, Color{1, 0, 0, 1}, 1, 0);
    const auto scheduled = Graphics::ExecuteCommandBuffer(clear);
    CHECK(scheduled);
    GraphicsFence fence;
    const auto submitted = Graphics::Submit(&fence);
    CHECK(submitted);
    CHECK(fence.IsValid());
    CHECK(fence.Wait(5000));
    CHECK(fence.IsComplete());
    CHECK(host->EndFrame(reason));
    RenderTargetReadback readback;
    CHECK(host->ReadTarget(first, readback, reason));
    CHECK(CheckRed(readback, reason));

    CHECK(host->BeginFrame(reason));
    CommandBuffer blit;
    blit.SetRenderTarget(first);
    blit.ClearRenderTarget(true, false, false, Color{1, 0, 0, 1}, 1, 0);
    blit.Blit(first, second);
    CHECK(Graphics::ExecuteCommandBuffer(blit));
    CHECK(Graphics::Submit());
    CHECK(host->EndFrame(reason));
    CHECK(host->ReadTarget(second, readback, reason));
    CHECK(CheckRed(readback, reason));

    const auto stats = Graphics::Stats();
    CHECK(stats.executions >= 2);
    CHECK(stats.commandsRecorded >= 2);

    Graphics::Destroy(first);
    Graphics::Destroy(second);
    std::printf("graphics_api_host passed\n");
    return 0;
}
