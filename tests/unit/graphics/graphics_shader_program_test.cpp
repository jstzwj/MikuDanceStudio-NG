#include "command_buffer_internal.hpp"
#include "frame_compiler.hpp"
#include "resource_registry.hpp"
#include "mikudancestudio/graphics/program.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include <cstdio>
#include <fstream>
#include <cstring>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::graphics::detail;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_shader_program: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc Description(GraphicsFormat format = GraphicsFormat::Rgba8Unorm) {
    RenderTextureDesc description;
    description.width = 16;
    description.height = 16;
    description.format = format;
    description.access =
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

std::vector<float> FullscreenTriangle() {
    // PositionNormalUv: pos (3), normal (3), uv (2) = 8 floats per vertex.
    return {-1, 1, 0, 0, 0, 1, 0, 0, 3, 1, 0, 0, 0, 1, 2, 0, -1, -3, 0, 0, 0, 1, 0, 2};
}

ProgramHandle AddProgram(ResourceRegistry& registry, std::vector<std::uint32_t> outputs) {
    ProgramDesc description;
    description.name = "test_fullscreen";
    description.vertex.stage = ShaderStage::Vertex;
    description.vertex.entry = "main";
    description.vertex.hlsl = R"(
struct VSIn { float3 position : POSITION; float3 normal : NORMAL; float2 uv : TEXCOORD0; };
struct VSOut { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
VSOut main(VSIn input) {
    VSOut o; o.position = float4(input.position, 1); o.uv = input.uv; return o;
})";
    description.pixel.stage = ShaderStage::Pixel;
    description.pixel.entry = "main";
    description.pixel.hlsl = R"(
Texture2D tex : register(t0);
SamplerState samp : register(s0);
cbuffer Params : register(b0) { float4 tint; };
struct VSOut { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
float4 main(VSOut input) : SV_TARGET { return tex.Sample(samp, input.uv) * tint; })";
    description.inputs = {{"POSITION", 0, 0, 0, ShaderVertexFormat::Float3},
                          {"NORMAL", 0, 1, 12, ShaderVertexFormat::Float3},
                          {"TEXCOORD", 0, 2, 24, ShaderVertexFormat::Float2}};
    ShaderBinding constants;
    constants.kind = ShaderBindingKind::Constants;
    constants.slot = 0;
    constants.stages = 2;
    constants.bytes = 16;
    constants.members.push_back({"tint", ShaderValueType::Float4, 0});
    description.bindings.push_back(constants);
    ShaderBinding texture;
    texture.kind = ShaderBindingKind::Texture;
    texture.slot = 0;
    texture.stages = 2;
    description.bindings.push_back(texture);
    ShaderBinding sampler;
    sampler.kind = ShaderBindingKind::Sampler;
    sampler.slot = 0;
    sampler.stages = 2;
    description.bindings.push_back(sampler);
    description.colorOutputs = std::move(outputs);

    auto native = MapShaderProgramDesc(description);
    auto program = std::make_shared<const mikudancestudio::rhi::ShaderProgram>(std::move(native));
    const ProgramHandle handle{1};
    std::string reason;
    if (!registry.AddShaderProgram(handle, description, program, reason)) {
        std::printf("AddShaderProgram failed: %s\n", reason.c_str());
        return {};
    }
    return handle;
}

bool AddMesh(ResourceRegistry& registry, MeshHandle handle, const std::vector<float>& vertices) {
    MeshDesc mesh;
    mesh.layout = VertexLayout::PositionNormalUv;
    mesh.indexFormat = IndexFormat::UInt16;
    mesh.vertices = {vertices.data(), vertices.size() * sizeof(float)};
    std::string reason;
    return registry.AddMesh(handle, mesh, reason);
}

