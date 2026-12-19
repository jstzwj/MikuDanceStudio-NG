#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include "mikudancestudio/rhi_scene_renderer.hpp"
#include <cstdio>
#include <cstring>
#include <string>

using namespace mikudancestudio::graphics;
namespace rhi = mikudancestudio::rhi;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_draw_ab: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc PublicTarget() {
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

rhi::RenderTextureDesc NativeTarget() {
    rhi::RenderTextureDesc description;
    description.width = 64;
    description.height = 64;
    description.format = rhi::TextureFormat::Rgba8;
    description.access = std::uint32_t(rhi::TextureAccess::ColorAttachment) |
                         std::uint32_t(rhi::TextureAccess::Sampled) |
                         std::uint32_t(rhi::TextureAccess::CopySource);
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

void Triangle(std::uint8_t (&bytes)[3 * 16]) {
    const float positions[3][3] = {{-1, -1, 0}, {3, -1, 0}, {-1, 3, 0}};
    for (int i = 0; i < 3; ++i) {
        std::memcpy(bytes + i * 16, positions[i], sizeof(positions[i]));
        bytes[i * 16 + 12] = 255;
        bytes[i * 16 + 15] = 255;
    }
}

rhi::RenderFrame NativeFrame(const std::uint8_t (&bytes)[3 * 16]) {
    rhi::RenderFrame frame;
    frame.targets.push_back({1, NativeTarget(), std::nullopt});

    rhi::FramePass pass;
    pass.name = "graphics_target";
    rhi::FrameAttachment attachment;
    attachment.target = 1;
    attachment.load = rhi::AttachmentLoad::Clear;
    attachment.store = rhi::AttachmentStore::Store;
    attachment.clear = {0, 0, 0, 1};
    pass.colors.push_back(attachment);

    rhi::ModelReplayResource vertices;
    vertices.key = {100, 1};
    vertices.kind = rhi::ReplayResourceKind::Vertices;
    vertices.vertexLayout = rhi::VertexLayout::PositionColor;
    vertices.bytes = rhi::SnapshotBytes::CopySealed(bytes, sizeof(bytes));
    frame.resources.push_back(vertices);

    rhi::ModelReplayDraw draw;
    draw.vertices = vertices.key;
    draw.indexed = false;
    draw.firstVertex = 0;
    draw.drawVertexCount = 3;
    draw.pipeline.vertexLayout = rhi::VertexLayout::PositionColor;
    draw.pipeline.raster.depthTest = false;
    draw.pipeline.raster.depthWrite = false;
    draw.pipeline.raster.alphaBlend = false;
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
    pass.draws.push_back(draw);
    frame.passes.push_back(pass);
    frame.finalColor = 1;
    return frame;
}

} // namespace

int main() {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_draw_ab skipped: %s\n", reason.c_str());
        return 77;
    }
    const auto target = Graphics::CreateRenderTexture(PublicTarget(), reason);
    CHECK(target.value != 0);
    std::uint8_t bytes[3 * 16]{};
    Triangle(bytes);
    MeshDesc meshDescription;
    meshDescription.layout = VertexLayout::PositionColor;
    meshDescription.vertices = {bytes, sizeof(bytes)};
    const auto mesh = Graphics::CreateMesh(meshDescription, reason);
    CHECK(mesh.value != 0);
    MaterialDesc materialDescription;
    materialDescription.raster.depthTest = false;
    materialDescription.raster.depthWrite = false;
    materialDescription.raster.alphaBlend = false;
    materialDescription.raster.cull = CullMode::None;
    const auto material = Graphics::CreateMaterial(materialDescription, reason);
    CHECK(material.value != 0);

    CHECK(host->BeginFrame(reason));
    CommandBuffer commands;
    commands.SetRenderTarget(target);
    commands.SetViewport(Viewport{0, 0, 64, 64, 0, 1});
    commands.DrawMesh(mesh, Matrix4x4{}, material);
    CHECK(Graphics::ExecuteCommandBuffer(commands));
    CHECK(Graphics::Submit());
    CHECK(host->EndFrame(reason));
    RenderTargetReadback publicReadback;
    CHECK(host->ReadTarget(target, publicReadback, reason));

    rhi::BackendOptions options;
    options.backend = rhi::Backend::Vulkan;
    auto native = rhi::CreateOffscreenBackendDevice(64, 64, options);
    if (!native) {
        std::printf("graphics_api_draw_ab skipped: native unavailable\n");
        return 77;
    }
    rhi::SceneRenderer renderer(*native.device);
    auto frame = NativeFrame(bytes);
    rhi::PreparedModelFrame prepared;
    CHECK(renderer.Prepare(1, frame, prepared, rhi::FrameOutput::Offscreen).success);
    rhi::CompletionToken token;
    CHECK(renderer.Submit(prepared, token).success);
    CHECK(native.device->WaitCompletion(token, 5000));
    CHECK(renderer.Collect());
    rhi::AttachmentReadback nativeReadback;
    CHECK(renderer.ReadTarget(1, 1, nativeReadback));

    CHECK(publicReadback.bytes == nativeReadback.bytes);
    std::printf("graphics_api_draw_ab passed (bytes=%zu)\n", publicReadback.bytes.size());
    return 0;
}
