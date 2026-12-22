#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/program.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;

namespace {

int Fail(int line, const char* backend, const char* what, const std::string& detail = {}) {
    std::printf("graphics_hybrid_interop[%s]: line %d: %s%s%s\n", backend, line, what,
                detail.empty() ? "" : ": ", detail.c_str());
    return line;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, backendName, #expr, reason);                                     \
    } while (false)

bool LoadText(const char* path, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !out.empty();
}

bool LoadBytes(const char* path, std::vector<std::uint8_t>& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !out.empty();
}

struct Vertex {
    float pos[3];
    float normal[3];
    float uv[2];
};

class GBufferPass final : public RenderGraphPass {
public:
    GBufferPass(MeshHandle mesh, MaterialHandle mat, std::uint32_t w, std::uint32_t h,
                RenderGraphTextureHandle& outTarget)
        : mesh_(mesh), mat_(mat), width_(w), height_(h), outTarget_(outTarget) {}

    void Setup(RenderGraphPassBuilder& builder) override {
        RenderTextureDesc desc;
        desc.width = width_;
        desc.height = height_;
        desc.format = GraphicsFormat::Rgba16Float;
        desc.access =
            TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
        outTarget_ = builder.CreateTransientTexture(desc);
        builder.UseColorBuffer(outTarget_, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    }

    void Execute(RenderGraphContext& ctx) override {
        auto& cmd = ctx.Commands();
        cmd.SetViewport(Viewport{0, 0, width_, height_, 0.0f, 1.0f});
        cmd.DrawMesh(mesh_, Matrix4x4{}, mat_);
    }

private:
    MeshHandle mesh_;
    MaterialHandle mat_;
    std::uint32_t width_, height_;
    RenderGraphTextureHandle& outTarget_;
};

class ComputeReadRenderTargetPass final : public RenderGraphPass {
public:
    ComputeReadRenderTargetPass(ComputeProgramHandle prog, RenderGraphTextureHandle srcRenderTarget,
                                ComputeTextureHandle dstStorage, std::uint32_t w, std::uint32_t h)
        : prog_(prog), src_(srcRenderTarget), dst_(dstStorage), width_(w), height_(h) {}

    void Setup(RenderGraphPassBuilder& builder) override {
        RenderGraphComputeBindings bindings;
        bindings.graphRenderTextures.push_back({0, src_});
        bindings.graphStorageTextures.push_back({1, dst_});
        builder.DispatchCompute(prog_, bindings, (width_ + 7) / 8, (height_ + 7) / 8, 1);
    }

    void Execute(RenderGraphContext&) override {}

private:
    ComputeProgramHandle prog_;
    RenderGraphTextureHandle src_;
    ComputeTextureHandle dst_;
    std::uint32_t width_, height_;
};

class ComputeChainPass final : public RenderGraphPass {
public:
    ComputeChainPass(ComputeProgramHandle prog, ComputeTextureHandle srcSampled,
                     ComputeTextureHandle dstStorage, std::uint32_t w, std::uint32_t h)
        : prog_(prog), src_(srcSampled), dst_(dstStorage), width_(w), height_(h) {}

    void Setup(RenderGraphPassBuilder& builder) override {
        RenderGraphComputeBindings bindings;
        bindings.graphSampledComputeTextures.push_back({0, src_});
        bindings.graphStorageTextures.push_back({1, dst_});
        builder.DispatchCompute(prog_, bindings, (width_ + 7) / 8, (height_ + 7) / 8, 1);
    }

    void Execute(RenderGraphContext&) override {}

private:
    ComputeProgramHandle prog_;
    ComputeTextureHandle src_;
    ComputeTextureHandle dst_;
    std::uint32_t width_, height_;
};

class ComposePass final : public RenderGraphPass {
public:
    ComposePass(MeshHandle mesh, MaterialHandle mat, ComputeTextureHandle hybridTex,
                RenderGraphTextureHandle gbufferTex, RenderGraphTextureHandle outFinal,
                std::uint32_t w, std::uint32_t h)
        : mesh_(mesh), mat_(mat), hybrid_(hybridTex), gbuffer_(gbufferTex), out_(outFinal),
          width_(w), height_(h) {}

