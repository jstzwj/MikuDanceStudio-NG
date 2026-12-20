#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_post_process.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include <cstdio>
#include <cstring>
#include <string>

using namespace mikudancestudio::graphics;
namespace rhi = mikudancestudio::rhi;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_multipass_ab: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc ColorDesc() {
    RenderTextureDesc d;
    d.width = 64;
    d.height = 64;
    d.format = GraphicsFormat::Rgba8Unorm;
    d.access = TextureAccess::ColorAttachment | TextureAccess::Sampled |
               TextureAccess::CopySource;
    d.mips = 1;
    d.layers = 1;
    d.samples = 1;
    return d;
}

RenderTextureDesc DepthDesc() {
    RenderTextureDesc d;
    d.width = 64;
    d.height = 64;
    d.format = GraphicsFormat::Depth32FloatStencil8;
    d.access = std::uint32_t(TextureAccess::DepthStencilAttachment);
    d.mips = 1;
    d.layers = 1;
    d.samples = 1;
    return d;
}

rhi::RenderTextureDesc NativeColor() {
    rhi::RenderTextureDesc d;
    d.width = 64;
    d.height = 64;
    d.format = rhi::TextureFormat::Rgba8;
    d.access = std::uint32_t(rhi::TextureAccess::ColorAttachment) |
               std::uint32_t(rhi::TextureAccess::Sampled) |
               std::uint32_t(rhi::TextureAccess::CopySource);
    return d;
}

rhi::RenderTextureDesc NativeDepth() {
    rhi::RenderTextureDesc d;
    d.width = 64;
    d.height = 64;
    d.format = rhi::TextureFormat::DepthStencil;
    d.access = std::uint32_t(rhi::TextureAccess::DepthStencilAttachment);
    return d;
}

void Triangle(std::uint8_t (&bytes)[3 * 16], std::uint8_t r, std::uint8_t g, std::uint8_t b,
              std::uint8_t a) {
    const float positions[3][3] = {{-1, -1, 0}, {3, -1, 0}, {-1, 3, 0}};
    for (int i = 0; i < 3; ++i) {
        std::memcpy(bytes + i * 16, positions[i], sizeof(positions[i]));
        bytes[i * 16 + 12] = r;
        bytes[i * 16 + 13] = g;
        bytes[i * 16 + 14] = b;
        bytes[i * 16 + 15] = a;
    }
}

rhi::ModelReplayDraw NativeDraw(rhi::ReplayResourceKey vertices, bool blend) {
    rhi::ModelReplayDraw draw;
    draw.vertices = vertices;
    draw.indexed = false;
    draw.firstVertex = 0;
    draw.drawVertexCount = 3;
    draw.pipeline.vertexLayout = rhi::VertexLayout::PositionColor;
    draw.pipeline.raster.depthTest = true;
    draw.pipeline.raster.depthWrite = true;
    draw.pipeline.raster.alphaBlend = blend;
    draw.pipeline.raster.cull = rhi::BatchCull::None;
    draw.pipeline.viewport = rhi::ModelViewport{0, 0, 64, 64, 0, 1};
    constexpr std::array<float, 16> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    draw.pipeline.shader.world = identity;
    draw.pipeline.shader.view = identity;
    draw.pipeline.shader.projection = identity;
    draw.pipeline.shader.normalView = identity;
    draw.pipeline.shader.diffuse = {1, 1, 1, 1};
    draw.pipeline.shader.nativeDiffuse = {1, 1, 1, 1};
    draw.pipeline.shader.colorVertex = true;
    draw.pipeline.shader.lighting = false;
    draw.pipeline.topology = rhi::PrimitiveTopology::TriangleList;
    return draw;
}

