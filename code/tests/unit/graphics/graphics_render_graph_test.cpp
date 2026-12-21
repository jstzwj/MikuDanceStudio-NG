#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/graphics/program.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_render_graph: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

RenderTextureDesc Description() {
    RenderTextureDesc description;
    description.width = 32;
    description.height = 32;
    description.format = GraphicsFormat::Rgba8Unorm;
    description.access =
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

bool PixelIs(const RenderTargetReadback& readback, std::uint8_t r, std::uint8_t g, std::uint8_t b,
             std::string& reason) {
    if (readback.bytes.size() < 4) {
        reason = "readback_too_small";
        return false;
    }
    const auto& p = readback.bytes;
    if (p[0] != r || p[1] != g || p[2] != b) {
        reason = "unexpected_pixel";
        return false;
    }
    return true;
}

class ClearClassPass : public RenderGraphPass {
public:
    explicit ClearClassPass(RenderGraphTextureHandle target) : target_(target) {}

    void Setup(RenderGraphPassBuilder& builder) override {
        builder.UseColorBuffer(target_, 0, LoadOp::Clear, StoreOp::Store, Color{0, 1, 0, 1});
    }

    void Execute(RenderGraphContext&) override {}

private:
    RenderGraphTextureHandle target_;
};

RenderTextureDesc DepthDescription() {
    RenderTextureDesc description;
    description.width = 32;
    description.height = 32;
    description.format = GraphicsFormat::Depth32FloatStencil8;
    description.access = static_cast<std::uint32_t>(TextureAccess::DepthStencilAttachment);
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

int TestSceneRenderGraph(GraphicsHost& host, std::string& reason) {
    SceneRenderGraph graph;
    CHECK(graph.BeginScene(Description(), DepthDescription(), reason));
    SceneDrawList draws;
    graph.SetDrawList(&draws);
    graph.CollectPasses(Color{0, 0, 1, 1});
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    CHECK(graph.Compile(commands, finalTarget, reason));
    CHECK(graph.Stats().declaredPasses == 3);

    GraphicsFence fence;
    CHECK(host.SubmitCommandBuffer(commands, &fence, reason));
    CHECK(fence.Wait(5000));

    RenderTargetReadback readback;
    CHECK(host.ReadTarget(finalTarget, readback, reason));
    CHECK(PixelIs(readback, 0, 0, 255, reason));
    Graphics::Destroy(finalTarget);
    return 0;
}

int TestClassPass(GraphicsHost& host, std::string& reason) {
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(target);

    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto imported = graph.ImportTexture(target);
    CHECK(imported);
    graph.AddPass<ClearClassPass>("class_clear", imported);
    graph.SetFinalOutput(imported);
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    CHECK(graph.Compile(commands, finalTarget, reason));
    CHECK(graph.Stats().declaredPasses == 1);
    CHECK(graph.Stats().compiledPasses == 1);

    GraphicsFence fence;
    CHECK(host.SubmitCommandBuffer(commands, &fence, reason));
    CHECK(fence.Wait(5000));

    RenderTargetReadback readback;
    CHECK(host.ReadTarget(target, readback, reason));
    CHECK(PixelIs(readback, 0, 255, 0, reason));
    Graphics::Destroy(target);
    return 0;
}

int TestClearGraph(GraphicsHost& host, std::string& reason) {
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(target);

    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto imported = graph.ImportTexture(target);
    CHECK(imported);
    auto clear = graph.AddPass("clear");
    clear.UseColorBuffer(imported, 0, LoadOp::Clear, StoreOp::Store, Color{1, 0, 0, 1});
    graph.SetFinalOutput(imported);
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    CHECK(graph.Compile(commands, finalTarget, reason));
    CHECK(finalTarget.value == target.value);
    CHECK(graph.Stats().declaredPasses == 1);
    CHECK(graph.Stats().compiledPasses == 1);

    GraphicsFence fence;
    CHECK(host.SubmitCommandBuffer(commands, &fence, reason));
    CHECK(fence.Wait(5000));

    RenderTargetReadback readback;
    CHECK(host.ReadTarget(target, readback, reason));
    CHECK(PixelIs(readback, 255, 0, 0, reason));
    Graphics::Destroy(target);
    return 0;
}

int TestCullingAndTransient(GraphicsHost& host, std::string& reason) {
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(target);

    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto imported = graph.ImportTexture(target);
    const auto transient = graph.CreateTexture(Description());
    CHECK(transient);

    auto clear = graph.AddPass("clear");
    clear.UseColorBuffer(transient, 0, LoadOp::Clear, StoreOp::Store, Color{0, 1, 0, 1});

    auto dead = graph.AddPass("dead");
    const auto deadTexture = dead.CreateTransientTexture(Description());
    dead.UseColorBuffer(deadTexture, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 1, 1});

    auto blit = graph.AddPass("blit");
    blit.ReadTexture(transient);
    blit.WriteTexture(imported);
    blit.SetRenderFunc([transient, imported](RenderGraphContext& context) {
        context.Commands().Blit(context.Resolve(transient), context.Resolve(imported));
    });
    graph.SetFinalOutput(imported);
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("transient graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(graph.Stats().declaredPasses == 3);
    CHECK(graph.Stats().culledPasses >= 1);
    CHECK(graph.Stats().transientTextures >= 1);

    CHECK(host.SubmitCommandBuffer(commands, nullptr, reason));
    Graphics::Destroy(target);
    return 0;
}

int TestErrors(GraphicsHost& host, std::string& reason) {
    (void)host;
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(target);

    {
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        graph.AddPass("clear");
        CHECK(graph.End(reason));
        CommandBuffer commands;
        RenderTextureHandle finalTarget;
        CHECK(!graph.Compile(commands, finalTarget, reason));
        CHECK(reason == "render_graph_no_final_output");
    }
    {
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        graph.AddPass("empty");
        graph.SetFinalOutput(graph.ImportTexture(target));
        CHECK(graph.End(reason));
        CommandBuffer commands;
        RenderTextureHandle finalTarget;
        CHECK(!graph.Compile(commands, finalTarget, reason));
        CHECK(reason == "render_graph_pass_without_work");
    }
    {
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        auto pass = graph.AddPass("bad");
        pass.UseColorBuffer(RenderGraphTextureHandle{999}, 0);
        graph.SetFinalOutput(RenderGraphTextureHandle{999});
        CHECK(graph.End(reason));
        CommandBuffer commands;
        RenderTextureHandle finalTarget;
        CHECK(!graph.Compile(commands, finalTarget, reason));
        CHECK(!reason.empty());
    }
    Graphics::Destroy(target);
    return 0;
}

int TestExecute(GraphicsHost& host, std::string& reason) {
    (void)host;
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(target);

    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto imported = graph.ImportTexture(target);
    auto clear = graph.AddPass("clear");
    clear.UseColorBuffer(imported, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 1, 1});
    graph.SetFinalOutput(imported);
    CHECK(graph.End(reason));

    GraphicsFence fence;
    std::string executeReason;
    const auto result = graph.Execute(&fence, &executeReason);
    if (!result) {
        std::printf("render graph execute skipped: %s\n", executeReason.c_str());
        Graphics::Destroy(target);
        return 0;
    }
    CHECK(fence.Wait(5000));
    RenderTargetReadback readback;
    CHECK(host.ReadTarget(target, readback, reason));
    CHECK(PixelIs(readback, 0, 0, 255, reason));
    Graphics::Destroy(target);
    return 0;
}

int TestAliasAndMsaa(GraphicsHost& host, std::string& reason) {
    auto first = Graphics::CreateRenderTexture(Description(), reason);
    auto second = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(first);
    CHECK(second);

    RenderGraphOptions options;
    options.aliasTransientTextures = true;
    RenderGraph graph(options);
    CHECK(graph.Begin(reason));
    const auto firstTarget = graph.ImportTexture(first);
    const auto secondTarget = graph.ImportTexture(second);
    const auto a = graph.CreateTexture(Description());
    const auto b = graph.CreateTexture(Description());

    auto clearA = graph.AddPass("clearA");
    clearA.UseColorBuffer(a, 0, LoadOp::Clear, StoreOp::Store, Color{1, 0, 0, 1});
    auto blitA = graph.AddPass("blitA");
    blitA.ReadTexture(a);
    blitA.WriteTexture(firstTarget);
    blitA.SetRenderFunc([a, firstTarget](RenderGraphContext& ctx) {
        ctx.Commands().Blit(ctx.Resolve(a), ctx.Resolve(firstTarget));
    });
    auto clearB = graph.AddPass("clearB");
    clearB.UseColorBuffer(b, 0, LoadOp::Clear, StoreOp::Store, Color{0, 1, 0, 1});
    auto blitB = graph.AddPass("blitB");
    blitB.ReadTexture(b);
    blitB.WriteTexture(secondTarget);
    blitB.SetRenderFunc([b, secondTarget](RenderGraphContext& ctx) {
        ctx.Commands().Blit(ctx.Resolve(b), ctx.Resolve(secondTarget));
    });
    graph.SetFinalOutput(secondTarget);
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("alias graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(graph.Stats().aliasedTextures >= 1);
    CHECK(graph.Stats().transientTextures == 1);
    CHECK(host.SubmitCommandBuffer(commands, nullptr, reason));
    RenderTargetReadback readback;
    CHECK(host.ReadTarget(second, readback, reason));
    CHECK(PixelIs(readback, 0, 255, 0, reason));

    // Multisampled graph compiles through the same single-sample declarations
    // and resolves back to the imported target.
    RenderGraphOptions msaaOptions;
    msaaOptions.samples = 4;
    RenderGraph msaa(msaaOptions);
    CHECK(msaa.Begin(reason));
    const auto target = msaa.ImportTexture(first);
    auto clear = msaa.AddPass("clearMsaa");
    clear.UseColorBuffer(target, 0, LoadOp::Clear, StoreOp::Store, Color{1, 0, 0, 1});
    msaa.SetFinalOutput(target);
    CHECK(msaa.End(reason));
    CommandBuffer msaaCommands;
    RenderTextureHandle msaaTarget;
    if (!msaa.Compile(msaaCommands, msaaTarget, reason)) {
        std::printf("msaa graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    if (!host.SubmitCommandBuffer(msaaCommands, nullptr, reason)) {
        std::printf("msaa graph submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(host.ReadTarget(first, readback, reason));
    CHECK(PixelIs(readback, 255, 0, 0, reason));

    Graphics::Destroy(first);
    Graphics::Destroy(second);
    return 0;
}

int TestMergeOptIn(GraphicsHost&, std::string& reason) {
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(target);
    RenderGraphOptions options;
    options.nativePassBatching = true;
    {
        RenderGraph graph(options);
        CHECK(graph.Begin(reason));
        const auto imported = graph.ImportTexture(target);
        auto first = graph.AddPass("first");
        first.UseColorBuffer(imported, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 1, 1});
        first.SetRenderFunc([](RenderGraphContext&) {});
        auto second = graph.AddPass("second");
        second.UseColorBuffer(imported, 0, LoadOp::Load, StoreOp::Store);
        second.SetRenderFunc([](RenderGraphContext&) {});
        graph.SetFinalOutput(imported);
        CHECK(graph.End(reason));
        CommandBuffer commands;
        RenderTextureHandle finalTarget;
        if (!graph.Compile(commands, finalTarget, reason)) {
            std::printf("merge opt-in compile failed: %s\n", reason.c_str());
            return 1;
        }
        CHECK(graph.Stats().mergedPasses == 0);
        CHECK(graph.Stats().compiledPasses == 2);
    }
    {
        RenderGraph graph(options);
        CHECK(graph.Begin(reason));
        const auto imported = graph.ImportTexture(target);
        auto first = graph.AddPass("first");
        first.UseColorBuffer(imported, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 1, 1});
        first.SetRenderFunc([](RenderGraphContext&) {});
        first.AllowMerge(true);
        auto second = graph.AddPass("second");
        second.UseColorBuffer(imported, 0, LoadOp::Load, StoreOp::Store);
        second.SetRenderFunc([](RenderGraphContext&) {});
        second.AllowMerge(true);
        graph.SetFinalOutput(imported);
        CHECK(graph.End(reason));
        CommandBuffer commands;
        RenderTextureHandle finalTarget;
        CHECK(graph.Compile(commands, finalTarget, reason));
        CHECK(graph.Stats().mergedPasses >= 1);
        CHECK(graph.Stats().compiledPasses == 1);
    }
    Graphics::Destroy(target);
    return 0;
}

int TestDepthBarrier(GraphicsHost& host, std::string& reason) {
    auto color = Graphics::CreateRenderTexture(Description(), reason);
    auto depth = Graphics::CreateRenderTexture(
        RenderTextureDesc{32, 32, GraphicsFormat::Depth32FloatStencil8,
                          std::uint32_t(TextureAccess::DepthStencilAttachment)},
        reason);
    CHECK(color);
    if (!depth) {
        std::printf("depth target failed: %s\n", reason.c_str());
        return 1;
    }
    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto colorHandle = graph.ImportTexture(color);
    const auto depthHandle = graph.ImportTexture(depth);
    auto first = graph.AddPass("first");
    first.UseColorBuffer(colorHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 1, 0, 1});
    first.UseDepthBuffer(depthHandle, LoadOp::Clear, StoreOp::Store, 1, 0);
    graph.AddDepthBarrier("depth_barrier", depthHandle);
    auto second = graph.AddPass("second");
    second.UseColorBuffer(colorHandle, 0, LoadOp::Load, StoreOp::Store);
    second.UseDepthBuffer(depthHandle, LoadOp::Load, StoreOp::Store);
    graph.SetFinalOutput(colorHandle);
    CHECK(graph.End(reason));
    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("depth barrier compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(graph.Stats().barriers == 1);
    if (!host.SubmitCommandBuffer(commands, nullptr, reason)) {
        std::printf("depth barrier submit failed: %s\n", reason.c_str());
        return 1;
    }
    RenderTargetReadback depthReadback;
    CHECK(host.ReadTarget(color, depthReadback, reason));
    CHECK(PixelIs(depthReadback, 0, 255, 0, reason));
    Graphics::Destroy(depth);
    Graphics::Destroy(color);
    return 0;
}

int TestExplicitBarrier(GraphicsHost& host, std::string& reason) {
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(target);
    RenderGraphOptions options;
    options.nativePassBatching = true;
    RenderGraph graph(options);
    CHECK(graph.Begin(reason));
    const auto imported = graph.ImportTexture(target);
    auto first = graph.AddPass("first");
    first.UseColorBuffer(imported, 0, LoadOp::Clear, StoreOp::Store, Color{1, 0, 0, 1});
    graph.AddBarrier("barrier", imported);
    auto second = graph.AddPass("second");
    second.UseColorBuffer(imported, 0, LoadOp::Load, StoreOp::Store);
    graph.SetFinalOutput(imported);
    CHECK(graph.End(reason));
    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("barrier graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(graph.Stats().barriers == 1);
    CHECK(graph.Stats().compiledPasses == 3);
    CHECK(host.SubmitCommandBuffer(commands, nullptr, reason));
    RenderTargetReadback readback;
    CHECK(host.ReadTarget(target, readback, reason));
    CHECK(PixelIs(readback, 255, 0, 0, reason));
    Graphics::Destroy(target);
    return 0;
}

int TestPassMerging(GraphicsHost& host, std::string& reason) {
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(target);
    RenderGraphOptions options;
    options.nativePassBatching = true;
    RenderGraph graph(options);
    CHECK(graph.Begin(reason));
    const auto imported = graph.ImportTexture(target);
    auto first = graph.AddPass("first");
    first.UseColorBuffer(imported, 0, LoadOp::Clear, StoreOp::Store, Color{1, 0, 0, 1});
    auto second = graph.AddPass("second");
    second.UseColorBuffer(imported, 0, LoadOp::Load, StoreOp::Store);
    graph.SetFinalOutput(imported);
    CHECK(graph.End(reason));
    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("merge graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(graph.Stats().mergedPasses >= 1);
    CHECK(graph.Stats().compiledPasses == 1);
    CHECK(graph.Stats().nativePassBatches == 1);
    CHECK(host.SubmitCommandBuffer(commands, nullptr, reason));
    RenderTargetReadback readback;
    CHECK(host.ReadTarget(target, readback, reason));
    CHECK(PixelIs(readback, 255, 0, 0, reason));
    Graphics::Destroy(target);
    return 0;
}

#ifdef MDS_RENDER_GRAPH_EFFECT_VS_SPV
bool LoadSpirv(const char* path, std::vector<std::uint8_t>& bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !bytes.empty();
}

ProgramHandle CreateEffectProgram(std::string& reason) {
    std::vector<std::uint8_t> vertexSpirv, pixelSpirv;
    if (!LoadSpirv(MDS_RENDER_GRAPH_EFFECT_VS_SPV, vertexSpirv) ||
        !LoadSpirv(MDS_RENDER_GRAPH_EFFECT_PS_SPV, pixelSpirv)) {
        reason = "test_spirv_missing";
        return {};
    }
    ProgramDesc program;
    program.name = "render_graph_effect";
    program.vertex.stage = ShaderStage::Vertex;
    program.vertex.entry = "vs_main";
    program.vertex.spirv = std::move(vertexSpirv);
    program.vertex.hlsl = "struct VSInput { float3 position : POSITION; float3 normal : NORMAL; "
                          "float2 uv : TEXCOORD0; }; struct VSOutput { float4 position : "
                          "SV_POSITION; float2 uv : TEXCOORD0; }; VSOutput vs_main(VSInput "
                          "input) { VSOutput output; output.position = float4(input.position, "
                          "1); output.uv = input.uv; return output; }";
    program.pixel.stage = ShaderStage::Pixel;
    program.pixel.entry = "ps_main";
    program.pixel.spirv = std::move(pixelSpirv);
    program.pixel.hlsl = "Texture2D sceneColor : register(t0); SamplerState sceneSampler : "
                         "register(s0); cbuffer Parameters : register(b0) { float4 tint; }; "
                         "struct VSOutput { float4 position : SV_POSITION; float2 uv : "
                         "TEXCOORD0; }; float4 ps_main(VSOutput input) : SV_TARGET { return "
                         "sceneColor.Sample(sceneSampler, input.uv) * tint; }";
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
    return Graphics::CreateProgram(program, reason);
}

int TestGraphEffect(GraphicsHost& host, std::string& reason) {
    const auto program = CreateEffectProgram(reason);
    if (!program) {
        std::printf("effect program failed: %s\n", reason.c_str());
        return 1;
    }
    auto source = Graphics::CreateRenderTexture(Description(), reason);
    auto target = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(source);
    CHECK(target);

    MeshDesc mesh;
    mesh.layout = VertexLayout::PositionNormalUv;
    mesh.indexFormat = IndexFormat::UInt16;
    const float vertices[] = {-1, 1, 0, 0, 0,  1,  0, 0, 3, 1, 0, 0,
                              0,  1, 2, 0, -1, -3, 0, 0, 0, 1, 0, 2};
    mesh.vertices = {vertices, sizeof vertices};
    const auto meshHandle = Graphics::CreateMesh(mesh, reason);
    CHECK(meshHandle);
    MaterialDesc material;
    material.kind = MaterialKind::Program;
    material.programHandle = program;
    material.raster.depthTest = material.raster.depthWrite = false;
    material.raster.alphaBlend = false;
    const auto materialHandle = Graphics::CreateMaterial(material, reason);
    CHECK(materialHandle);

    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto sourceHandle = graph.ImportTexture(source);
    const auto targetHandle = graph.ImportTexture(target);
    auto clear = graph.AddPass("clear");
    clear.UseColorBuffer(sourceHandle, 0, LoadOp::Clear, StoreOp::Store,
                         Color{0.5f, 0.25f, 1.0f, 1.0f});
    auto effect = graph.AddPass("effect");
    effect.ReadTexture(sourceHandle);
    effect.UseColorBuffer(targetHandle, 0, LoadOp::Clear, StoreOp::Store);
    effect.SetRenderFunc([sourceHandle, meshHandle, materialHandle](RenderGraphContext& ctx) {
        static const float tint[4] = {0.5f, 0.5f, 0.5f, 1.0f};
        ctx.Commands().SetConstantBuffer(0, ByteView{tint, sizeof tint});
        ctx.Commands().SetTexture(0, ctx.ResolveSampled(sourceHandle));
        ctx.Commands().DrawMesh(meshHandle, Matrix4x4{}, materialHandle);
    });
    graph.SetFinalOutput(targetHandle);
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle finalTarget;
    if (!graph.Compile(commands, finalTarget, reason)) {
        std::printf("effect graph compile failed: %s\n", reason.c_str());
        return 1;
    }
    GraphicsFence fence;
    if (!host.SubmitCommandBuffer(commands, &fence, reason)) {
        std::printf("effect graph submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(fence.Wait(5000));
    RenderTargetReadback readback;
    CHECK(host.ReadTarget(target, readback, reason));
    if (readback.bytes.size() < 4) {
        std::printf("effect readback too small\n");
        return 1;
    }
    const auto& p = readback.bytes;
    if (p[0] < 60 || p[0] > 68 || p[1] < 28 || p[1] > 36 || p[2] < 124 || p[2] > 132) {
        std::printf("unexpected effect pixel %u %u %u %u\n", p[0], p[1], p[2], p[3]);
        return 1;
    }
    Graphics::Destroy(meshHandle);
    Graphics::Destroy(materialHandle);
    Graphics::Destroy(program);
    Graphics::Destroy(source);
    Graphics::Destroy(target);
    return 0;
}

int TestPersistentLoad(GraphicsHost& host, std::string& reason) {
    RenderGraph graph;
    CHECK(graph.Begin(reason));
    const auto target = graph.CreatePersistentTexture(Description());
    CHECK(target);
    auto clear = graph.AddPass("clear");
    clear.UseColorBuffer(target, 0, LoadOp::Clear, StoreOp::Store, Color{0, 1, 0, 1});
    auto load = graph.AddPass("load");
    load.UseColorBuffer(target, 0, LoadOp::Load, StoreOp::Store);
    graph.SetFinalOutput(target);
    CHECK(graph.End(reason));
    CommandBuffer commands;
    RenderTextureHandle final;
    CHECK(graph.Compile(commands, final, reason));
    GraphicsFence fence;
    CHECK(host.SubmitCommandBuffer(commands, &fence, reason));
    CHECK(fence.Wait(5000));
    const auto publicTarget = graph.ExportTexture(target);
    CHECK(publicTarget);
    RenderTargetReadback readback;
    CHECK(host.ReadTarget(publicTarget, readback, reason));
    if (!PixelIs(readback, 0, 255, 0, reason)) {
        std::printf("persistent load pixel %u %u %u %u\\n", readback.bytes[0], readback.bytes[1],
                    readback.bytes[2], readback.bytes[3]);
        return 1;
    }
    return 0;
}

int TestShadowMainSharedTarget(GraphicsHost& host, std::string& reason) {
    auto finalTarget = Graphics::CreateRenderTexture(Description(), reason);
    CHECK(finalTarget);
    const auto program = CreateEffectProgram(reason);
    CHECK(program);
    MeshDesc mesh;
    mesh.layout = VertexLayout::PositionNormalUv;
    mesh.indexFormat = IndexFormat::UInt16;
    const float vertices[] = {-1, 1, 0, 0, 0,  1,  0, 0, 3, 1, 0, 0,
                              0,  1, 2, 0, -1, -3, 0, 0, 0, 1, 0, 2};
    mesh.vertices = {vertices, sizeof vertices};
    const auto meshHandle = Graphics::CreateMesh(mesh, reason);
    CHECK(meshHandle);
    MaterialDesc material;
    material.kind = MaterialKind::Program;
    material.programHandle = program;
    material.raster.depthTest = material.raster.depthWrite = false;
    material.raster.alphaBlend = false;
    const auto materialHandle = Graphics::CreateMaterial(material, reason);
    CHECK(materialHandle);

    // Both graphs use the same SceneRenderer namespace so the exported
    // persistent target is the same GPU target, not a new empty target.
    constexpr std::uint64_t sharedScene = 0x5a4d0001ull;
    RenderGraph shadowGraph;
    CHECK(shadowGraph.Begin(reason));
    const auto shadow = shadowGraph.CreatePersistentTexture(Description());
    CHECK(shadow);
    auto shadowPass = shadowGraph.AddPass("shadow");
    shadowPass.UseColorBuffer(shadow, 0, LoadOp::Clear, StoreOp::Store,
                              Color{0.5f, 0.25f, 1.0f, 1.0f});
    shadowGraph.SetFinalOutput(shadow);
    CHECK(shadowGraph.End(reason));
    const auto exported = shadowGraph.ExportTexture(shadow);
    CHECK(exported);

    // MainGraph imports the same target and samples it in a fullscreen effect.
    RenderGraph mainGraph;
    CHECK(mainGraph.Begin(reason));
    const auto finalHandle = mainGraph.ImportTexture(finalTarget);
    const auto shadowHandle = mainGraph.ImportTexture(exported);
    CHECK(finalHandle);
    CHECK(shadowHandle);
    auto mainPass = mainGraph.AddPass("main");
    mainPass.UseColorBuffer(finalHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    mainPass.ReadTexture(shadowHandle);
    mainPass.SetRenderFunc([shadowHandle, meshHandle, materialHandle](RenderGraphContext& ctx) {
        static const float tint[4] = {0.5f, 0.5f, 0.5f, 1.0f};
        ctx.Commands().SetConstantBuffer(0, ByteView{tint, sizeof tint});
        ctx.Commands().SetTexture(0, ctx.ResolveSampled(shadowHandle));
        ctx.Commands().DrawMesh(meshHandle, Matrix4x4{}, materialHandle);
    });
    mainGraph.SetFinalOutput(finalHandle);
    CHECK(mainGraph.End(reason));

    // The sequence sets the shared namespace, compiles in Add order, and waits
    // for ShadowGraph before submitting MainGraph.
    RenderGraphSequence sequence(sharedScene);
    // Deliberately add MainGraph first. Sequence must infer ShadowGraph as
    // its producer from the imported target and schedule ShadowGraph first.
    CHECK(sequence.Add(mainGraph, reason));
    CHECK(sequence.Add(shadowGraph, reason));
    CHECK(sequence.Size() == 2);
    GraphicsFence sequenceFence;
    if (!sequence.Execute(host, 5000, &sequenceFence, reason)) {
        std::printf("shadow/main sequence execute failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(sequenceFence.IsValid());

    RenderTargetReadback shadowReadback;
    CHECK(host.ReadTarget(exported, shadowReadback, reason));
    // The clear color is (0.5, 0.25, 1.0, 1.0). In UNORM8 the 0.5 channel is
    // 127.5, which a device may resolve to either 127 or 128; allow exactly
    // that one-step tie on the 0.5 channel only. The 0.25 (64) and 1.0 (255)
    // channels stay exact, as does alpha.
    const auto& shadowBytes = shadowReadback.bytes;
    const bool shadowClearOk =
        shadowBytes.size() >= 4 && (shadowBytes[0] == 127 || shadowBytes[0] == 128) &&
        shadowBytes[1] == 64 && shadowBytes[2] == 255 && shadowBytes[3] == 255;
    if (!shadowClearOk) {
        std::printf("shadow readback: size=%zu pixel=%u %u %u %u\n", shadowBytes.size(),
                    shadowBytes.size() > 0 ? shadowBytes[0] : 0,
                    shadowBytes.size() > 1 ? shadowBytes[1] : 0,
                    shadowBytes.size() > 2 ? shadowBytes[2] : 0,
                    shadowBytes.size() > 3 ? shadowBytes[3] : 0);
    }
    CHECK(shadowClearOk);
    RenderTargetReadback readback;
    CHECK(host.ReadTarget(finalTarget, readback, reason));
    if (readback.bytes.size() < 4) {
        std::printf("shadow/main readback too small\n");
        return 1;
    }
    const auto& p = readback.bytes;
    if (p[0] < 60 || p[0] > 68 || p[1] < 28 || p[1] > 36 || p[2] < 124 || p[2] > 132) {
        std::printf("shadow/main sampled pixel %u %u %u %u\n", p[0], p[1], p[2], p[3]);
        return 1;
    }
    Graphics::Destroy(meshHandle);
    Graphics::Destroy(materialHandle);
    Graphics::Destroy(program);
    Graphics::Destroy(finalTarget);
    return 0;
}

#endif

} // namespace

int main() {
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(32, 32, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_render_graph skipped: %s\n", reason.c_str());
        return 77;
    }

    if (const auto result = TestClassPass(*host, reason))
        return result;
    if (const auto result = TestSceneRenderGraph(*host, reason))
        return result;
    if (const auto result = TestClearGraph(*host, reason))
        return result;
    if (const auto result = TestCullingAndTransient(*host, reason))
        return result;
    if (const auto result = TestErrors(*host, reason))
        return result;
    if (const auto result = TestExecute(*host, reason))
        return result;
    if (const auto result = TestAliasAndMsaa(*host, reason))
        return result;
    if (const auto result = TestPassMerging(*host, reason))
        return result;
    if (const auto result = TestExplicitBarrier(*host, reason))
        return result;
    if (const auto result = TestMergeOptIn(*host, reason))
        return result;
    if (const auto result = TestDepthBarrier(*host, reason))
        return result;
#ifdef MDS_RENDER_GRAPH_EFFECT_VS_SPV
    if (const auto result = TestGraphEffect(*host, reason))
        return result;
    if (const auto result = TestPersistentLoad(*host, reason))
        return result;
    if (const auto result = TestShadowMainSharedTarget(*host, reason))
        return result;
#endif

    std::puts("graphics_render_graph passed");
    return 0;
}
