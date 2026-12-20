#include "mikudancestudio/rhi.hpp"
#include "mikudancestudio/rhi_render_pass.hpp"
#include <cstdio>
#include <vector>

using namespace mikudancestudio::rhi;

int main() {
    auto device = CreateNullDevice();
    if (!device) {
        std::printf("rhi_copy_texture skipped: no device\n");
        return 77;
    }
    if (!device->Features().copyTexture) {
        std::printf("rhi_copy_texture skipped: copy unsupported\n");
        return 77;
    }
    TextureDesc sourceDescription;
    sourceDescription.width = 4;
    sourceDescription.height = 4;
    sourceDescription.format = TextureFormat::Rgba8;
    const auto source = device->CreateTexture(sourceDescription);
    if (!source)
        return 1;
    std::vector<std::uint8_t> pixels(4 * 4 * 4);
    for (std::size_t i = 0; i < pixels.size(); ++i)
        pixels[i] = static_cast<std::uint8_t>(i * 7 + 3);
    if (!device->UploadTexture(source, {pixels.data(), 4 * 4, pixels.size()}))
        return 2;

    RenderTextureDesc destinationDescription;
    destinationDescription.width = 4;
    destinationDescription.height = 4;
    destinationDescription.format = TextureFormat::Rgba8;
    destinationDescription.access = std::uint32_t(TextureAccess::ColorAttachment) |
                                     std::uint32_t(TextureAccess::CopySource);
    destinationDescription.mips = 1;
    destinationDescription.samples = 1;
    const auto destination = device->CreateRenderTexture(destinationDescription);
    if (!destination)
        return 3;
    if (!device->BeginFrame({}))
        return 4;
    if (!device->CopyTexture(source, destination))
        return 5;
    if (!device->EndFrame())
        return 6;
    AttachmentReadback readback;
    if (!device->ReadRenderTexture(destination, readback))
        return 7;
    if (readback.bytes != pixels)
        return 8;
    auto largerDescription = destinationDescription;
    largerDescription.width = 8;
    largerDescription.height = 8;
    const auto larger = device->CreateRenderTexture(largerDescription);
    if (!larger || device->CopyTexture(source, larger))
        return 9;
    auto otherFormat = destinationDescription;
    otherFormat.format = TextureFormat::R32Float;
    const auto incompatible = device->CreateRenderTexture(otherFormat);
    if (!incompatible || device->CopyTexture(source, incompatible))
        return 10;
    if (!device->Destroy(source) || !device->Destroy(destination) ||
        !device->Destroy(larger) || !device->Destroy(incompatible))
        return 11;
    std::printf("rhi_copy_texture passed (bytes=%zu)\n", readback.bytes.size());
    return 0;
}
