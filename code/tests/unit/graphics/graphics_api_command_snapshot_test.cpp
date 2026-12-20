#include "mikudancestudio/graphics_host.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_command_snapshot: line %d: %s\n", line, what);
    return line;
}
#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)
} // namespace

int main() {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_command_snapshot skipped: %s\n", reason.c_str());
        return 77;
    }
    RenderTextureDesc description;
    description.width = 64;
    description.height = 64;
    description.format = GraphicsFormat::Rgba8Unorm;
    description.access = TextureAccess::ColorAttachment | TextureAccess::CopySource;
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    CHECK(host->BeginFrame(reason));
    const auto target = Graphics::CreateRenderTexture(description, reason);
    CHECK(target.value != 0);

    CommandBuffer buffer;
    buffer.SetRenderTarget(target);
    buffer.ClearRenderTarget(true, false, false, Color{1, 0, 0, 1}, 1, 0);
    CHECK(Graphics::ExecuteCommandBuffer(buffer));
    buffer.Clear();

    GraphicsFence fence;
    CHECK(Graphics::Submit(&fence));
    CHECK(fence.Wait(10000));
    CHECK(host->EndFrame(reason));

    RenderTargetReadback readback;
    CHECK(host->ReadTarget(target, readback, reason));
    CHECK(readback.bytes.size() == 64u * 64u * 4u);
    CHECK(readback.bytes[0] == 255);
    CHECK(readback.bytes[1] == 0);
    CHECK(readback.bytes[2] == 0);
    CHECK(readback.bytes[3] == 255);
    std::printf("graphics_api_command_snapshot passed\n");
    return 0;
}
