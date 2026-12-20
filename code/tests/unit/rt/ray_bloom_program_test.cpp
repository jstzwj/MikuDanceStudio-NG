// Real-program wiring for the Ray-MMD bloom vertical slice.
//
// Unlike ray_structure_bloom_test (hand-written IR + attachment-only passes),
// this test compiles the actual ray.fx passes with mme::EffectCompiler, turns
// each CompiledPass::program into a public graphics program, records the three
// passes through the slice lowering and submits them on the real backend.
//
// Scope: wiring only. Constants are zero-filled with the reflected sizes and
// samplers use the graphics-layer default (linear/clamp, because the public API
// has no sampler-state entry yet), so pixel values are NOT meaningful here. The
// point is: real HLSL/SPIR-V from ray.fx executes on a real device and the three
// targets can be read back.
//
// Targets are imported (RayBloomSliceDesc::importedTargets) so a pixel harness
// can host.ReadTarget() them afterwards; unset entries would be transients and
// unreachable from outside the graph.
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mme_render_fixture.hpp"
#include "ray_bloom_slice.hpp"
#include "ray_script_ir.hpp"
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace mikudancestudio;
using namespace mikudancestudio::graphics;
namespace mme_api = mikudancestudio::mme;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_bloom_program: line %d: %s\n", line, what);
    return line;
}

#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

const std::filesystem::path kSourceRoot = MDS_TEST_SOURCE_DIR;