int TestSampledTargetAndConstants() {
    ResourceRegistry registry;
    std::string reason;
    CHECK(registry.AddRenderTexture(RenderTextureHandle{1}, Description(), reason));
    CHECK(registry.AddRenderTexture(RenderTextureHandle{2}, Description(), reason));
    const auto program = AddProgram(registry, {4});
    const auto vertices = FullscreenTriangle();
    CHECK(AddMesh(registry, MeshHandle{5}, vertices));

    MaterialDesc material;
    material.kind = MaterialKind::Program;
    material.programHandle = program;
    material.raster.depthTest = material.raster.depthWrite = false;
    material.raster.alphaBlend = false;
    CHECK(registry.AddMaterial(MaterialHandle{6}, material, reason));

    CommandBuffer buffer;
    buffer.SetRenderTarget(RenderTextureHandle{2});
    buffer.ClearRenderTarget(true, false, false, Color{0, 0, 1, 1}, 1, 0);
    buffer.SetRenderTarget(RenderTextureHandle{1});
    const float constants[4] = {0.5f, 0.25f, 1.0f, 1.0f};
    buffer.SetConstantBuffer(0, ByteView{constants, sizeof constants});
    buffer.SetTexture(0, RenderTextureHandle{2});
    buffer.DrawMesh(MeshHandle{5}, Matrix4x4{}, MaterialHandle{6});
    CHECK(buffer.Validate(reason));

    detail::FrameCommandStream stream;
    stream.buffers.push_back(detail::CommandBufferAccess::Capture(buffer));
    detail::CompiledFrame compiled;
    if (!CompileFrame(stream, registry, compiled, reason)) {
        std::printf("sampled target compile failed: %s\n", reason.c_str());
        return 1;
    }

    CHECK(compiled.frame.passes.size() == 2);
    const auto& pass = compiled.frame.passes.back();
    CHECK(pass.sampled.size() == 1 && pass.sampled[0] == 2);
    CHECK(pass.draws.size() == 1);
    CHECK(pass.draws[0].shader);
    CHECK(pass.draws[0].shader->pipeline.colorFormats.size() == 1);
    CHECK(pass.draws[0].shader->pipeline.colorFormats[0] ==
          mikudancestudio::rhi::TextureFormat::Rgba8);
    CHECK(pass.draws[0].shader->constants.size() == 1);
    CHECK(pass.draws[0].shader->textures.size() == 1);
    CHECK(pass.draws[0].shader->textures[0].target.target == 2);
    CHECK(pass.draws[0].shader->samplers.size() == 1);
    CHECK(pass.draws[0].shader->pipeline.program);
    const auto validation = mikudancestudio::rhi::ValidateRenderFrame(compiled.frame);
    CHECK(validation);
    return 0;
}

int TestMrtShaderDraw() {
    ResourceRegistry registry;
    std::string reason;
    CHECK(registry.AddRenderTexture(RenderTextureHandle{1}, Description(), reason));
    CHECK(registry.AddRenderTexture(RenderTextureHandle{2}, Description(), reason));
    CHECK(registry.AddRenderTexture(RenderTextureHandle{3}, Description(), reason));
    const auto program = AddProgram(registry, {4, 4});
    const auto vertices = FullscreenTriangle();
    CHECK(AddMesh(registry, MeshHandle{5}, vertices));

    MaterialDesc material;
    material.kind = MaterialKind::Program;
    material.programHandle = program;
    material.raster.depthTest = material.raster.depthWrite = false;
    material.raster.alphaBlend = false;
    CHECK(registry.AddMaterial(MaterialHandle{6}, material, reason));

    CommandBuffer buffer;
    buffer.SetRenderTarget(RenderTextureHandle{3});
    buffer.ClearRenderTarget(true, false, false, Color{1, 0, 1, 1}, 1, 0);
    RenderTargetBinding colors[2];
    colors[0].texture = RenderTextureHandle{1};
    colors[1].texture = RenderTextureHandle{2};
    buffer.SetRenderTargets(colors, 2);
    const float constants[4] = {1, 1, 1, 1};
    buffer.SetConstantBuffer(0, ByteView{constants, sizeof constants});
    buffer.SetTexture(0, RenderTextureHandle{3});
    buffer.DrawMesh(MeshHandle{5}, Matrix4x4{}, MaterialHandle{6});
    CHECK(buffer.Validate(reason));

    detail::FrameCommandStream stream;
    stream.buffers.push_back(detail::CommandBufferAccess::Capture(buffer));
    detail::CompiledFrame compiled;
    CHECK(CompileFrame(stream, registry, compiled, reason));
    CHECK(compiled.frame.passes.size() == 2);
    const auto& pass = compiled.frame.passes.back();
    CHECK(pass.colors.size() == 2);
    CHECK(pass.draws.size() == 1);
    CHECK(pass.draws[0].shader);
    CHECK(pass.draws[0].shader->pipeline.colorFormats.size() == 2);
    const auto validation = mikudancestudio::rhi::ValidateRenderFrame(compiled.frame);
    CHECK(validation);
    return 0;
}

