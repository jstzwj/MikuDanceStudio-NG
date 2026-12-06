// Stencil + color-write-mask contract for Ray-MMD's SSSS chain.
//
// Ray's SSSSStencilTest writes stencil only (ColorWriteEnable=false, stencil
// pass=Replace) and the blur passes test EQUAL. The public RasterState now
// carries that state; this test proves it reaches the device by relying on the
// Null backend's rule that a stencil pipeline requires a depth attachment:
//   positive: stencil + depth  -> accepted
//   negative: stencil, no depth -> rejected (only possible if the state was
//             forwarded; a dropped flag would silently succeed)
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/program.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include <cstdio>
#include <string>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* what) {
    std::printf("graphics_stencil_state: line %d: %s\n", line, what);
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

RenderTextureDesc Depth(std::uint32_t width, std::uint32_t height) {
    RenderTextureDesc description;
    description.width = width;
    description.height = height;
    description.format = GraphicsFormat::Depth24Stencil8;
    description.access = static_cast<std::uint32_t>(TextureAccess::DepthStencilAttachment);
    description.mips = 1;
    description.layers = 1;
    description.samples = 1;
    return description;
}

struct Fixture {
    ProgramHandle program;
    MeshHandle mesh;
    MaterialHandle material;
};

bool BuildFixture(Fixture& fixture, const RasterState& raster, std::string& reason) {
    ProgramDesc program;
    program.name = "stencil_probe";
    program.vertex.stage = ShaderStage::Vertex;
    program.vertex.entry = "vs_main";
    program.vertex.hlsl =
        "float4 vs_main(float3 p : POSITION) : SV_POSITION { return float4(p, 1); }";
    program.pixel.stage = ShaderStage::Pixel;
    program.pixel.entry = "ps_main";
    program.pixel.hlsl = "float4 ps_main() : SV_TARGET { return 0; }";
    program.inputs = {{"POSITION", 0, 0, 0, ShaderVertexFormat::Float3},
                      {"NORMAL", 0, 1, 12, ShaderVertexFormat::Float3},
                      {"TEXCOORD", 0, 2, 24, ShaderVertexFormat::Float2}};
    fixture.program = Graphics::CreateProgram(program, reason);
    if (!fixture.program)
        return false;

    MeshDesc mesh;
    mesh.layout = VertexLayout::PositionNormalUv;
    mesh.indexFormat = IndexFormat::UInt16;
    const float vertices[] = {-1, 1, 0, 0, 0,  1,  0, 0, 0, 1, 0, 0,
                              0,  1, 2, 0, -1, -3, 0, 0, 0, 1, 0, 2};
    mesh.vertices = {vertices, sizeof vertices};
    fixture.mesh = Graphics::CreateMesh(mesh, reason);
    if (!fixture.mesh)
        return false;

    MaterialDesc material;
    material.kind = MaterialKind::Program;
    material.programHandle = fixture.program;
    material.raster = raster;
    fixture.material = Graphics::CreateMaterial(material, reason);
    return bool(fixture.material);
}

void DestroyFixture(Fixture& fixture) {
    if (fixture.material)
        Graphics::Destroy(fixture.material);
    if (fixture.mesh)
        Graphics::Destroy(fixture.mesh);
    if (fixture.program)
        Graphics::Destroy(fixture.program);
    fixture = {};
}

RasterState StencilRaster() {
    RasterState raster;
    raster.depthTest = false;
    raster.depthWrite = false;
    raster.alphaBlend = false;
    raster.cull = CullMode::None;
    raster.stencilEnable = true;
    raster.stencilCompare = CompareOp::Equal;
    raster.stencilRef = 1;
    raster.stencilReadMask = 1;
    raster.stencilWriteMask = 1;
    raster.stencilFail = StencilOp::Keep;
    raster.stencilDepthFail = StencilOp::Keep;
    raster.stencilPass = StencilOp::Replace;
    raster.colorWriteMask = 0; // stencil-only pass
    return raster;
}

