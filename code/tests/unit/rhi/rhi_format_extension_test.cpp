// Format extension coverage for Ray-MMD targets: A8L8 (Rg8Unorm) and R16F.
//
// Runs on the Null backend: capability query, render-target clear + readback
// byte layout, texture upload, and use as a sampled intermediate inside a
// RenderGraph. GPU backends are exercised by the same code paths through their
// own format maps; this test pins the contract and the CPU-visible semantics.
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include <cstdio>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("rhi_format_extension: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc TargetDesc(std::uint32_t width, std::uint32_t height, GraphicsFormat format) {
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

int CheckCapabilities(GraphicsHost& host) {
    const auto& info = host.Info();
    for (const auto format : {GraphicsFormat::Rg8Unorm, GraphicsFormat::R16Float}) {
        const auto render = info.QueryFormat(format, FormatUsage::Render);
        const auto sample = info.QueryFormat(format, FormatUsage::Sample);
        const auto readback = info.QueryFormat(format, FormatUsage::Readback);
        CHECK(render.known && render.render);
        CHECK(sample.known && sample.sample);
        CHECK(readback.known && readback.readback);
        CHECK(info.QueryMsaaSamples(format) >= 1);
    }
    return 0;
}

int CheckClearAndReadback(GraphicsHost& host, GraphicsFormat format, std::uint32_t bytesPerPixel,
                          Color clear) {
    std::string reason;
    const auto target = Graphics::CreateRenderTexture(TargetDesc(8, 4, format), reason);
    if (!target) {
        std::printf("rhi_format_extension: target create failed: %s\n", reason.c_str());
        return 1;
    }
    // A raw command frame takes its final color from the last target set, and
    // that target must stay RGBA8. Close the frame on an RGBA8 scratch target,
    // exactly like Ray's tone-map/backbuffer tail.
    const auto scratch =
        Graphics::CreateRenderTexture(TargetDesc(8, 4, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(scratch);
    CommandBuffer commands;
    RenderTargetBinding binding;
    binding.texture = target;
    binding.load = LoadOp::Clear;
    binding.store = StoreOp::Store;
    binding.clear = clear;
    commands.SetRenderTargets(&binding, 1, nullptr);
    RenderTargetBinding tail;
    tail.texture = scratch;
    tail.load = LoadOp::Clear;
    tail.store = StoreOp::Store;
    tail.clear = Color{0, 0, 0, 1};
    commands.SetRenderTargets(&tail, 1, nullptr);

    if (!host.SubmitCommandBuffer(commands, nullptr, reason) ||
        !host.WaitForPending(5000, reason)) {
        std::printf("rhi_format_extension: clear submit failed: %s\n", reason.c_str());
        return 1;
    }
    RenderTargetReadback readback;
    if (!host.ReadTarget(target, readback, reason)) {
        std::printf("rhi_format_extension: readback failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(readback.format == format);
    CHECK(readback.width == 8 && readback.height == 4);
    CHECK(readback.bytes.size() == std::size_t(8) * 4 * bytesPerPixel);
    if (format == GraphicsFormat::Rg8Unorm) {
        // Two-channel UNORM: red 1.0 -> 255, green 0.5 -> round(127.5) = 128.
        CHECK(readback.bytes[0] == 255 && readback.bytes[1] == 128);
        CHECK(readback.bytes[2 * 7] == 255 && readback.bytes[2 * 7 + 1] == 128);
    } else {
        // R16F: IEEE binary16 of 0.5 is 0x3800, little endian 0x00 0x38.
        CHECK(readback.bytes[0] == 0x00 && readback.bytes[1] == 0x38);
        CHECK(readback.bytes[2 * 7] == 0x00 && readback.bytes[2 * 7 + 1] == 0x38);
    }
    Graphics::Destroy(scratch);
    Graphics::Destroy(target);
    return 0;
}

int CheckUpload(GraphicsHost& host, GraphicsFormat format, std::uint32_t bytesPerPixel) {
    (void)host;
    std::string reason;
    TextureDesc description;
    description.width = 4;
    description.height = 2;
    description.format = format;
    description.mips = TextureMipPolicy::SingleLevel;
    std::vector<std::uint8_t> pixels(std::size_t(4) * 2 * bytesPerPixel, 0x3C);
    const auto texture =
        Graphics::CreateTexture(description, ByteView{pixels.data(), pixels.size()}, reason);
    if (!texture) {
        std::printf("rhi_format_extension: upload rejected: %s\n", reason.c_str());
        return 1;
    }
    Graphics::Destroy(texture);
    return 0;
}

int CheckGraphUsage(GraphicsHost& host, GraphicsFormat format) {
    std::string reason;
    const auto intermediate = Graphics::CreateRenderTexture(TargetDesc(32, 32, format), reason);
    const auto finalTarget =
        Graphics::CreateRenderTexture(TargetDesc(32, 32, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(intermediate && finalTarget);

    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto source = graph.ImportTexture(intermediate);
    const auto output = graph.ImportTexture(finalTarget);
    auto write = graph.AddPass("write");
    write.UseColorBuffer(source, 0, LoadOp::Clear, StoreOp::Store, Color{0.25f, 0.5f, 0, 1});
    auto composite = graph.AddPass("composite");
    composite.ReadTexture(source);
    composite.UseColorBuffer(output, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    composite.SetRenderFunc([source](RenderGraphContext& context) {
        // Sampling an extended format must reach the pass as a real sampled
        // dependency, not only as a graph-level ReadTexture.
        context.Commands().SetTexture(0, context.ResolveSampled(source));
    });
    graph.SetFinalOutput(output);
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle compiled;
    if (!graph.Compile(commands, compiled, reason)) {
        std::printf("rhi_format_extension: graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(graph.Stats().compiledPasses == 2);
    if (!host.SubmitCommandBuffer(commands, nullptr, reason) ||
        !host.WaitForPending(5000, reason)) {
        std::printf("rhi_format_extension: graph submit failed: %s\n", reason.c_str());
        return 1;
    }
    Graphics::Destroy(intermediate);
    Graphics::Destroy(finalTarget);
    return 0;
}

} // namespace

namespace {

// The Null device accepts one offscreen submission per device instance (its
// `ready_` flag is only cleared by Present, which offscreen frames never call),
// so every submitted frame gets a fresh host. Recorded separately as a known
// Null limitation rather than changing device semantics here.
template <typename Fn> int WithNullHost(Fn&& body) {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(32, 32, GraphicsDeviceType::Null, reason);
    if (!host) {
        std::printf("rhi_format_extension skipped: %s\n", reason.c_str());
        return 77;
    }
    return body(*host);
}

} // namespace

int main() {
    for (const auto format : {GraphicsFormat::Rg8Unorm, GraphicsFormat::R16Float}) {
        if (const auto result = WithNullHost([&](GraphicsHost& host) {
                if (const auto caps = CheckCapabilities(host))
                    return caps;
                const Color clear = format == GraphicsFormat::Rg8Unorm
                                        ? Color{1.0f, 0.5f, 0.0f, 1.0f}
                                        : Color{0.5f, 0.0f, 0.0f, 1.0f};
                return CheckClearAndReadback(host, format, 2, clear);
            }))
            return result;
        if (const auto result =
                WithNullHost([&](GraphicsHost& host) { return CheckUpload(host, format, 2); }))
            return result;
        if (const auto result =
                WithNullHost([&](GraphicsHost& host) { return CheckGraphUsage(host, format); }))
            return result;
    }
    std::puts("rhi_format_extension passed");
    return 0;
}