int TestErrors() {
    ResourceRegistry registry;
    std::string reason;
    CHECK(registry.AddRenderTexture(RenderTextureHandle{1}, Description(), reason));
    const auto program = AddProgram(registry, {4});
    const auto vertices = FullscreenTriangle();
    CHECK(AddMesh(registry, MeshHandle{5}, vertices));
    MaterialDesc material;
    material.kind = MaterialKind::Program;
    material.programHandle = program;
    material.raster.depthTest = material.raster.depthWrite = false;
    CHECK(registry.AddMaterial(MaterialHandle{6}, material, reason));

    {
        CommandBuffer buffer;
        buffer.SetRenderTarget(RenderTextureHandle{1});
        buffer.SetTexture(0, TextureHandle{999});
        buffer.DrawMesh(MeshHandle{5}, Matrix4x4{}, MaterialHandle{6});
        // Missing constant binding.
        CHECK(buffer.Validate(reason));
        detail::FrameCommandStream stream;
        stream.buffers.push_back(detail::CommandBufferAccess::Capture(buffer));
        detail::CompiledFrame compiled;
        CHECK(!CompileFrame(stream, registry, compiled, reason));
        CHECK(reason == "missing_shader_constant");
    }
    {
        CommandBuffer buffer;
        buffer.SetRenderTarget(RenderTextureHandle{1});
        const float constants[4] = {1, 1, 1, 1};
        buffer.SetConstantBuffer(0, ByteView{constants, sizeof constants});
        // Missing texture binding.
        buffer.DrawMesh(MeshHandle{5}, Matrix4x4{}, MaterialHandle{6});
        CHECK(buffer.Validate(reason));
        detail::FrameCommandStream stream;
        stream.buffers.push_back(detail::CommandBufferAccess::Capture(buffer));
        detail::CompiledFrame compiled;
        CHECK(!CompileFrame(stream, registry, compiled, reason));
        CHECK(reason == "missing_shader_texture");
    }
    return 0;
}

#ifdef MDS_RENDER_GRAPH_EFFECT_VS_SPV
bool LoadFile(const char* path, std::vector<std::uint8_t>& bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !bytes.empty();
}

