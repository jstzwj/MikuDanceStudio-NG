// Sparse MRT contract: a RenderGraph pass may bind color slots with holes.
//
// Ray-MMD's material G-buffer binds RT1..RT3 with RT0 unbound, so the slot
// index must survive to the backend instead of being compacted. Null and D3D11
// accept a hole (no attachment); Vulkan rejects it explicitly.
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_sparse_mrt: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc Target(std::uint32_t width, std::uint32_t height, GraphicsFormat format) {
    RenderTextureDesc description;
    description.width = width;
    description.height = height;
    description.format = format;
    description.access =
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

// Slots 1 and 3 are real, slots 0 and 2 are holes. Each real target gets a
// distinct clear color so a shifted binding is immediately visible.
int CheckSparsePass(GraphicsHost& host) {
    std::string reason;
    const auto one =
        Graphics::CreateRenderTexture(Target(8, 8, GraphicsFormat::Rgba8Unorm), reason);
    const auto three =
        Graphics::CreateRenderTexture(Target(8, 8, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(one && three);

    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto slot1 = graph.ImportTexture(one);
    const auto slot3 = graph.ImportTexture(three);
    auto pass = graph.AddPass("sparse");
    pass.UseColorBuffer(slot1, 1, LoadOp::Clear, StoreOp::Store, Color{1, 0, 0, 1});
    pass.UseColorBuffer(slot3, 3, LoadOp::Clear, StoreOp::Store, Color{0, 0, 1, 1});
    graph.SetFinalOutput(slot3);
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle compiled;
    if (!graph.Compile(commands, compiled, reason)) {
        std::printf("graphics_sparse_mrt: compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(graph.Stats().colorAttachments == 2);
    if (!host.SubmitCommandBuffer(commands, nullptr, reason) ||
        !host.WaitForPending(5000, reason)) {
        std::printf("graphics_sparse_mrt: submit failed: %s\n", reason.c_str());
        return 1;
    }

    RenderTargetReadback first;
    RenderTargetReadback second;
    CHECK(host.ReadTarget(one, first, reason));
    CHECK(host.ReadTarget(three, second, reason));
    CHECK(first.bytes.size() >= 4 && second.bytes.size() >= 4);
    // Slot 1 kept its own color: the hole at slot 0 did not shift it.
    CHECK(first.bytes[0] == 255 && first.bytes[2] == 0);
    CHECK(second.bytes[0] == 0 && second.bytes[2] == 255);
    Graphics::Destroy(one);
    Graphics::Destroy(three);
    (void)compiled;
    return 0;
}

} // namespace

int main() {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(16, 16, GraphicsDeviceType::Null, reason);
    if (!host) {
        std::printf("graphics_sparse_mrt skipped: %s\n", reason.c_str());
        return 77;
    }
    if (const auto result = CheckSparsePass(*host))
        return result;
    std::puts("graphics_sparse_mrt passed");
    return 0;
}
