#include "mikudancestudio/graphics/command_buffer.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include <cstdio>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_api_copy_texture: line %d: %s\n", line, what);
    return line;
}
#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)
}

int main() {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(16, 16, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_copy_texture skipped: %s\n", reason.c_str());
        return 77;
    }
    CHECK(Graphics::Info().features.copyTexture);
    std::vector<std::uint8_t> pixels(16 * 16 * 4);
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i] = static_cast<std::uint8_t>((i / 4) & 0xff);
        pixels[i + 1] = static_cast<std::uint8_t>((i / 4 + 1) & 0xff);
        pixels[i + 2] = static_cast<std::uint8_t>((i / 4 + 2) & 0xff);
        pixels[i + 3] = 255;
    }
    TextureDesc sourceDescription;
    sourceDescription.width = 16;
    sourceDescription.height = 16;
    sourceDescription.format = GraphicsFormat::Rgba8Unorm;
    const auto source =
        Graphics::CreateTexture(sourceDescription, {pixels.data(), pixels.size()}, reason);
    CHECK(source.value != 0);

    RenderTextureDesc destinationDescription;
    destinationDescription.width = 16;
    destinationDescription.height = 16;
    destinationDescription.format = GraphicsFormat::Rgba8Unorm;
    destinationDescription.access = TextureAccess::ColorAttachment | TextureAccess::CopySource;
    destinationDescription.mips = 1;
    destinationDescription.layers = 1;
    destinationDescription.samples = 1;
    const auto destination = Graphics::CreateRenderTexture(destinationDescription, reason);
    CHECK(destination.value != 0);

    CommandBuffer commands;
    commands.CopyTexture(source, destination);
    GraphicsFence fence;
    if (!host->SubmitCommandBuffer(commands, &fence, reason))
        return Fail(__LINE__, reason.c_str());
    CHECK(fence.Wait(10000));
    RenderTargetReadback readback;
    if (!host->ReadTarget(destination, readback, reason))
        return Fail(__LINE__, reason.c_str());
    CHECK(readback.bytes == pixels);
    std::printf("graphics_api_copy_texture passed (bytes=%zu)\n", readback.bytes.size());
    return 0;
}
