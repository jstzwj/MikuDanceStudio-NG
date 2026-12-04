#include "command_buffer_internal.hpp"
#include "frame_compiler.hpp"
#include "resource_registry.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"
#include <cstdio>
#include <cstring>
#include <string>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::graphics::detail;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_frame: line %d: %s\n", line, what);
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

bool AddTextures(ResourceRegistry& registry) {
    std::string reason;
    return registry.AddRenderTexture(RenderTextureHandle{1}, Description(), reason) &&
           registry.AddRenderTexture(RenderTextureHandle{2}, Description(), reason);
}

FrameCommandStream Stream(const CommandBuffer& buffer) {
    FrameCommandStream stream;
    stream.buffers.push_back(CommandBufferAccess::Capture(buffer));
    return stream;
}

int TestClearOnly() {
    ResourceRegistry registry;
    CHECK(AddTextures(registry));

    CommandBuffer buffer;
    buffer.SetRenderTarget(RenderTextureHandle{1});
    buffer.ClearRenderTarget(true, false, false, Color{1, 0, 0, 1}, 1, 0);

    const auto stream = Stream(buffer);
    CompiledFrame compiled;
    std::string reason;
    CHECK(CompileFrame(stream, registry, compiled, reason));
    CHECK(compiled.frame.targets.size() == 1);
    CHECK(compiled.frame.passes.size() == 1);
    CHECK(compiled.frame.finalColor == 1);
    const auto validation = mikudancestudio::rhi::ValidateRenderFrame(compiled.frame);
    CHECK(validation.success);
    return 0;
}

int TestCopyPass() {
    ResourceRegistry registry;
    CHECK(AddTextures(registry));

    CommandBuffer buffer;
    buffer.SetRenderTarget(RenderTextureHandle{1});
    buffer.ClearRenderTarget(true, false, false, Color{0, 1, 0, 1}, 1, 0);
    buffer.Blit(RenderTextureHandle{1}, RenderTextureHandle{2});

    std::string reason;
    CHECK(buffer.Validate(reason));
    const auto stream = Stream(buffer);
    CompiledFrame compiled;
    CHECK(CompileFrame(stream, registry, compiled, reason));
    CHECK(compiled.frame.passes.size() == 2);
    CHECK(compiled.frame.finalColor == 2);
    const auto validation = mikudancestudio::rhi::ValidateRenderFrame(compiled.frame);
    CHECK(validation.success);
    return 0;
}

int TestTemporaryTarget() {
    ResourceRegistry registry;
    CHECK(AddTextures(registry));

    CommandBuffer buffer;
    const auto temporary = buffer.GetTemporaryRT(Description());
    buffer.SetRenderTarget(temporary);
    buffer.ClearRenderTarget(true, false, false, Color{0, 0, 1, 1}, 1, 0);
    buffer.Blit(temporary, RenderTextureHandle{2});

    const auto stream = Stream(buffer);
    CompiledFrame compiled;
    std::string reason;
    CHECK(CompileFrame(stream, registry, compiled, reason));
    CHECK(compiled.frame.targets.size() == 2);
    CHECK(compiled.frame.passes.size() == 2);
    CHECK(compiled.frame.finalColor == 2);
    const auto validation = mikudancestudio::rhi::ValidateRenderFrame(compiled.frame);
    CHECK(validation.success);
    return 0;
}

int TestDrawMesh() {
    ResourceRegistry registry;
    CHECK(AddTextures(registry));

    // PositionColor is float3 + RGBA8 (16 bytes).
    std::uint8_t bytes[3 * 16]{};
    const float positions[3][3] = {{-1, -1, 0}, {3, -1, 0}, {-1, 3, 0}};
    for (int i = 0; i < 3; ++i) {
        std::memcpy(bytes + i * 16, positions[i], sizeof(positions[i]));
        bytes[i * 16 + 12] = 255;
        bytes[i * 16 + 15] = 255;
    }
    MeshDesc meshDesc;
    meshDesc.layout = VertexLayout::PositionColor;
    meshDesc.vertices = {bytes, sizeof(bytes)};
    std::string reason;
    const auto mesh = MeshHandle{100};
    CHECK(registry.AddMesh(mesh, meshDesc, reason));

    MaterialDesc materialDesc;
    materialDesc.raster.depthTest = false;
    materialDesc.raster.depthWrite = false;
    materialDesc.raster.alphaBlend = false;
    materialDesc.raster.cull = CullMode::None;
    const auto material = MaterialHandle{101};
    CHECK(registry.AddMaterial(material, materialDesc, reason));

    CommandBuffer draw;
    draw.SetRenderTarget(RenderTextureHandle{1});
    draw.SetViewport(Viewport{0, 0, 64, 64, 0, 1});
    draw.DrawMesh(mesh, Matrix4x4{}, material);
    CompiledFrame compiled;
    const bool drawCompiled = CompileFrame(Stream(draw), registry, compiled, reason);
    if (!drawCompiled)
        std::printf("draw compile reason: %s\n", reason.c_str());
    CHECK(drawCompiled);
    CHECK(compiled.frame.passes.size() == 1);
    CHECK(compiled.frame.passes[0].draws.size() == 1);
    CHECK(compiled.frame.resources.size() == 1);
    const auto validation = mikudancestudio::rhi::ValidateRenderFrame(compiled.frame);
    CHECK(validation.success);
    return 0;
}

int TestUnsupportedCommands() {
    ResourceRegistry registry;
    CHECK(AddTextures(registry));

    CompiledFrame compiled;
    std::string reason;

    CommandBuffer unknown;
    unknown.SetRenderTarget(RenderTextureHandle{99});
    unknown.ClearRenderTarget(true, false, false, Color{0, 0, 0, 1}, 1, 0);
    CHECK(!CompileFrame(Stream(unknown), registry, compiled, reason));
    CHECK(reason == "unknown_render_texture");

    CommandBuffer copy;
    copy.SetRenderTarget(RenderTextureHandle{1});
    copy.CopyTexture(TextureHandle{2}, RenderTextureHandle{2});
    CHECK(!CompileFrame(Stream(copy), registry, compiled, reason));
    CHECK(reason == "copy_texture_not_implemented");
    return 0;
}

} // namespace

int main() {
    if (const int code = TestClearOnly())
        return code;
    if (const int code = TestCopyPass())
        return code;
    if (const int code = TestTemporaryTarget())
        return code;
    if (const int code = TestDrawMesh())
        return code;
    if (const int code = TestUnsupportedCommands())
        return code;
    std::printf("graphics_api_frame passed\n");
    return 0;
}
