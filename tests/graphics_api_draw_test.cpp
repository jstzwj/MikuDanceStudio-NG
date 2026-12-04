#include "mikudancestudio/graphics_host.hpp"
#include <cstdio>
#include <cstring>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_api_draw: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc TargetDescription() {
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


int DrawTextured(GraphicsHost& host) {
    std::string reason;
    RenderTextureDesc targetDescription = TargetDescription();
    const auto target = Graphics::CreateRenderTexture(targetDescription, reason);
    CHECK(target.value != 0);

    std::uint8_t vertices[3 * 32]{};
    const float positions[3][3] = {{-1, -1, 0}, {3, -1, 0}, {-1, 3, 0}};
    const float uvs[3][2] = {{0, 1}, {2, 1}, {0, -1}};
    for (int i = 0; i < 3; ++i) {
        std::memcpy(vertices + i * 32, positions[i], sizeof(positions[i]));
        std::memcpy(vertices + i * 32 + 24, uvs[i], sizeof(uvs[i]));
    }
    MeshDesc meshDescription;
    meshDescription.layout = VertexLayout::PositionNormalUv;
    meshDescription.vertices = {vertices, sizeof(vertices)};
    const auto mesh = Graphics::CreateMesh(meshDescription, reason);
    CHECK(mesh.value != 0);

    const std::uint8_t green[4] = {0, 255, 0, 255};
    TextureDesc textureDescription;
    textureDescription.width = 1;
    textureDescription.height = 1;
    textureDescription.format = GraphicsFormat::Rgba8Unorm;
    textureDescription.mips = TextureMipPolicy::SingleLevel;
    const auto texture = Graphics::CreateTexture(textureDescription, {green, sizeof(green)},
                                                 reason);
    CHECK(texture.value != 0);

    MaterialDesc materialDescription;
    materialDescription.raster.depthTest = false;
    materialDescription.raster.depthWrite = false;
    materialDescription.raster.alphaBlend = false;
    materialDescription.raster.cull = CullMode::None;
    const auto material = Graphics::CreateMaterial(materialDescription, reason);
    CHECK(material.value != 0);

    CHECK(host.BeginFrame(reason));
    CommandBuffer commands;
    commands.SetRenderTarget(target);
    commands.SetViewport(Viewport{0, 0, 64, 64, 0, 1});
    commands.SetTexture(0, texture);
    commands.DrawMesh(mesh, Matrix4x4{}, material);
    CHECK(Graphics::ExecuteCommandBuffer(commands));
    CHECK(Graphics::Submit());
    CHECK(host.EndFrame(reason));

    RenderTargetReadback readback;
    CHECK(host.ReadTarget(target, readback, reason));
    CHECK(readback.bytes.size() >= 4);
    const auto* center = readback.bytes.data() + (32 * 64 + 32) * 4;
    CHECK(center[0] < 40 && center[1] > 200 && center[2] < 40 && center[3] > 200);

    Graphics::Destroy(mesh);
    Graphics::Destroy(texture);
    Graphics::Destroy(material);
    Graphics::Destroy(target);
    return 0;
}

} // namespace

int main() {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_api_draw skipped: %s\n", reason.c_str());
        return 77;
    }

    const auto target = Graphics::CreateRenderTexture(TargetDescription(), reason);
    CHECK(target.value != 0);

    std::uint8_t vertices[3 * 16]{};
    const float positions[3][3] = {{-1, -1, 0}, {3, -1, 0}, {-1, 3, 0}};
    for (int i = 0; i < 3; ++i) {
        std::memcpy(vertices + i * 16, positions[i], sizeof(positions[i]));
        vertices[i * 16 + 12] = 255;
        vertices[i * 16 + 15] = 255;
    }
    MeshDesc meshDescription;
    meshDescription.layout = VertexLayout::PositionColor;
    meshDescription.vertices = {vertices, sizeof(vertices)};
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

    RenderTargetReadback readback;
    CHECK(host->ReadTarget(target, readback, reason));
    CHECK(readback.width == 64 && readback.height == 64 && readback.bytes.size() >= 4);
    const auto* center = readback.bytes.data() + (32 * 64 + 32) * 4;
    CHECK(center[0] > 200 && center[1] < 40 && center[2] < 40 && center[3] > 200);

    Graphics::Destroy(mesh);
    Graphics::Destroy(material);
    Graphics::Destroy(target);

    if (const int code = DrawTextured(*host))
        return code;
    std::printf("graphics_api_draw passed\n");
    return 0;
}
