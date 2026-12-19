#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/program.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include <cstdio>
#include <cstdint>
using namespace mikudancestudio::graphics;
namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_null_smoke: line %d: %s\n", line, what);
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
    auto host = GraphicsHost::CreateOffscreen(32, 32, GraphicsDeviceType::Null, reason);
    if (!host) {
        std::printf("graphics_null_smoke skipped: %s\n", reason.c_str());
        return 77;
    }
    CHECK(Graphics::Info().deviceType == GraphicsDeviceType::Null);
    auto target = Graphics::CreateRenderTexture(
        RenderTextureDesc{16, 16, GraphicsFormat::Rgba8Unorm,
                          TextureAccess::ColorAttachment | TextureAccess::Sampled |
                              TextureAccess::CopySource},
        reason);
    CHECK(target);
    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto targetHandle = graph.ImportTexture(target);
    auto clear = graph.AddPass("clear");
    clear.UseColorBuffer(targetHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0.25f, 0.5f, 1, 1});
    graph.SetFinalOutput(targetHandle);
    CHECK(graph.End(reason));
    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    CHECK(graph.Compile(commands, finalTarget, reason));
    if (!host->SubmitCommandBuffer(commands, nullptr, reason)) {
        std::printf("graphics_null_smoke submit failed: %s\n", reason.c_str());
        return 1;
    }

    const std::uint32_t initial[4] = {11, 22, 33, 44};
    const auto buffer = Graphics::CreateBuffer(BufferDesc{BufferUsage::Structured, sizeof initial},
                                               ByteView{initial, sizeof initial}, reason);
    CHECK(buffer);
    std::uint32_t words[4] = {0x07230203, 0, 0, 0};
    ComputeProgramDesc compute;
    compute.name = "null_contract";
    compute.spirv.assign(reinterpret_cast<const std::uint8_t*>(words),
                         reinterpret_cast<const std::uint8_t*>(words) + sizeof words);
    compute.bindings.push_back({ShaderBindingKind::StorageBuffer, 0, 4, 0, {}});
    const auto program = Graphics::CreateComputeProgram(compute, reason);
    CHECK(program);
    const ComputeBufferBinding binding{0, buffer};
    CHECK(Graphics::DispatchCompute(program, &binding, 1, 1, 1, 1));
    std::uint32_t output[4]{};
    CHECK(Graphics::ReadBuffer(buffer, output, sizeof output, reason));
    for (unsigned i = 0; i < 4; ++i)
        CHECK(output[i] == initial[i]);

    ComputeFence fence;
    const auto async = Graphics::DispatchComputeAsync(
        program, ComputeBindings{{binding}, {}, {}, {}}, 1, 1, 1, fence);
    if (!async) {
        std::printf("graphics_null_smoke async failed: %s\n", async.reason.c_str());
        return 1;
    }
    CHECK(fence.Wait(0));
    CHECK(Graphics::ReadBuffer(buffer, output, sizeof output, reason));
    for (unsigned i = 0; i < 4; ++i)
        CHECK(output[i] == initial[i]);
    Graphics::Destroy(program);
    Graphics::Destroy(buffer);
    std::puts("graphics_null_smoke passed");
    Graphics::Destroy(target);
    return 0;
}