    void Setup(RenderGraphPassBuilder& builder) override {
        builder.ReadTexture(gbuffer_);
        builder.UseColorBuffer(out_, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    }

    void Execute(RenderGraphContext& ctx) override {
        auto& cmd = ctx.Commands();
        cmd.SetViewport(Viewport{0, 0, width_, height_, 0.0f, 1.0f});
        cmd.SetTexture(0, hybrid_);
        cmd.SetTexture(1, ctx.ResolveSampled(gbuffer_));
        cmd.DrawMesh(mesh_, Matrix4x4{}, mat_);
    }

private:
    MeshHandle mesh_;
    MaterialHandle mat_;
    ComputeTextureHandle hybrid_;
    RenderGraphTextureHandle gbuffer_;
    RenderGraphTextureHandle out_;
    std::uint32_t width_, height_;
};

int RunBackend(GraphicsDeviceType deviceType, const char* backendName, bool verifyPixels) {
    constexpr std::uint32_t kWidth = 32;
    constexpr std::uint32_t kHeight = 32;

    std::string reason;
    auto host = GraphicsHost::CreateOffscreen(kWidth, kHeight, deviceType, reason);
    if (!host) {
        if (deviceType == GraphicsDeviceType::Vulkan) {
            host = GraphicsHost::CreateOffscreenSoftware(kWidth, kHeight, deviceType, reason);
        }
        if (!host) {
            std::printf("graphics_hybrid_interop[%s]: skipped (%s)\n", backendName, reason.c_str());
            return 77;
        }
    }
    GraphicsHost::BindScope bind(*host);
    const auto info = Graphics::Info();
    if (!info.features.compute ||
        !info.QueryFormat(GraphicsFormat::Rgba16Float, FormatUsage::Render).render) {
        std::printf("graphics_hybrid_interop[%s]: skipped (missing compute or Rgba16Float)\n",
                    backendName);
        return 77;
    }

    std::string hlsl;
    CHECK(LoadText(MDS_HYBRID_INTEROP_HLSL, hlsl));

    const std::vector<Vertex> quadVerts = {
        {{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f}},
        {{-1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f}},
        {{1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f}},
        {{1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 1.0f}},
    };
    const std::vector<std::uint16_t> quadIndices = {0, 1, 2, 0, 2, 3};
    MeshDesc meshDesc;
    meshDesc.layout = VertexLayout::PositionNormalUv;
    meshDesc.indexFormat = IndexFormat::UInt16;
    meshDesc.vertices = {quadVerts.data(), quadVerts.size() * sizeof(Vertex)};
    meshDesc.indices = {quadIndices.data(), quadIndices.size() * sizeof(std::uint16_t)};
    const auto quad = Graphics::CreateMesh(meshDesc, reason);
    CHECK(quad);

    const std::vector<ShaderVertexInput> stdInputs = {
        {"POSITION", 0, 0, 0, ShaderVertexFormat::Float3},
        {"NORMAL", 0, 1, 12, ShaderVertexFormat::Float3},
        {"TEXCOORD", 0, 2, 24, ShaderVertexFormat::Float2},
    };

    ProgramDesc gbufferProgDesc;
    gbufferProgDesc.name = "hybrid_interop_gbuffer";
    gbufferProgDesc.vertex = {ShaderStage::Vertex, "vs_main", hlsl, {}};
    gbufferProgDesc.pixel = {ShaderStage::Pixel, "ps_gbuffer", hlsl, {}};
    gbufferProgDesc.inputs = stdInputs;
    gbufferProgDesc.colorOutputs = {4};
#ifdef MDS_HYBRID_INTEROP_VS_SPV
    CHECK(LoadBytes(MDS_HYBRID_INTEROP_VS_SPV, gbufferProgDesc.vertex.spirv));
    CHECK(LoadBytes(MDS_HYBRID_INTEROP_GBUFFER_PS_SPV, gbufferProgDesc.pixel.spirv));
#endif
    const auto gbufferProg = Graphics::CreateProgram(gbufferProgDesc, reason);
    CHECK(gbufferProg);

    ProgramDesc composeProgDesc;
    composeProgDesc.name = "hybrid_interop_compose";
    composeProgDesc.vertex = {ShaderStage::Vertex, "vs_main", hlsl, {}};
    composeProgDesc.pixel = {ShaderStage::Pixel, "ps_compose", hlsl, {}};
    composeProgDesc.inputs = stdInputs;
    composeProgDesc.colorOutputs = {4};
    {
        ShaderBinding t0;
        t0.kind = ShaderBindingKind::Texture;
        t0.slot = 0;
        t0.stages = 2;
        ShaderBinding t1;
        t1.kind = ShaderBindingKind::Texture;
        t1.slot = 1;
        t1.stages = 2;
        ShaderBinding s0;
        s0.kind = ShaderBindingKind::Sampler;
        s0.slot = 0;
        s0.stages = 2;
        s0.filter = SamplerFilterMode::Point;
        s0.address = SamplerAddressMode::Clamp;
        composeProgDesc.bindings = {t0, t1, s0};
    }
#ifdef MDS_HYBRID_INTEROP_VS_SPV
    CHECK(LoadBytes(MDS_HYBRID_INTEROP_VS_SPV, composeProgDesc.vertex.spirv));
    CHECK(LoadBytes(MDS_HYBRID_INTEROP_COMPOSE_PS_SPV, composeProgDesc.pixel.spirv));
#endif
    const auto composeProg = Graphics::CreateProgram(composeProgDesc, reason);
    CHECK(composeProg);

    auto makeRasterMat = [&](ProgramHandle prog) {
        MaterialDesc desc;
        desc.kind = MaterialKind::Program;
        desc.programHandle = prog;
        desc.raster.depthTest = false;
        desc.raster.depthWrite = false;
        desc.raster.alphaBlend = false;
        desc.raster.cull = CullMode::None;
        return Graphics::CreateMaterial(desc, reason);
    };
    const auto gbufferMat = makeRasterMat(gbufferProg);
    const auto composeMat = makeRasterMat(composeProg);
    CHECK(gbufferMat);
    CHECK(composeMat);

    auto makeComputeProg = [&](const char* name, const char* entry, const char* spvPath) {
        ComputeProgramDesc desc;
        desc.name = name;
        desc.entry = entry;
        desc.hlsl = hlsl;
#ifdef MDS_HYBRID_INTEROP_STAGE_A_SPV
        if (spvPath && !LoadBytes(spvPath, desc.spirv))
            return ComputeProgramHandle{};
#else
        (void)spvPath;
#endif
        ShaderBinding src;
        src.kind = ShaderBindingKind::Texture;
        src.slot = 0;
        src.stages = 4;
        ShaderBinding dst;
        dst.kind = ShaderBindingKind::StorageTexture;
        dst.slot = 1;
        dst.stages = 4;
        desc.bindings = {src, dst};
        return Graphics::CreateComputeProgram(desc, reason);
    };
#ifdef MDS_HYBRID_INTEROP_STAGE_A_SPV
    const auto csA = makeComputeProg("hybrid_cs_a", "cs_stage_a", MDS_HYBRID_INTEROP_STAGE_A_SPV);
    const auto csB = makeComputeProg("hybrid_cs_b", "cs_stage_b", MDS_HYBRID_INTEROP_STAGE_B_SPV);
#else
    const auto csA = makeComputeProg("hybrid_cs_a", "cs_stage_a", nullptr);
    const auto csB = makeComputeProg("hybrid_cs_b", "cs_stage_b", nullptr);
#endif
    CHECK(csA);
    CHECK(csB);

    const auto stageA =
        Graphics::CreateComputeTexture({kWidth, kHeight, GraphicsFormat::Rgba16Float}, reason);
    const auto stageB =
        Graphics::CreateComputeTexture({kWidth, kHeight, GraphicsFormat::Rgba16Float}, reason);
    CHECK(stageA);
    CHECK(stageB);

    RenderTextureDesc finalDesc;
    finalDesc.width = kWidth;
    finalDesc.height = kHeight;
    finalDesc.format = GraphicsFormat::Rgba8Unorm;
    finalDesc.access =
        TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    const auto finalRt = Graphics::CreateRenderTexture(finalDesc, reason);
    CHECK(finalRt);

    RenderGraphOptions opts;
    opts.allowPassCulling = true;
    opts.nativePassBatching = false;
    RenderGraph graph(*host, opts);
    CHECK(graph.Begin(reason));

    const auto gStageA = graph.ImportComputeTexture(stageA);
    const auto gStageB = graph.ImportComputeTexture(stageB);
    const auto gFinal = graph.ImportTexture(finalRt);
    CHECK(gStageA);
    CHECK(gStageB);
    CHECK(gFinal);

    RenderGraphTextureHandle gGBuffer{};
    graph.AddPass<GBufferPass>("GBufferHdrPass", quad, gbufferMat, kWidth, kHeight, gGBuffer);
    graph.AddPass<ComputeReadRenderTargetPass>("ComputeReadGBufferPass", csA, gGBuffer, gStageA,
                                               kWidth, kHeight);
    graph.AddPass<ComputeChainPass>("ComputeChainHdrPass", csB, gStageA, gStageB, kWidth, kHeight);
    graph.AddPass<ComposePass>("GraphicsSampleComputePass", quad, composeMat, gStageB, gGBuffer,
                               gFinal, kWidth, kHeight);
    graph.SetFinalOutput(gFinal);
    CHECK(graph.End(reason));

    GraphicsFence fence;
    const auto exec = graph.Execute(&fence, &reason);
    CHECK(exec);
    if (fence.IsValid())
        CHECK(fence.Wait(15000));

    const auto stats = graph.Stats();
    CHECK(stats.computePasses == 2);
    CHECK(stats.persistentTextures >= 1);

    if (verifyPixels) {
        RenderTargetReadback rb;
        CHECK(host->ReadTarget(finalRt, rb, reason));
        CHECK(rb.width == kWidth && rb.height == kHeight &&
              rb.bytes.size() == kWidth * kHeight * 4);
        const std::size_t mid = (kHeight / 2 * kWidth + kWidth / 2) * 4;
        const int r = rb.bytes[mid + 0];
        const int g = rb.bytes[mid + 1];
        const int b = rb.bytes[mid + 2];
        const int a = rb.bytes[mid + 3];
        // Expected: (0.75, 0.40, 0.60 + 0.25 = 0.85, 1.0) -> (191, 102, 217, 255)
        if (std::abs(r - 191) > 3 || std::abs(g - 102) > 3 || std::abs(b - 217) > 3 ||
            std::abs(a - 255) > 2) {
            std::printf("graphics_hybrid_interop[%s]: pixel mismatch got=(%d,%d,%d,%d) "
                        "expected=(191,102,217,255)\n",
                        backendName, r, g, b, a);
            return 1;
        }
        std::printf("graphics_hybrid_interop[%s]: PASS rgba=(%d,%d,%d,%d)\n", backendName, r, g, b,
                    a);
    } else {
        std::printf("graphics_hybrid_interop[%s]: PASS (contract)\n", backendName);
    }

    Graphics::Destroy(finalRt);
    Graphics::Destroy(stageB);
    Graphics::Destroy(stageA);
    Graphics::Destroy(csB);
    Graphics::Destroy(csA);
    Graphics::Destroy(composeMat);
    Graphics::Destroy(gbufferMat);
    Graphics::Destroy(composeProg);
    Graphics::Destroy(gbufferProg);
    Graphics::Destroy(quad);
    return 0;
}

} // namespace

int main() {
    int rc = RunBackend(GraphicsDeviceType::Null, "null", false);
    if (rc != 0)
        return rc;

    int gpuPassed = 0;
    const struct {
        GraphicsDeviceType type;
        const char* name;
    } backends[] = {
#ifdef _WIN32
        {GraphicsDeviceType::Direct3D11, "d3d11"},
        {GraphicsDeviceType::Direct3D12, "d3d12"},
#endif
        {GraphicsDeviceType::Vulkan, "vulkan"},
    };
    for (const auto& b : backends) {
        rc = RunBackend(b.type, b.name, true);
        if (rc == 0)
            ++gpuPassed;
        else if (rc != 77)
            return rc;
    }
    if (gpuPassed == 0) {
        std::printf("graphics_hybrid_interop: no GPU compute backend available\n");
        return 77;
    }
    return 0;
}
