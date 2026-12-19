#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_scene.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

using namespace mikudancestudio::graphics;

namespace {
int Fail(int line, const char* what) {
    std::printf("graphics_shadow_graph: line %d: %s\n", line, what);
    return line;
}
#define CHECK(expression)                                                                          \
    do {                                                                                           \
        if (!(expression))                                                                         \
            return Fail(__LINE__, #expression);                                                    \
    } while (false)

void SavePpm(const std::filesystem::path& path, const RenderTargetReadback& image) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << image.width << ' ' << image.height << "\n255\n";
    const std::size_t stride = 4;
    for (std::size_t i = 0; i + 3 < image.bytes.size(); i += stride) {
        if (image.format == GraphicsFormat::R32Float) {
            float depth = 0;
            std::memcpy(&depth, image.bytes.data() + i, 4);
            const auto byte = static_cast<char>(std::clamp(depth, 0.f, 1.f) * 255.f);
            out.put(byte);
            out.put(byte);
            out.put(byte);
        } else if (image.format == GraphicsFormat::Depth32FloatStencil8) {
            float depth = 0;
            std::memcpy(&depth, image.bytes.data() + i, 4);
            const auto byte = static_cast<char>(std::clamp(depth, 0.f, 1.f) * 255.f);
            out.put(byte);
            out.put(byte);
            out.put(byte);
        } else if (image.format == GraphicsFormat::Depth24Stencil8) {
            const auto byte = static_cast<char>(image.bytes[i]);
            out.put(byte);
            out.put(byte);
            out.put(byte);
        } else {
            out.write(reinterpret_cast<const char*>(image.bytes.data() + i), 3);
        }
    }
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
        !LoadSpirv(MDS_SHADOW_DEBUG_PS_SPV, pixelSpirv)) {
        reason = "test_spirv_missing";
        return {};
    }
    ProgramDesc program;
    program.name = "shadow_debug";
    program.vertex.stage = ShaderStage::Vertex;
    program.vertex.entry = "vs_main";
    program.vertex.spirv = std::move(vertexSpirv);
    program.pixel.stage = ShaderStage::Pixel;
    program.pixel.entry = "ps_main";
    program.pixel.spirv = std::move(pixelSpirv);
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
#endif

} // namespace

