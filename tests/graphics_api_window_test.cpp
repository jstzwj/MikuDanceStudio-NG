#include "mikudancestudio/graphics_host.hpp"
#include <X11/Xlib.h>
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_window: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc Description(std::uint32_t width, std::uint32_t height) {
    RenderTextureDesc description;
    description.width = width;
    description.height = height;
    description.format = GraphicsFormat::Rgba8Unorm;
    description.access = TextureAccess::ColorAttachment | TextureAccess::Sampled |
                          TextureAccess::CopySource;
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

bool CheckPrimary(const RenderTargetReadback& readback, unsigned char channel,
                  std::string& reason) {
    if (readback.bytes.size() < 4) {
        reason = "empty_presentation";
        return false;
    }
    const auto* pixel = readback.bytes.data() + (readback.height / 2) * readback.width * 4 +
                        (readback.width / 2) * 4;
    const unsigned char expected[4] = {
        static_cast<unsigned char>(channel == 0 ? 255 : 0),
        static_cast<unsigned char>(channel == 1 ? 255 : 0),
        static_cast<unsigned char>(channel == 2 ? 255 : 0), 255};
    for (int i = 0; i < 4; ++i)
        if (pixel[i] + 8 < expected[i] || pixel[i] > expected[i] + 8) {
            reason = "unexpected_presentation_pixel";
            return false;
        }
    return true;
}

} // namespace

int main() {
    Display* display = XOpenDisplay(nullptr);
    if (!display) {
        std::printf("graphics_api_window skipped: no X display\n");
        return 77;
    }
    const int screen = DefaultScreen(display);
    const Window window = XCreateSimpleWindow(display, RootWindow(display, screen), 0, 0, 64, 64,
                                              0, BlackPixel(display, screen),
                                              BlackPixel(display, screen));
    XMapWindow(display, window);
    XFlush(display);

    GraphicsWindowDesc desc;
    desc.system = GraphicsWindowSystem::Xcb;
    desc.handle = window;
    desc.display = reinterpret_cast<std::uintptr_t>(display);
    desc.width = 64;
    desc.height = 64;

    std::string reason;
    auto host = GraphicsHost::CreateForWindow(desc, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_window skipped: %s\n", reason.c_str());
        XDestroyWindow(display, window);
        XCloseDisplay(display);
        return 77;
    }

    auto target = Graphics::CreateRenderTexture(Description(64, 64), reason);
    CHECK(target.value != 0);
    CHECK(host->BeginFrame(reason));
    CommandBuffer clear;
    clear.SetRenderTarget(target);
    clear.ClearRenderTarget(true, false, false, Color{1, 0, 0, 1}, 1, 0);
    CHECK(Graphics::ExecuteCommandBuffer(clear));
    CHECK(Graphics::Submit());
    CHECK(host->EndFrame(reason));
    CHECK(host->Present(reason));

    RenderTargetReadback readback;
    CHECK(host->ReadPresentation(readback, reason));
    CHECK(CheckPrimary(readback, 0, reason));

    XResizeWindow(display, window, 96, 80);
    XFlush(display);
    CHECK(host->Resize(96, 80, reason));
    Graphics::Destroy(target);
    target = Graphics::CreateRenderTexture(Description(96, 80), reason);
    CHECK(target.value != 0);
    CHECK(host->BeginFrame(reason));
    CommandBuffer green;
    green.SetRenderTarget(target);
    green.ClearRenderTarget(true, false, false, Color{0, 1, 0, 1}, 1, 0);
    CHECK(Graphics::ExecuteCommandBuffer(green));
    CHECK(Graphics::Submit());
    CHECK(host->EndFrame(reason));
    CHECK(host->Present(reason));
    CHECK(host->ReadPresentation(readback, reason));
    CHECK(CheckPrimary(readback, 1, reason));

    Graphics::Destroy(target);
    XDestroyWindow(display, window);
    XCloseDisplay(display);
    std::printf("graphics_api_window passed\n");
    return 0;
}
