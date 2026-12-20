#include "mikudancestudio/graphics_host.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_phase4_capability: line %d: %s\n", line, what);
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
    CommandBuffer empty;
    CHECK(empty.Validate(reason));
    const auto uninitialized =
        Graphics::ExecuteCommandBufferAsync(empty, ComputeQueueType::Default);
    CHECK(!uninitialized);
    CHECK(uninitialized.reason == "graphics_not_initialized");
    CHECK(!Graphics::CreateBuffer(BufferDesc{BufferUsage::Constant, 64}, {}, reason));
    CHECK(reason == "graphics_not_initialized");

    auto host = GraphicsHost::CreateOffscreen(32, 32, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_phase4_capability skipped: %s\n", reason.c_str());
        return 77;
    }

    const auto before = Graphics::ExecuteCommandBufferAsync(empty, ComputeQueueType::Default);
    CHECK(!before);
    CHECK(before.reason == "empty_frame" || before.reason == "async_compute_not_supported" ||
          before.reason == "async_compute_not_implemented");
    const auto buffer = Graphics::CreateBuffer(BufferDesc{BufferUsage::Structured, 64}, {}, reason);
    if (buffer)
        Graphics::Destroy(buffer);
    else
        CHECK(reason == "buffer_creation_not_supported");

    // Capability reporting must not claim features the backend does not expose.
    const auto& info = Graphics::Info();
    if (!info.features.asyncCompute)
        CHECK(before.reason == "async_compute_not_supported");

    std::puts("graphics_phase4_capability passed");
    return 0;
}