int main() {
    const char* model = std::getenv("MDS_TEST_MODEL");
    const char* assets = std::getenv("MDS_TEST_ASSETS");
    const char* output = std::getenv("MDS_SHADOW_OUTPUT_DIR");
    if (!model || !assets || !std::filesystem::exists(model) || !std::filesystem::exists(assets)) {
        std::printf("graphics_shadow_graph skipped: inputs missing\n");
        return 77;
    }
    std::string reason;
    GraphicsSceneDesc description;
    description.modelPath = model;
    description.assetsDirectory = assets;
    description.width = 256;
    description.height = 256;
    auto scene = GraphicsScene::Load(description, reason);
    if (!scene) {
        std::printf("graphics_shadow_graph skipped: %s\n", reason.c_str());
        return 77;
    }
    auto host = GraphicsHost::CreateOffscreen(256, 256, GraphicsDeviceType::Vulkan, reason);
    if (!host) {
        std::printf("graphics_shadow_graph skipped: %s\n", reason.c_str());
        return 77;
    }
    SceneFrame shadowFrame;
    RenderTextureHandle shadowTarget;
    if (!scene->BuildShadowFrame(shadowFrame, shadowTarget, reason)) {
        std::printf("graphics_shadow_graph shadow build failed: %s\n", reason.c_str());
        return 1;
    }
    GraphicsFence fence;
    if (!host->SubmitFrame(shadowFrame, &fence, reason)) {
        std::printf("graphics_shadow_graph submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(fence.Wait(10000));
    RenderTargetReadback readback;
    if (!host->ReadTarget(shadowTarget, readback, reason)) {
        std::printf("graphics_shadow_graph readback failed: %s\n", reason.c_str());
        return 1;
    }
    if (readback.bytes.empty()) {
        std::printf("graphics_shadow_graph empty shadow readback\n");
        return 1;
    }
    std::size_t shadowCoverage = 0;
    if (readback.format == GraphicsFormat::R32Float) {
        for (std::size_t i = 0; i + 3 < readback.bytes.size(); i += 4) {
            float value = 0;
            std::memcpy(&value, readback.bytes.data() + i, 4);
            if (value < 0.999f)
                ++shadowCoverage;
        }
    }
    if (!shadowCoverage) {
        std::printf("graphics_shadow_graph shadow map has no caster coverage\n");
        return 1;
    }
    if (output) {
        std::filesystem::create_directories(output);
        SavePpm(std::filesystem::path(output) / "shadow.ppm", readback);
    }

    RenderTextureDesc shadowDescription;
    shadowDescription.width = readback.width;
    shadowDescription.height = readback.height;
    shadowDescription.format = readback.format;
    shadowDescription.access =
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    if (!host->RegisterTarget(shadowTarget, shadowDescription, reason)) {
        std::printf("graphics_shadow_graph register target failed: %s\n", reason.c_str());
        return 1;
    }
#ifdef MDS_RENDER_GRAPH_EFFECT_VS_SPV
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
    const auto materialHandle = Graphics::CreateMaterial(material, reason);
    CHECK(materialHandle);

    RenderTextureDesc finalDescription = shadowDescription;
    finalDescription.format = GraphicsFormat::Rgba8Unorm;
    const auto finalTarget = Graphics::CreateRenderTexture(finalDescription, reason);
    CHECK(finalTarget);
    RenderGraph graph;
    graph.SetSceneNamespace(shadowFrame.RenderSceneId());
    CHECK(graph.Begin(reason));
    const auto shadowHandle = graph.ImportTexture(shadowTarget);
    const auto finalHandle = graph.ImportTexture(finalTarget);
    auto pass = graph.AddPass("debug_shadow");
    pass.UseColorBuffer(finalHandle, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    pass.ReadTexture(shadowHandle);
    pass.SetRenderFunc([shadowHandle, meshHandle, materialHandle](RenderGraphContext& ctx) {
        static const float tint[4] = {1, 1, 1, 1};
        ctx.Commands().SetConstantBuffer(0, ByteView{tint, sizeof tint});
        ctx.Commands().SetTexture(0, ctx.ResolveSampled(shadowHandle));
        ctx.Commands().DrawMesh(meshHandle, Matrix4x4{}, materialHandle);
    });
    graph.SetFinalOutput(finalHandle);
    CHECK(graph.End(reason));
    CommandBuffer commands;
    RenderTextureHandle compiledTarget;
    CHECK(graph.Compile(commands, compiledTarget, reason));
    GraphicsFence mainFence;
    if (!host->SubmitCommandBuffer(commands, &mainFence, reason)) {
        std::printf("graphics_shadow_graph main submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(mainFence.Wait(10000));
    RenderTargetReadback mainReadback;
    if (!host->ReadTarget(finalTarget, mainReadback, reason)) {
        std::printf("graphics_shadow_graph main readback failed: %s\n", reason.c_str());
        return 1;
    }
    std::size_t mainCoverage = 0;
    for (std::size_t i = 0; i + 3 < mainReadback.bytes.size(); i += 4)
        if (mainReadback.bytes[i] < 250)
            ++mainCoverage;
    if (!mainCoverage) {
        std::printf("graphics_shadow_graph main graph did not sample shadow\n");
        return 1;
    }
    double difference = 0;
    std::size_t compared = 0;
    if (readback.format == GraphicsFormat::R32Float) {
        for (std::size_t i = 0; i + 3 < readback.bytes.size() && i + 3 < mainReadback.bytes.size();
             i += 4) {
            float value = 0;
            std::memcpy(&value, readback.bytes.data() + i, 4);
            const auto reference = static_cast<std::uint8_t>(std::clamp(value, 0.f, 1.f) * 255.f);
            difference += std::abs(int(reference) - int(mainReadback.bytes[i]));
            ++compared;
        }
    }
    const double meanDifference = compared ? difference / double(compared) : 255.0;
    if (meanDifference > 2.0) {
        std::printf("graphics_shadow_graph A/B mean diff too large: %.3f\n", meanDifference);
        return 1;
    }
    if (output)
        SavePpm(std::filesystem::path(output) / "main-debug.ppm", mainReadback);
    std::printf("graphics_shadow_graph coverage shadow=%zu main=%zu mean_diff=%.3f\n",
                shadowCoverage, mainCoverage, meanDifference);
    Graphics::Destroy(meshHandle);
    Graphics::Destroy(materialHandle);
    Graphics::Destroy(program);
    Graphics::Destroy(finalTarget);
#endif

    // Full-scene A/B: legacy internal self-shadow vs external ShadowGraph
    // shadow target.
    SceneFrame legacyFrame;
    if (!scene->BuildLegacy(legacyFrame, reason)) {
        std::printf("graphics_shadow_graph legacy build failed: %s\n", reason.c_str());
        return 1;
    }
    GraphicsFence legacyFence;
    if (!host->SubmitFrame(legacyFrame, &legacyFence, reason)) {
        std::printf("graphics_shadow_graph legacy submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(legacyFence.Wait(10000));
    RenderTargetReadback legacyReadback;
    if (!host->ReadTarget(legacyFrame, legacyReadback, reason)) {
        std::printf("graphics_shadow_graph legacy readback failed: %s\n", reason.c_str());
        return 1;
    }
    if (output)
        SavePpm(std::filesystem::path(output) / "legacy.ppm", legacyReadback);

    SceneFrame fullMainFrame;
    SceneFrame fullShadowFrame;
    if (!scene->BuildWithShadowGraph(fullMainFrame, fullShadowFrame, reason, true)) {
        std::printf("graphics_shadow_graph full shadow build failed: %s\n", reason.c_str());
        return 1;
    }
    // Attach the producer; SubmitFrame must submit and wait for the shadow
    // frame before the consumer on the shared SceneRenderer namespace.
    fullMainFrame.AttachShadowFrame(std::move(fullShadowFrame));
    GraphicsFence fullMainFence;
    if (!host->SubmitFrame(fullMainFrame, &fullMainFence, reason)) {
        std::printf("graphics_shadow_graph full main submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(fullMainFence.Wait(10000));
    RenderTargetReadback fullMainReadback;
    if (!host->ReadTarget(fullMainFrame, fullMainReadback, reason)) {
        std::printf("graphics_shadow_graph full main readback failed: %s\n", reason.c_str());
        return 1;
    }
    if (output)
        SavePpm(std::filesystem::path(output) / "main-full.ppm", fullMainReadback);
    if (legacyReadback.bytes.size() != fullMainReadback.bytes.size()) {
        std::printf("graphics_shadow_graph full A/B size mismatch\n");
        return 1;
    }
    long long sceneDifference = 0;
    for (std::size_t i = 0; i < legacyReadback.bytes.size(); ++i)
        sceneDifference += std::abs(int(legacyReadback.bytes[i]) - int(fullMainReadback.bytes[i]));
    const double sceneMean = double(sceneDifference) / double(legacyReadback.bytes.size());
    std::printf("graphics_shadow_graph full-scene A/B mean_diff=%.3f\n", sceneMean);
    if (sceneMean > 2.0) {
        std::printf("graphics_shadow_graph full-scene A/B mismatch\n");
        return 1;
    }

    // Full scene replayed through a class-based SceneRenderGraph pass.
    SceneRenderGraph sceneGraph;
    if (!sceneGraph.BeginSceneFrame(fullMainFrame, reason)) {
        std::printf("graphics_shadow_graph SceneRenderGraph begin failed: %s\n", reason.c_str());
        return 1;
    }
    SceneDrawList emptyDraws;
    sceneGraph.SetDrawList(&emptyDraws);
    sceneGraph.CollectPasses();
    if (!sceneGraph.End(reason)) {
        std::printf("graphics_shadow_graph SceneRenderGraph end failed: %s\n", reason.c_str());
        return 1;
    }
    CommandBuffer graphCommands;
    RenderTextureHandle graphFinal;
    if (!sceneGraph.Compile(graphCommands, graphFinal, reason)) {
        std::printf("graphics_shadow_graph SceneRenderGraph compile failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(sceneGraph.Stats().declaredPasses >= 2);
    GraphicsFence graphFence;
    if (!host->SubmitCommandBuffer(graphCommands, &graphFence, reason)) {
        std::printf("graphics_shadow_graph SceneRenderGraph submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(graphFence.Wait(10000));
    RenderTargetReadback graphReadback;
    if (!host->ReadTarget(graphFinal, graphReadback, reason)) {
        std::printf("graphics_shadow_graph SceneRenderGraph read failed: %s\n", reason.c_str());
        return 1;
    }
    if (output)
        SavePpm(std::filesystem::path(output) / "graph-main.ppm", graphReadback);
    if (graphReadback.bytes.size() != fullMainReadback.bytes.size()) {
        std::printf("graphics_shadow_graph SceneRenderGraph size mismatch\n");
        return 1;
    }
    long long graphDifference = 0;
    for (std::size_t i = 0; i < graphReadback.bytes.size(); ++i)
        graphDifference += std::abs(int(graphReadback.bytes[i]) - int(fullMainReadback.bytes[i]));
    const double graphMean = double(graphDifference) / double(graphReadback.bytes.size());
    std::printf("graphics_shadow_graph SceneRenderGraph mean_diff=%.3f\n", graphMean);
    if (graphMean > 0.1) {
        std::printf("graphics_shadow_graph SceneRenderGraph mean diff too large: %.3f\n",
                    graphMean);
        return 1;
    }

    SceneFrame r32MainFrame;
    SceneFrame r32ShadowFrame;
    if (!scene->BuildWithShadowGraph(r32MainFrame, r32ShadowFrame, reason, true, false)) {
        std::printf("graphics_shadow_graph r32 external build failed: %s\n", reason.c_str());
        return 1;
    }
    r32MainFrame.AttachShadowFrame(std::move(r32ShadowFrame));
    GraphicsFence r32Fence;
    if (!host->SubmitFrame(r32MainFrame, &r32Fence, reason)) {
        std::printf("graphics_shadow_graph r32 external submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(r32Fence.Wait(10000));
    RenderTargetReadback r32Readback;
    if (!host->ReadTarget(r32MainFrame, r32Readback, reason)) {
        std::printf("graphics_shadow_graph r32 external read failed: %s\n", reason.c_str());
        return 1;
    }
    if (output)
        SavePpm(std::filesystem::path(output) / "r32-external-main.ppm", r32Readback);

    SceneFrame depthMainFrame;
    SceneFrame depthShadowFrame;
    if (!scene->BuildWithShadowGraph(depthMainFrame, depthShadowFrame, reason, true, true)) {
        std::printf("graphics_shadow_graph depth build failed: %s\n", reason.c_str());
        return 1;
    }
    depthMainFrame.AttachShadowFrame(std::move(depthShadowFrame));
    GraphicsFence depthFence;
    if (!host->SubmitFrame(depthMainFrame, &depthFence, reason)) {
        std::printf("graphics_shadow_graph depth submit failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(depthFence.Wait(10000));
    RenderTargetReadback depthReadback;
    if (!host->ReadTarget(depthMainFrame, depthReadback, reason)) {
        std::printf("graphics_shadow_graph depth main read failed: %s\n", reason.c_str());
        return 1;
    }
    if (output)
        SavePpm(std::filesystem::path(output) / "depth-only-main.ppm", depthReadback);
    RenderTargetReadback depthShadowReadback;
    if (!host->ReadTarget(RenderTextureHandle{3}, depthShadowReadback, reason)) {
        std::printf("graphics_shadow_graph depth shadow read failed: %s\n", reason.c_str());
        return 1;
    }
    if (depthShadowReadback.bytes.empty()) {
        std::printf("graphics_shadow_graph empty depth shadow readback\n");
        return 1;
    }
    std::printf("graphics_shadow_graph depth shadow bytes=%zu format=%d\n",
                depthShadowReadback.bytes.size(), int(depthShadowReadback.format));
    if (output)
        SavePpm(std::filesystem::path(output) / "depth-shadow.ppm", depthShadowReadback);
    if (depthReadback.bytes.size() != r32Readback.bytes.size()) {
        std::printf("graphics_shadow_graph depth-only size mismatch\n");
        return 1;
    }
    long long depthDifference = 0;
    for (std::size_t i = 0; i < depthReadback.bytes.size(); ++i)
        depthDifference += std::abs(int(depthReadback.bytes[i]) - int(r32Readback.bytes[i]));
    const double depthMean = double(depthDifference) / double(depthReadback.bytes.size());
    std::printf("graphics_shadow_graph depth-only mean_diff=%.3f\n", depthMean);
    if (depthMean > 4.0) {
        std::printf("graphics_shadow_graph depth-only A/B mismatch\n");
        return 1;
    }

    std::printf("graphics_shadow_graph passed (shadow %ux%u, bytes %zu)\n", readback.width,
                readback.height, readback.bytes.size());
    return 0;
}