RenderTextureDesc ColorDesc(std::uint32_t width, std::uint32_t height, GraphicsFormat format) {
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

// rhi::ShaderProgram -> public ProgramDesc. Both enumerations share their order,
// so bindings and inputs copy without a table; HLSL and SPIR-V both travel so the
// same program also works on the HLSL backends.
ProgramDesc ToProgramDesc(const rhi::ShaderProgram& program, const std::string& name) {
    ProgramDesc description;
    description.name = name;
    const auto& source = program.description;
    description.vertex.stage = ShaderStage::Vertex;
    description.vertex.entry = source.vertex.entry;
    description.vertex.hlsl = source.vertex.hlsl;
    description.vertex.spirv.assign(source.vertex.spirv.data(),
                                    source.vertex.spirv.data() + source.vertex.spirv.size());
    description.pixel.stage = ShaderStage::Pixel;
    description.pixel.entry = source.pixel.entry;
    description.pixel.hlsl = source.pixel.hlsl;
    description.pixel.spirv.assign(source.pixel.spirv.data(),
                                   source.pixel.spirv.data() + source.pixel.spirv.size());
    for (const auto& binding : source.bindings) {
        ShaderBinding copy;
        copy.kind = static_cast<ShaderBindingKind>(binding.kind);
        copy.slot = binding.slot;
        copy.stages = binding.stages;
        copy.bytes = binding.bytes;
        for (const auto& member : binding.members) {
            ShaderConstantMember converted;
            converted.name = member.name;
            converted.type = static_cast<ShaderValueType>(member.type);
            converted.offset = member.offset;
            converted.count = member.count;
            copy.members.push_back(std::move(converted));
        }
        copy.srgb = binding.srgb;
        description.bindings.push_back(std::move(copy));
    }
    for (const auto& input : source.inputs) {
        ShaderVertexInput copy;
        copy.semantic = input.semantic;
        copy.semanticIndex = input.semanticIndex;
        copy.location = input.location;
        copy.offset = input.offset;
        copy.format = static_cast<ShaderVertexFormat>(input.format);
        description.inputs.push_back(std::move(copy));
    }
    description.colorOutputs = source.colorOutputs;
    return description;
}

MeshHandle CreateQuad(std::string& reason) {
    MeshDesc mesh;
    mesh.layout = VertexLayout::PositionNormalUv;
    mesh.indexFormat = IndexFormat::UInt16;
    // The compiled passes declare POSITION at offset 0 and TEXCOORD at 24, which
    // is exactly the 32-byte PositionNormalUv record.
    const float vertices[] = {-1, 1, 0, 0, 0, 1,  0, 0, 0,  1,  0, 0, 1, 1, 0, 0,
                              0,  1, 0, 1, 0, 1,  0, 0, -1, -3, 0, 0, 0, 1, 0, 2,
                              0,  1, 0, 0, 1, -3, 0, 0, 0,  1,  0, 3, 0, 1, 0, 0};
    const std::uint16_t indices[] = {0, 1, 2, 2, 1, 3};
    mesh.vertices = {vertices, sizeof vertices};
    mesh.indices = {indices, sizeof indices};
    return Graphics::CreateMesh(mesh, reason);
}

struct ConstantBinding {
    std::uint32_t slot = 0;
    ByteView bytes;
};

struct PassProgram {
    std::string name;
    ProgramHandle program;
    MaterialHandle material;
    // Keeps the zero-filled constant bytes alive until Compile records the draw.
    std::vector<std::vector<std::uint8_t>> constantStorage;
    std::vector<ConstantBinding> constants;
    std::vector<std::pair<std::uint32_t, std::string>> textures; // slot -> FX target name
};

void DestroyPassProgram(PassProgram& pass) {
    if (pass.material)
        Graphics::Destroy(pass.material);
    if (pass.program)
        Graphics::Destroy(pass.program);
    pass = {};
}

bool BuildPassProgram(const mme_api::CompiledEffect& effect, const std::string& passName,
                      PassProgram& out, std::string& reason) {
    const auto& metadata = effect.definition->metadata.passes;
    std::size_t index = metadata.size();
    for (std::size_t i = 0; i < metadata.size(); ++i)
        if (metadata[i].name == passName) {
            index = i;
            break;
        }
    if (index == metadata.size()) {
        reason = "ray_bloom_program: missing pass " + passName;
        return false;
    }
    const auto& pass = effect.passes[index];
    if (!pass.program || !pass.program->description.pixel.spirv.size()) {
        reason = "ray_bloom_program: no program for " + passName + " (" + pass.diagnostic + ")";
        return false;
    }
    out.name = passName;
    out.program = Graphics::CreateProgram(ToProgramDesc(*pass.program, "ray/" + passName), reason);
    if (!out.program)
        return false;
    MaterialDesc material;
    material.kind = MaterialKind::Program;
    material.programHandle = out.program;
    material.raster.depthTest = false;
    material.raster.depthWrite = false;
    material.raster.alphaBlend = false;
    material.raster.cull = CullMode::None;
    out.material = Graphics::CreateMaterial(material, reason);
    if (!out.material)
        return false;

    for (const auto& binding : pass.program->description.bindings) {
        if (binding.kind != rhi::ShaderBindingKind::Constants)
            continue;
        out.constantStorage.emplace_back(binding.bytes, 0);
        out.constants.push_back({binding.slot, ByteView{out.constantStorage.back().data(),
                                                        out.constantStorage.back().size()}});
    }
    // Texture slots resolve through the pass sampler table to an FX texture
    // name; the caller maps those names onto the graph handles it owns.
    for (std::size_t slot = 0; slot < pass.samplers.size(); ++slot) {
        const auto declaration = pass.samplers[slot];
        if (declaration >= effect.definition->metadata.samplers.size()) {
            reason = "ray_bloom_program: sampler metadata out of range";
            return false;
        }
        out.textures.push_back({static_cast<std::uint32_t>(slot),
                                effect.definition->metadata.samplers[declaration].texture});
    }
    return true;
}

// Filled after lowering; the recorders run during Compile, so capturing a
// pointer to it is safe and avoids copying stale handles.
struct SliceHandles {
    RenderGraphTextureHandle source;
    RenderGraphTextureHandle downsample;
    RenderGraphTextureHandle blurTemp;
    RenderGraphTextureHandle bloom;
    RenderGraphTextureHandle gbuffer[4];
};

int Run() {
    const char* rayFx = std::getenv("MDS_RAY_FX");
    if (!rayFx) {
        std::printf("ray_bloom_program skipped: set MDS_RAY_FX to a local ray.fx\n");
        return 77;
    }
    const char* dxcEnv = std::getenv("MDS_DXC");
    const std::filesystem::path dxc =
        dxcEnv ? std::filesystem::path(dxcEnv) : kSourceRoot / ".toolchain" / "dxc" / "bin" / "dxc";
    if (!std::filesystem::exists(dxc)) {
        std::printf("ray_bloom_program skipped: dxc not found at %s\n", dxc.string().c_str());
        return 77;
    }
    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("ray_bloom_program skipped: vulkan device unavailable: %s\n", reason.c_str());
        return 77;
    }

    // 1) Compile ray.fx through the MME front end and keep the three programs.
    mme_api::EffectPool pool;
    mme_api::ScheduleInput input;
    input.effects.push_back(mme_test::RenderEffect(pool, 1, std::filesystem::absolute(rayFx), dxc));
    input.objects = {{1, "/ray.x", 0, true, true, {0}, true}};
    input.assignments.effects[{0, 1, -1}] = {mme_api::Assignment::Kind::Effect, 1};
    mme_api::EffectCompiler compiler({rhi::CreateDxcSpirvCompiler({dxc}), "vulkan"});
    auto compiled = mme_test::CompileEffects(input, compiler);
    const auto& effect = *compiled.at(1);

    std::array<PassProgram, 3> passes;
    for (std::size_t i = 0; i < RayBloomPassCount(); ++i)
        if (!BuildPassProgram(effect, RayBloomPassName(i), passes[i], reason)) {
            std::printf("%s\n", reason.c_str());
            return 1;
        }
    const auto quad = CreateQuad(reason);
    CHECK(quad);
    std::printf("ray_bloom_program: compiled %u passes from ray.fx\n",
                static_cast<unsigned>(RayBloomPassCount()));

    // 2) Textures: chain source, the G-buffer stand-ins GlareDetection reads and
    //    the three imported targets the harness can read back.
    const auto source =
        Graphics::CreateRenderTexture(ColorDesc(64, 64, GraphicsFormat::Rgba16Float), reason);
    CHECK(source);
    RenderTextureHandle gbuffer[4];
    for (auto& target : gbuffer) {
        target =
            Graphics::CreateRenderTexture(ColorDesc(64, 64, GraphicsFormat::Rgba8Unorm), reason);
        CHECK(target);
    }
    RenderTextureHandle targets[3];
    for (auto& target : targets) {
        target =
            Graphics::CreateRenderTexture(ColorDesc(32, 32, GraphicsFormat::Rgba16Float), reason);
        CHECK(target);
    }
    const auto finalTarget =
        Graphics::CreateRenderTexture(ColorDesc(64, 64, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(finalTarget);

    RenderGraph graph;
    CHECK(graph.Begin(reason));
    SliceHandles handles;
    handles.source = graph.ImportTexture(source);
    for (std::size_t i = 0; i < 4; ++i)
        handles.gbuffer[i] = graph.ImportTexture(gbuffer[i]);
    const auto finalHandle = graph.ImportTexture(finalTarget);

    const auto handleFor = [&handles](const std::string& name) -> RenderGraphTextureHandle {
        if (name == "ShadingMap")
            return handles.source;
        if (name == "Gbuffer3RT")
            return handles.gbuffer[0];
        if (name == "Gbuffer4RT")
            return handles.gbuffer[1];
        if (name == "Gbuffer7RT")
            return handles.gbuffer[2];
        if (name == "Gbuffer8RT")
            return handles.gbuffer[3];
        if (name == "DownsampleMap1st")
            return handles.downsample;
        if (name == "BloomMap1stTemp")
            return handles.blurTemp;
        return {};
    };

    RayScriptIr ir;
    const auto fxRoot = std::filesystem::path(rayFx).parent_path();
    const auto readText = [](const std::filesystem::path& path) {
        std::ifstream file(path);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    };
    RayDefines defines;
    ParseRayDefines(readText(fxRoot / "ray.conf"), defines);
    ParseRayDefines(readText(fxRoot / "ray_advanced.conf"), defines);
    defines["SHADOW_BLUR_COUNT"] = 6;
    defines["SSDO_BLUR_RADIUS"] = 6;
    CHECK(ParseRayScript(readText(rayFx), defines, ir, reason));
    std::vector<RayTargetDecl> declarations;
    ParseRayTargetDeclarations(readText(fxRoot / "Shader" / "textures.fxsub"), declarations,
                               reason);
    ParseRayTargetDeclarations(readText(fxRoot / "Shader" / "PostProcessBloom.fxsub"), declarations,
                               reason);
    MergeRayTargetDeclarations(declarations, ir);

    RayBloomSliceDesc description;
    description.source = source;
    description.width = 64;
    description.height = 64;
    for (std::size_t i = 0; i < 3; ++i)
        description.importedTargets[i] = targets[i];
    // GlareDetection samples four G-buffer targets on top of ShadingMap.
    for (std::size_t i = 0; i < 4; ++i)
        description.extraSampled[0].push_back(handles.gbuffer[i]);
    for (std::size_t i = 0; i < 3; ++i) {
        const PassProgram* pass = &passes[i];
        const auto resolve = handleFor;
        const auto mesh = quad;
        description.draws[i] = [pass, resolve, mesh](RenderGraphContext& ctx) {
            for (const auto& binding : pass->constants)
                ctx.Commands().SetConstantBuffer(binding.slot, binding.bytes);
            for (const auto& texture : pass->textures) {
                ctx.Commands().SetTexture(texture.first,
                                          ctx.ResolveSampled(resolve(texture.second)));
            }
            ctx.Commands().DrawMesh(mesh, Matrix4x4{}, pass->material);
        };
    }

    RayBloomSliceResult slice;
    if (!AddRayBloomSlicePasses(graph, ir, description, slice, reason)) {
        std::printf("ray_bloom_program: slice lowering failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(slice.passCount == 3);
    // The lowering imports its own source handle; ResolveSampled maps per graph
    // handle, so sample through the slice's handle rather than the earlier import.
    handles.source = slice.source;
    handles.downsample = slice.downsample;
    handles.blurTemp = slice.blurTemp;
    handles.bloom = slice.bloom;

    // Every pass reads more than the chain input, so verify each texture name
    // the compiled program declares resolves to a real graph handle.
    for (const auto& pass : passes)
        for (const auto& texture : pass.textures) {
            if (!handleFor(texture.second)) {
                std::printf("ray_bloom_program: unresolved texture %s\n", texture.second.c_str());
                return 1;
            }
        }

    auto composite = graph.AddPass("Composite");
    composite.ReadTexture(slice.bloom);
    composite.UseColorBuffer(finalHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    graph.SetFinalOutput(finalHandle);
    CHECK(graph.End(reason));

    CommandBuffer commands;
    RenderTextureHandle compiledTarget;
    if (!graph.Compile(commands, compiledTarget, reason)) {
        std::printf("ray_bloom_program: compile failed: %s\n", reason.c_str());
        return 1;
    }
    std::printf("ray_bloom_program: graph compiled, passes=%u\n", graph.Stats().compiledPasses);
    if (!host->SubmitCommandBuffer(commands, nullptr, reason) ||
        !host->WaitForPending(15000, reason)) {
        std::printf("ray_bloom_program: submit failed: %s\n", reason.c_str());
        return 1;
    }

    // 3) Read back the three imported targets; this is the interface QA uses for
    //    analytic assertions (pure colour, impulse shape, X/Y direction).
    const std::filesystem::path evidence = kSourceRoot / "out" / "evidence" / "ray-ab";
    std::filesystem::create_directories(evidence);
    for (std::size_t i = 0; i < 3; ++i) {
        RenderTargetReadback readback;
        if (!host->ReadTarget(targets[i], readback, reason)) {
            std::printf("ray_bloom_program: readback failed: %s\n", reason.c_str());
            return 1;
        }
        CHECK(readback.width == 32 && readback.height == 32);
        CHECK(readback.format == GraphicsFormat::Rgba16Float);
        CHECK(readback.bytes.size() == 32u * 32u * 8u);
        const auto bytes = readback.bytes;
        std::ofstream raw(evidence / (std::string(RayBloomWriteTarget(i)) + ".rgba16f"),
                          std::ios::binary);
        raw.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        std::printf("ray_bloom_program: %s 32x32 rgba16f %zu bytes\n", RayBloomWriteTarget(i),
                    bytes.size());
    }
    for (auto& pass : passes)
        DestroyPassProgram(pass);
    Graphics::Destroy(quad);
    std::puts("ray_bloom_program passed (wiring only; pixel values are not asserted)");
    return 0;
}

} // namespace

int main() {
    try {
        return Run();
    } catch (const std::exception& error) {
        std::printf("ray_bloom_program: exception: %s\n", error.what());
        return 1;
    } catch (...) {
        std::printf("ray_bloom_program: unknown exception\n");
        return 1;
    }
}