// `withDepth == false` closes the frame on the color target only.
bool RunFrame(GraphicsHost& host, bool withDepth, std::string& reason) {
    Fixture fixture;
    if (!BuildFixture(fixture, StencilRaster(), reason))
        return false;
    const auto color =
        Graphics::CreateRenderTexture(Target(8, 8, GraphicsFormat::Rgba8Unorm), reason);
    const auto depth = Graphics::CreateRenderTexture(Depth(8, 8), reason);
    if (!color || !depth) {
        DestroyFixture(fixture);
        return false;
    }
    bool ok = false;
    {
        RenderGraph graph;
        if (graph.Begin(reason)) {
            const auto colorHandle = graph.ImportTexture(color);
            const auto depthHandle = graph.ImportTexture(depth);
            auto pass = graph.AddPass("stencil");
            pass.UseColorBuffer(colorHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
            if (withDepth)
                pass.UseDepthBuffer(depthHandle, LoadOp::Clear, StoreOp::Store);
            pass.SetRenderFunc([&fixture](RenderGraphContext& context) {
                context.Commands().DrawMesh(fixture.mesh, Matrix4x4{}, fixture.material);
            });
            graph.SetFinalOutput(colorHandle);
            if (graph.End(reason)) {
                CommandBuffer commands;
                RenderTextureHandle compiled;
                if (graph.Compile(commands, compiled, reason))
                    ok = host.SubmitCommandBuffer(commands, nullptr, reason);
            }
        }
    }
    Graphics::Destroy(depth);
    Graphics::Destroy(color);
    DestroyFixture(fixture);
    return ok;
}

} // namespace

int main() {
    std::string reason;

    // Positive: stencil state with a depth attachment is accepted end to end.
    {
        auto host = GraphicsHost::CreateOffscreen(8, 8, GraphicsDeviceType::Null, reason);
        if (!host) {
            std::printf("graphics_stencil_state skipped: %s\n", reason.c_str());
            return 77;
        }
        if (!RunFrame(*host, true, reason)) {
            std::printf("graphics_stencil_state: stencil frame failed: %s\n", reason.c_str());
            return 1;
        }
    }

    // Negative: the same material without a depth attachment must be rejected,
    // which only happens when stencilEnable actually reached the device.
    {
        auto host = GraphicsHost::CreateOffscreen(8, 8, GraphicsDeviceType::Null, reason);
        CHECK(host);
        if (RunFrame(*host, false, reason)) {
            std::printf("graphics_stencil_state: stencil without depth was accepted\n");
            return 1;
        }
        CHECK(!reason.empty());
    }

    // Control: the same draw without stencil needs no depth attachment, so the
    // rejection above is attributable to the stencil flag itself.
    {
        auto host = GraphicsHost::CreateOffscreen(8, 8, GraphicsDeviceType::Null, reason);
        CHECK(host);
        Fixture fixture;
        RasterState raster = StencilRaster();
        raster.stencilEnable = false;
        CHECK(BuildFixture(fixture, raster, reason));
        const auto target =
            Graphics::CreateRenderTexture(Target(8, 8, GraphicsFormat::Rgba8Unorm), reason);
        CHECK(target);
        bool submitted = false;
        {
            RenderGraph graph;
            CHECK(graph.Begin(reason));
            const auto handle = graph.ImportTexture(target);
            auto pass = graph.AddPass("plain");
            pass.UseColorBuffer(handle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
            pass.SetRenderFunc([&fixture](RenderGraphContext& context) {
                context.Commands().DrawMesh(fixture.mesh, Matrix4x4{}, fixture.material);
            });
            graph.SetFinalOutput(handle);
            CHECK(graph.End(reason));
            CommandBuffer commands;
            RenderTextureHandle compiled;
            CHECK(graph.Compile(commands, compiled, reason));
            submitted = host->SubmitCommandBuffer(commands, nullptr, reason);
        }
        Graphics::Destroy(target);
        DestroyFixture(fixture);
        CHECK(submitted);
    }

    std::puts("graphics_stencil_state passed");
    return 0;
}
