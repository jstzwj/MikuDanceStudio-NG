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
    std::printf("graphics_api_srgb_ab: line %d: %s\n", line, what);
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

struct Geometry {
    std::uint8_t vertices[3 * 32]{};
    std::uint16_t indices[3] = {0, 1, 2};
    std::uint8_t pixels[2 * 2 * 4] = {64, 128, 255, 255, 255, 0, 0, 255,
                                      0, 255, 0, 255, 255, 255, 255, 255};
    Geometry() {
        const float positions[3][3] = {{-1, -1, 0}, {3, -1, 0}, {-1, 3, 0}};
        const float uvs[3][2] = {{0, 1}, {2, 1}, {0, -1}};
        for (int i = 0; i < 3; ++i) {
            std::memcpy(vertices + i * 32, positions[i], sizeof(positions[i]));
            std::memcpy(vertices + i * 32 + 24, uvs[i], sizeof(uvs[i]));
        }
    }
};

rhi::RenderFrame NativeFrame(const Geometry& g) {
    rhi::RenderFrame frame;
    frame.targets.push_back({1, NativeColor(), std::nullopt});
    rhi::FramePass pass;
    pass.name = "graphics_target";
    rhi::FrameAttachment color;
    color.target = 1;
    color.load = rhi::AttachmentLoad::Clear;
    color.store = rhi::AttachmentStore::Store;
    color.clear = {0, 0, 0, 1};
    pass.colors.push_back(color);

    rhi::ModelReplayResource vertices;
    vertices.key = {100, 1};
    vertices.kind = rhi::ReplayResourceKind::Vertices;
    vertices.vertexLayout = rhi::VertexLayout::PositionNormalUv;
    vertices.bytes = rhi::SnapshotBytes::CopySealed(g.vertices, sizeof(g.vertices));
    frame.resources.push_back(vertices);
    rhi::ModelReplayResource indices;
    indices.key = {101, 1};
    indices.kind = rhi::ReplayResourceKind::Indices;
    indices.vertexLayout = rhi::VertexLayout::PositionNormalUv;
    indices.indexFormat = rhi::IndexFormat::UInt16;
    indices.bytes = rhi::SnapshotBytes::CopySealed(g.indices, sizeof(g.indices));
    frame.resources.push_back(indices);
    rhi::ModelReplayResource texture;
    texture.key = {102, 1};
    texture.kind = rhi::ReplayResourceKind::Texture;
    texture.texture.srgb = true;
    rhi::RgbaImage image;
    image.width = 2;
    image.height = 2;
    image.pixels = rhi::SnapshotBytes::CopySealed(g.pixels, sizeof(g.pixels));
    texture.texture.levels.push_back(std::move(image));
    frame.resources.push_back(texture);

    rhi::ModelReplayDraw draw;
    draw.vertices = vertices.key;
    draw.indices = indices.key;
    draw.indexed = true;
    draw.indexCount = 3;
    draw.vertexCount = 3;
    draw.textures[0] = texture.key;
    draw.pipeline.vertexLayout = rhi::VertexLayout::PositionNormalUv;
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
    draw.pipeline.shader.lighting = false;
    draw.pipeline.shader.textureTransforms[0] = identity;
    draw.pipeline.shader.srgbSample[0] = true;
    auto& stage = draw.pipeline.shader.layout.stages[0];
    stage.role = rhi::MaterialTextureRole::Base;
    stage.color = rhi::MaterialCombine::Modulate;
    stage.colorArg2 = rhi::MaterialColorSource::LitDiffuse;
    auto& sampler = draw.pipeline.shader.samplers[0];
    sampler.min = sampler.mag = rhi::SamplerFilter::Point;
    sampler.mip = rhi::SamplerFilter::Point;
    sampler.maxAnisotropy = 1;
    sampler.u = sampler.v = rhi::SamplerAddress::Clamp;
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
        std::printf("graphics_api_srgb_ab skipped: %s\n", reason.c_str());
        return 77;
    }
    const auto target = Graphics::CreateRenderTexture(ColorDesc(), reason);
    CHECK(target.value != 0);
    Geometry geometry;
    MeshDesc meshDescription;
    meshDescription.layout = VertexLayout::PositionNormalUv;
    meshDescription.indexFormat = IndexFormat::UInt16;
    meshDescription.vertices = {geometry.vertices, sizeof(geometry.vertices)};
    meshDescription.indices = {geometry.indices, sizeof(geometry.indices)};
    const auto mesh = Graphics::CreateMesh(meshDescription, reason);
    CHECK(mesh.value != 0);
    TextureDesc textureDescription;
    textureDescription.width = 2;
    textureDescription.height = 2;
    textureDescription.format = GraphicsFormat::Rgba8Srgb;
    textureDescription.mips = TextureMipPolicy::SingleLevel;
    const auto texture = Graphics::CreateTexture(
        textureDescription, {geometry.pixels, sizeof(geometry.pixels)}, reason);
    CHECK(texture.value != 0);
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
    commands.SetTexture(0, texture);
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
        std::printf("graphics_api_srgb_ab skipped: native unavailable\n");
        return 77;
    }
    rhi::SceneRenderer renderer(*native.device);
    auto frame = NativeFrame(geometry);
    rhi::PreparedModelFrame prepared;
    CHECK(renderer.Prepare(1, frame, prepared, rhi::FrameOutput::Offscreen).success);
    rhi::CompletionToken token;
    CHECK(renderer.Submit(prepared, token).success);
    CHECK(native.device->WaitCompletion(token, 5000));
    CHECK(renderer.Collect());
    rhi::AttachmentReadback nativeReadback;
    CHECK(renderer.ReadTarget(1, 1, nativeReadback));
    CHECK(publicReadback.bytes == nativeReadback.bytes);
    std::printf("graphics_api_srgb_ab passed (bytes=%zu)\n", publicReadback.bytes.size());
    return 0;
}