int TestPublicProgramVulkan() {
    std::vector<std::uint8_t> vertexSpirv, pixelSpirv;
    CHECK(LoadFile(MDS_RENDER_GRAPH_EFFECT_VS_SPV, vertexSpirv));
    CHECK(LoadFile(MDS_RENDER_GRAPH_EFFECT_PS_SPV, pixelSpirv));

    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(32, 32, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("public program Vulkan skipped: %s\n", reason.c_str());
        return 0;
    }

    ProgramDesc program;
    program.name = "render_graph_effect";
    program.vertex.stage = ShaderStage::Vertex;
    program.vertex.entry = "vs_main";
    program.vertex.spirv = vertexSpirv;
    program.vertex.hlsl = R"(
struct VSInput { float3 position : POSITION; float3 normal : NORMAL; float2 uv : TEXCOORD0; };
struct VSOutput { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
VSOutput vs_main(VSInput input) {
    VSOutput output; output.position = float4(input.position, 1); output.uv = input.uv;
    return output;
})";
    program.pixel.stage = ShaderStage::Pixel;
    program.pixel.entry = "ps_main";
    program.pixel.spirv = pixelSpirv;
    program.pixel.hlsl = R"(
Texture2D sceneColor : register(t0);
SamplerState sceneSampler : register(s0);
cbuffer Parameters : register(b0) { float4 tint; };
struct VSOutput { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
float4 ps_main(VSOutput input) : SV_TARGET {
    return sceneColor.Sample(sceneSampler, input.uv) * tint;
})";
    program.inputs = {{"POSITION", 0, 0, 0, ShaderVertexFormat::Float3},
                      {"NORMAL", 0, 1, 12, ShaderVertexFormat::Float3},
                      {"TEXCOORD", 0, 2, 24, ShaderVertexFormat::Float2}};
    ShaderBinding constants;
    constants.kind = ShaderBindingKind::Constants;
    constants.slot = 0;
    constants.bytes = 16;
    constants.members.push_back({"tint", ShaderValueType::Float4, 0});
    program.bindings.push_back(constants);
    ShaderBinding texture;
    texture.kind = ShaderBindingKind::Texture;
    texture.slot = 0;
    program.bindings.push_back(texture);
    ShaderBinding sampler;
    sampler.kind = ShaderBindingKind::Sampler;
    sampler.slot = 0;
    program.bindings.push_back(sampler);

    const auto programHandle = Graphics::CreateProgram(program, reason);
    if (!programHandle) {
        std::printf("CreateProgram failed: %s\n", reason.c_str());
        return 1;
    }

    auto source = Graphics::CreateRenderTexture(Description(), reason);
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(source);
    CHECK(target);

    MeshDesc mesh;
    mesh.layout = VertexLayout::PositionNormalUv;
    mesh.indexFormat = IndexFormat::UInt16;
    const auto vertices = FullscreenTriangle();
    mesh.vertices = {vertices.data(), vertices.size() * sizeof(float)};
    const auto meshHandle = Graphics::CreateMesh(mesh, reason);
    CHECK(meshHandle);

    MaterialDesc material;
    material.kind = MaterialKind::Program;
    material.programHandle = programHandle;
    material.raster.depthTest = material.raster.depthWrite = false;
    material.raster.alphaBlend = false;
    const auto materialHandle = Graphics::CreateMaterial(material, reason);
    CHECK(materialHandle);

    CommandBuffer buffer;
    buffer.SetRenderTarget(source);
    buffer.ClearRenderTarget(true, false, false, Color{0.5f, 0.25f, 1.0f, 1.0f}, 1, 0);
    buffer.SetRenderTarget(target);
    const float tint[4] = {0.5f, 0.5f, 0.5f, 1.0f};
    buffer.SetConstantBuffer(0, ByteView{tint, sizeof tint});
    buffer.SetTexture(0, source);
    buffer.DrawMesh(meshHandle, Matrix4x4{}, materialHandle);
    CHECK(buffer.Validate(reason));

    GraphicsFence fence;
    if (!host->SubmitCommandBuffer(buffer, &fence, reason)) {
        std::printf("custom program submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(fence.Wait(5000));
    RenderTargetReadback readback;
    CHECK(host->ReadTarget(target, readback, reason));
    if (readback.bytes.size() < 4) {
        std::printf("custom program readback too small\n");
        return 1;
    }
    const auto& p = readback.bytes;
    if (p[0] < 60 || p[0] > 68 || p[1] < 28 || p[1] > 36 || p[2] < 124 || p[2] > 132) {
        std::printf("unexpected custom program pixel %u %u %u %u\n", p[0], p[1], p[2], p[3]);
        return 1;
    }

    Graphics::Destroy(meshHandle);
    Graphics::Destroy(materialHandle);
    Graphics::Destroy(programHandle);
    Graphics::Destroy(source);
    Graphics::Destroy(target);
    return 0;
}
#endif

#ifdef MDS_RENDER_GRAPH_MRT_PS_SPV
int TestPublicMrtVulkan() {
    std::vector<std::uint8_t> vertexSpirv, pixelSpirv;
    CHECK(LoadFile(MDS_RENDER_GRAPH_EFFECT_VS_SPV, vertexSpirv));
    CHECK(LoadFile(MDS_RENDER_GRAPH_MRT_PS_SPV, pixelSpirv));

    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(32, 32, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("public MRT Vulkan skipped: %s\n", reason.c_str());
        return 0;
    }

    ProgramDesc program;
    program.name = "render_graph_mrt";
    program.vertex.stage = ShaderStage::Vertex;
    program.vertex.entry = "vs_main";
    program.vertex.spirv = std::move(vertexSpirv);
    program.pixel.stage = ShaderStage::Pixel;
    program.pixel.entry = "ps_main";
    program.pixel.spirv = std::move(pixelSpirv);
    program.pixel.hlsl = R"(
Texture2D sceneColor : register(t0);
SamplerState sceneSampler : register(s0);
cbuffer Parameters : register(b0) { float4 tint; };
struct VSOutput { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
struct PSOutput { float4 target0 : SV_TARGET0; float4 target1 : SV_TARGET1; };
PSOutput ps_main(VSOutput input) {
    PSOutput output;
    output.target0 = sceneColor.Sample(sceneSampler, input.uv) * tint;
    output.target1 = float4(1, 0, 0, 1);
    return output;
})";
    program.inputs = {{"POSITION", 0, 0, 0, ShaderVertexFormat::Float3},
                      {"NORMAL", 0, 1, 12, ShaderVertexFormat::Float3},
                      {"TEXCOORD", 0, 2, 24, ShaderVertexFormat::Float2}};
    ShaderBinding constants;
    constants.kind = ShaderBindingKind::Constants;
    constants.slot = 0;
    constants.bytes = 16;
    constants.members.push_back({"tint", ShaderValueType::Float4, 0});
    program.bindings.push_back(constants);
    ShaderBinding texture;
    texture.kind = ShaderBindingKind::Texture;
    texture.slot = 0;
    program.bindings.push_back(texture);
    ShaderBinding sampler;
    sampler.kind = ShaderBindingKind::Sampler;
    sampler.slot = 0;
    program.bindings.push_back(sampler);
    program.colorOutputs = {4, 4};

    const auto programHandle = Graphics::CreateProgram(program, reason);
    if (!programHandle) {
        std::printf("MRT CreateProgram failed: %s\n", reason.c_str());
        return 1;
    }
    auto source = Graphics::CreateRenderTexture(Description(), reason);
    auto target0 = Graphics::CreateRenderTexture(Description(), reason);
    auto target1 = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(source);
    CHECK(target0);
    CHECK(target1);

    MeshDesc mesh;
    mesh.layout = VertexLayout::PositionNormalUv;
    mesh.indexFormat = IndexFormat::UInt16;
    const auto vertices = FullscreenTriangle();
    mesh.vertices = {vertices.data(), vertices.size() * sizeof(float)};
    const auto meshHandle = Graphics::CreateMesh(mesh, reason);
    CHECK(meshHandle);
    MaterialDesc material;
    material.kind = MaterialKind::Program;
    material.programHandle = programHandle;
    material.raster.depthTest = material.raster.depthWrite = false;
    material.raster.alphaBlend = false;
    const auto materialHandle = Graphics::CreateMaterial(material, reason);
    CHECK(materialHandle);

    CommandBuffer buffer;
    buffer.SetRenderTarget(source);
    buffer.ClearRenderTarget(true, false, false, Color{0.5f, 0.25f, 1.0f, 1.0f}, 1, 0);
    RenderTargetBinding colors[2];
    colors[0].texture = target0;
    colors[1].texture = target1;
    colors[0].load = colors[1].load = LoadOp::Clear;
    buffer.SetRenderTargets(colors, 2);
    const float tint[4] = {0.5f, 0.5f, 0.5f, 1.0f};
    buffer.SetConstantBuffer(0, ByteView{tint, sizeof tint});
    buffer.SetTexture(0, source);
    buffer.DrawMesh(meshHandle, Matrix4x4{}, materialHandle);
    CHECK(buffer.Validate(reason));

    GraphicsFence fence;
    if (!host->SubmitCommandBuffer(buffer, &fence, reason)) {
        std::printf("MRT submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(fence.Wait(5000));
    RenderTargetReadback first, second;
    CHECK(host->ReadTarget(target0, first, reason));
    CHECK(host->ReadTarget(target1, second, reason));
    if (first.bytes.size() < 4 || second.bytes.size() < 4) {
        std::printf("MRT readback too small\n");
        return 1;
    }
    const auto& a = first.bytes;
    const auto& b = second.bytes;
    if (a[0] < 60 || a[0] > 68 || a[1] < 28 || a[1] > 36 || a[2] < 124 || a[2] > 132 ||
        b[0] < 250 || b[1] > 5 || b[2] > 5) {
        std::printf("unexpected MRT pixels %u %u %u / %u %u %u\n", a[0], a[1], a[2], b[0], b[1],
                    b[2]);
        return 1;
    }
    Graphics::Destroy(meshHandle);
    Graphics::Destroy(materialHandle);
    Graphics::Destroy(programHandle);
    Graphics::Destroy(source);
    Graphics::Destroy(target0);
    Graphics::Destroy(target1);
    return 0;
}
#endif

} // namespace

int main() {
    if (const auto result = TestSampledTargetAndConstants())
        return result;
    if (const auto result = TestMrtShaderDraw())
        return result;
    if (const auto result = TestErrors())
        return result;
#ifdef MDS_RENDER_GRAPH_EFFECT_VS_SPV
    if (const auto result = TestPublicProgramVulkan())
        return result;
#endif
#ifdef MDS_RENDER_GRAPH_MRT_PS_SPV
    if (const auto result = TestPublicMrtVulkan())
        return result;
#endif
    std::puts("graphics_shader_program passed");
    return 0;
}
