#include "command_buffer_internal.hpp"
#include "graphics_context.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::graphics::detail;
namespace rhi = mikudancestudio::rhi;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_gpu: line %d: %s\n", line, what);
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

bool AddTextures(GraphicsContext& context) {
    std::string reason;
    return context.Registry().AddRenderTexture(RenderTextureHandle{1}, Description(), reason) &&
           context.Registry().AddRenderTexture(RenderTextureHandle{2}, Description(), reason);
}

bool CheckRed(const rhi::AttachmentReadback& readback, std::string& reason) {
    if (readback.bytes.size() < 4 || readback.description.width != 64 ||
        readback.description.height != 64 ||
        readback.description.format != rhi::TextureFormat::Rgba8) {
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

int TestClear(GraphicsContext& context) {
    CommandBuffer buffer;
    buffer.SetRenderTarget(RenderTextureHandle{1});
    buffer.ClearRenderTarget(true, false, false, Color{1, 0, 0, 1}, 1, 0);
    FrameCommandStream stream;
    stream.buffers.push_back(CommandBufferAccess::Capture(buffer));

    std::string reason;
    rhi::CompletionToken token;
    CHECK(context.Submit(stream, token, reason));
    CHECK(context.WaitAndCollect(token, 5000, reason));
    rhi::AttachmentReadback readback;
    CHECK(context.ReadTarget(1, RenderTextureHandle{1}, readback, reason));
    CHECK(CheckRed(readback, reason));
    return 0;
}

int TestBlit(GraphicsContext& context) {
    CommandBuffer buffer;
    buffer.SetRenderTarget(RenderTextureHandle{1});
    buffer.ClearRenderTarget(true, false, false, Color{1, 0, 0, 1}, 1, 0);
    buffer.Blit(RenderTextureHandle{1}, RenderTextureHandle{2});
    FrameCommandStream stream;
    stream.buffers.push_back(CommandBufferAccess::Capture(buffer));

    std::string reason;
    rhi::CompletionToken token;
    CHECK(context.Submit(stream, token, reason));
    CHECK(context.WaitAndCollect(token, 5000, reason));
    rhi::AttachmentReadback readback;
    CHECK(context.ReadTarget(1, RenderTextureHandle{2}, readback, reason));
    CHECK(CheckRed(readback, reason));
    return 0;
}

} // namespace

int main() {
    std::string reason;
    auto context = GraphicsContext::CreateOffscreen(rhi::Backend::Vulkan, 64, 64, reason);
    if (!context) {
        std::printf("graphics_api_gpu skipped: %s\n", reason.c_str());
        return 77;
    }
    if (!AddTextures(*context)) {
        std::printf("graphics_api_gpu skipped: registry setup\n");
        return 77;
    }
    if (const int code = TestClear(*context))
        return code;
    if (const int code = TestBlit(*context))
        return code;
    std::printf("graphics_api_gpu passed\n");
    return 0;
}