rhi::RenderFrame NativeFrame(const std::uint8_t (&red)[3 * 16],
                             const std::uint8_t (&green)[3 * 16]) {
    rhi::RenderFrame frame;
    frame.targets.push_back({1, NativeColor(), std::nullopt});
    frame.targets.push_back({2, NativeColor(), std::nullopt});
    frame.targets.push_back({3, NativeDepth(), std::nullopt});

    rhi::ModelReplayResource rv;
    rv.key = {100, 1};
    rv.kind = rhi::ReplayResourceKind::Vertices;
    rv.vertexLayout = rhi::VertexLayout::PositionColor;
    rv.bytes = rhi::SnapshotBytes::CopySealed(red, sizeof(red));
    frame.resources.push_back(rv);
    rhi::ModelReplayResource gv = rv;
    gv.key = {101, 1};
    gv.bytes = rhi::SnapshotBytes::CopySealed(green, sizeof(green));
    frame.resources.push_back(gv);

    rhi::FramePass first;
    first.name = "graphics_target";
    rhi::FrameAttachment color;
    color.target = 1;
    color.load = rhi::AttachmentLoad::Clear;
    color.store = rhi::AttachmentStore::Store;
    color.clear = {0, 0, 0, 1};
    first.colors.push_back(color);
    rhi::FrameAttachment depth;
    depth.target = 3;
    depth.load = rhi::AttachmentLoad::Clear;
    depth.store = rhi::AttachmentStore::Store;
    depth.clearDepth = 1;
    first.depthStencil = depth;
    first.draws.push_back(NativeDraw(rv.key, false));
    first.draws.push_back(NativeDraw(gv.key, true));
    frame.passes.push_back(first);
    frame.finalColor = 1;

    if (!rhi::AppendPostProcess(frame, 1, 2, 64, 64, {rhi::PostProcessMode::Copy}))
        return {};
    return frame;
}

} // namespace

int main() {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_multipass_ab skipped: %s\n", reason.c_str());
        return 77;
    }
    const auto first = Graphics::CreateRenderTexture(ColorDesc(), reason);
    const auto second = Graphics::CreateRenderTexture(ColorDesc(), reason);
    const auto depth = Graphics::CreateRenderTexture(DepthDesc(), reason);
    CHECK(first.value == 1 && second.value == 2 && depth.value == 3);

    std::uint8_t red[3 * 16]{};
    std::uint8_t green[3 * 16]{};
    Triangle(red, 255, 0, 0, 255);
    Triangle(green, 0, 255, 0, 128);
    MeshDesc redMeshDesc;
    redMeshDesc.layout = VertexLayout::PositionColor;
    redMeshDesc.vertices = {red, sizeof(red)};
    const auto redMesh = Graphics::CreateMesh(redMeshDesc, reason);
    MeshDesc greenMeshDesc = redMeshDesc;
    greenMeshDesc.vertices = {green, sizeof(green)};
    const auto greenMesh = Graphics::CreateMesh(greenMeshDesc, reason);
    CHECK(redMesh.value != 0 && greenMesh.value != 0);

    MaterialDesc opaque;
    opaque.raster.depthTest = true;
    opaque.raster.depthWrite = true;
    opaque.raster.alphaBlend = false;
    opaque.raster.cull = CullMode::None;
    const auto opaqueMaterial = Graphics::CreateMaterial(opaque, reason);
    MaterialDesc transparent = opaque;
    transparent.raster.alphaBlend = true;
    const auto transparentMaterial = Graphics::CreateMaterial(transparent, reason);
    CHECK(opaqueMaterial.value != 0 && transparentMaterial.value != 0);

    CHECK(host->BeginFrame(reason));
    CommandBuffer commands;
    commands.SetRenderTarget(first, depth);
    commands.ClearRenderTarget(true, true, false, Color{0, 0, 0, 1}, 1, 0);
    commands.SetViewport(Viewport{0, 0, 64, 64, 0, 1});
    commands.DrawMesh(redMesh, Matrix4x4{}, opaqueMaterial);
    commands.DrawMesh(greenMesh, Matrix4x4{}, transparentMaterial);
    commands.Blit(first, second);
    CHECK(Graphics::ExecuteCommandBuffer(commands));
    CHECK(Graphics::Submit());
    CHECK(host->EndFrame(reason));
    RenderTargetReadback publicReadback;
    CHECK(host->ReadTarget(second, publicReadback, reason));

    rhi::BackendOptions options;
    options.backend = rhi::Backend::Vulkan;
    auto native = rhi::CreateOffscreenBackendDevice(64, 64, options);
    if (!native) {
        std::printf("graphics_api_multipass_ab skipped: native unavailable\n");
        return 77;
    }
    rhi::SceneRenderer renderer(*native.device);
    auto frame = NativeFrame(red, green);
    rhi::PreparedModelFrame prepared;
    CHECK(renderer.Prepare(1, frame, prepared, rhi::FrameOutput::Offscreen).success);
    rhi::CompletionToken token;
    CHECK(renderer.Submit(prepared, token).success);
    CHECK(native.device->WaitCompletion(token, 5000));
    CHECK(renderer.Collect());
    rhi::AttachmentReadback nativeReadback;
    CHECK(renderer.ReadTarget(1, 2, nativeReadback));
    CHECK(publicReadback.bytes == nativeReadback.bytes);
    std::printf("graphics_api_multipass_ab passed (bytes=%zu)\n", publicReadback.bytes.size());
    return 0;
}
