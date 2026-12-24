#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_pt_preview_svgf.hpp"

#include "rt_preview_svgf_fixture_hlsl.hpp"
#if defined(MDS_SVGF_FIXTURE_SPIRV)
#include "rt_preview_svgf_fixture_spirv.hpp"
#endif

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;

constexpr unsigned kSize = 64;
constexpr unsigned kPixels = kSize * kSize;

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::printf("rt_preview_svgf:%d: %s (%s)\n", __LINE__, #expr, reason.c_str());         \
            return false;                                                                          \
        }                                                                                          \
    } while (false)

struct alignas(16) FixtureParams {
    float eyeX = 0, eyeY = 0;
    std::uint32_t frame = 0, padding = 0;
};

struct Fixture {
    std::array<ComputeTextureHandle, 3> inputs{};
    GraphicsBufferHandle params{};
    ComputeProgramHandle program{};

    ~Fixture() {
        if (program)
            Graphics::Destroy(program);
        if (params)
            Graphics::Destroy(params);
        for (const auto input : inputs) {
            if (input)
                Graphics::Destroy(input);
        }
    }

    bool Build(std::string& reason) {
        for (auto& input : inputs) {
            input =
                Graphics::CreateComputeTexture({kSize, kSize, GraphicsFormat::Rgba16Float}, reason);
            CHECK(input);
        }
        params = Graphics::CreateBuffer({BufferUsage::Constant, sizeof(FixtureParams)}, {}, reason);
        CHECK(params);

        ComputeProgramDesc desc;
        desc.name = "rt_preview_svgf_fixture";
        desc.entry = "main";
        using namespace mikudancestudio::rhi;
        desc.hlsl.assign(reinterpret_cast<const char*>(hlsl::rt_preview_svgf_fixture),
                         hlsl::rt_preview_svgf_fixture_size);
#if defined(MDS_SVGF_FIXTURE_SPIRV)
        const auto* spv = reinterpret_cast<const std::uint8_t*>(spirv::rt_preview_svgf_fixture);
        desc.spirv.assign(spv, spv + sizeof(spirv::rt_preview_svgf_fixture));
#endif
        for (unsigned slot = 0; slot < inputs.size(); ++slot) {
            ShaderBinding binding;
            binding.kind = ShaderBindingKind::StorageTexture;
            binding.slot = slot;
            binding.stages = 4; // compute
            desc.bindings.push_back(binding);
        }
        ShaderBinding constants;
        constants.kind = ShaderBindingKind::Constants;
        constants.slot = 3;
        constants.stages = 4;
        constants.bytes = sizeof(FixtureParams);
        desc.bindings.push_back(constants);
        program = Graphics::CreateComputeProgram(desc, reason);
        CHECK(program);
        return true;
    }

    bool Execute(GraphicsHost& host, RayPTPreviewSvgfResources& svgf, RayPTCamera camera,
                 unsigned frame, bool allowHistory, unsigned filmSamples,
                 std::vector<float>& length, std::string& reason) const {
        const FixtureParams values{camera.eye[0], camera.eye[1], frame};
        CHECK(Graphics::WriteBuffer(params, {&values, sizeof(values)}, reason));
        CHECK(svgf.UpdateParams(camera, 1.0f, reason, allowHistory, filmSamples));
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        RenderGraphComputeBindings bindings;
        for (unsigned slot = 0; slot < inputs.size(); ++slot) {
            CHECK(graph.ImportComputeTexture(inputs[slot]));
            bindings.graphStorageTextures.push_back({slot, inputs[slot]});
        }
        bindings.buffers.push_back({3, graph.ImportBuffer(params)});
        graph.AddPass("svgf.fixture").DispatchCompute(program, bindings, kSize / 8, kSize / 8, 1);
        CHECK(AddRayPTPreviewSvgfPasses(graph, svgf, inputs[0], inputs[1], inputs[2]));
        CHECK(graph.End(reason));
        CommandBuffer commands;
        RenderTextureHandle finalTarget;
        CHECK(graph.Compile(commands, finalTarget, reason));
        CHECK(host.SubmitCommandBuffer(commands, nullptr, reason));
        CHECK(host.WaitForPending(10000, reason));
        svgf.CommitFrame();
        CHECK(svgf.ReadHistoryLength(length, reason));
        CHECK(length.size() == kPixels);
        return true;
    }
};

bool ExpectLength(const std::vector<float>& length, unsigned x, unsigned y, float expected,
                  const char* context) {
    const auto value = length[y * kSize + x];
    if (std::abs(value - expected) <= 0.01f)
        return true;
    std::printf("rt_preview_svgf: %s at (%u, %u): expected length %.2f, got %.2f\n", context, x, y,
                expected, value);
    return false;
}

bool Run(GraphicsHost& host, std::string& reason) {
    const auto binding = host.Bind();
    Fixture fixture;
    RayPTPreviewSvgfResources svgf;
    CHECK(fixture.Build(reason));
    CHECK(svgf.Build(kSize, kSize, reason));

    RayPTCamera camera;
    camera.eye = {0.0f, 0.0f, 0.0f};
    camera.target = {0.0f, 0.0f, 1.0f};
    camera.orthographicHalfHeight = 1.0f;
    std::vector<float> length;
    CHECK(fixture.Execute(host, svgf, camera, 0, true, 1, length, reason));
    CHECK(ExpectLength(length, 16, 16, 1.0f, "first surface sample"));
    CHECK(ExpectLength(length, 28, 28, 0.0f, "first-frame guide miss"));
    std::vector<std::uint8_t> rgba;
    CHECK(svgf.ReadOutputRgba(rgba, reason));
    CHECK(rgba.size() == kPixels * 4);
    CHECK(rgba[4 * (28 * kSize + 28) + 3] == 0);
    CHECK(rgba[4 * (16 * kSize + 16) + 3] == 255);

    // Pan by (16, 8) world-oriented pixels, preserving rotation/projection.
    // Current screen (x, y) reprojects to previous screen (x+16, y-8).
    camera.eye[0] = camera.target[0] = 0.5f;
    camera.eye[1] = camera.target[1] = 0.25f;
    CHECK(fixture.Execute(host, svgf, camera, 1, true, 1, length, reason));
    CHECK(ExpectLength(length, 24, 24, 2.0f, "overlapping surface after pan"));
    CHECK(ExpectLength(length, 12, 36, 1.0f, "patch exposed by a reprojected miss"));
    CHECK(ExpectLength(length, 28, 28, 2.0f, "old screen-space miss now has usable history"));
    CHECK(ExpectLength(length, 56, 24, 1.0f, "newly visible beyond the old view"));
    CHECK(ExpectLength(length, 36, 12, 1.0f, "depth rejection with matching normal"));
    CHECK(ExpectLength(length, 20, 52, 1.0f, "normal rejection at the same world position"));
    CHECK(ExpectLength(length, 36, 28, 1.0f, "albedo rejection with matching geometry/material"));
    CHECK(ExpectLength(length, 4, 20, 1.0f, "material rejection with matching geometry/albedo"));
    CHECK(ExpectLength(length, 36, 36, 2.0f, "unchanged neighbor of albedo patch"));
    CHECK(ExpectLength(length, 12, 20, 2.0f, "unchanged neighbor of material patch"));
    CHECK(ExpectLength(length, 52, 52, 0.0f, "non-reusable guide despite opaque film"));

    // The stationary tracer film already contains four spp. Its resolve must
    // match a fresh filter with the same film, not accumulate the last frame twice.
    CHECK(fixture.Execute(host, svgf, camera, 2, false, 4, length, reason));
    CHECK(ExpectLength(length, 24, 24, 4.0f, "stationary film seeds its own sample count"));
    CHECK(svgf.ReadOutputRgba(rgba, reason));
    RayPTPreviewSvgfResources fresh;
    CHECK(fresh.Build(kSize, kSize, reason));
    CHECK(fixture.Execute(host, fresh, camera, 2, false, 4, length, reason));
    std::vector<std::uint8_t> expectedRgba;
    CHECK(fresh.ReadOutputRgba(expectedRgba, reason));
    CHECK(rgba.size() == kPixels * 4 && expectedRgba.size() == rgba.size());
    for (std::size_t i = 0; i < rgba.size(); ++i) {
        if (std::abs(int(rgba[i]) - int(expectedRgba[i])) > 1) {
            std::printf("rt_preview_svgf: stationary resolve differs at (%zu, %zu) channel %zu: "
                        "got %u, fresh %u\n",
                        i / 4 % kSize, i / 4 / kSize, i % 4, unsigned(rgba[i]),
                        unsigned(expectedRgba[i]));
            return false;
        }
    }

    // Re-enable history with the identical pose/geometry: the only reason
    // not to reuse now is the explicit invalidation.
    svgf.InvalidateHistory();
    CHECK(fixture.Execute(host, svgf, camera, 2, true, 1, length, reason));
    CHECK(ExpectLength(length, 24, 24, 1.0f, "explicit history invalidation"));
    CHECK(fixture.Execute(host, svgf, camera, 2, true, 1, length, reason));
    CHECK(ExpectLength(length, 24, 24, 2.0f, "history resumes on the next committed frame"));

    CHECK(fixture.Execute(host, svgf, camera, 3, false, 4, length, reason));
    CHECK(svgf.ReadOutputRgba(rgba, reason));
    const auto peak = 4 * (16 * kSize + 16);
    const auto detail = 4 * (16 * kSize + 40);
    CHECK(rgba[peak] < 80 && rgba[detail] > 220);
    CHECK(fixture.Execute(host, svgf, camera, 3, false, 32, length, reason));
    CHECK(svgf.ReadOutputRgba(rgba, reason));
    CHECK(rgba[peak] > 120 && rgba[detail] > 220);
    return true;
}

} // namespace

int main(int argc, char** argv) {
    const std::string_view backend = argc >= 2 ? argv[1] : "";
    const bool software = argc == 3 && std::string_view(argv[2]) == "--software";
    if ((backend != "dx12" && backend != "vulkan") || (argc != 2 && !software)) {
        std::fprintf(stderr, "usage: rt_preview_svgf_test <dx12|vulkan> [--software]\n");
        return 1;
    }
    const auto type =
        backend == "dx12" ? GraphicsDeviceType::Direct3D12 : GraphicsDeviceType::Vulkan;
    std::string reason;
    auto host = software ? nullptr : GraphicsHost::CreateOffscreen(kSize, kSize, type, reason);
    if (!host)
        host = GraphicsHost::CreateOffscreenSoftware(kSize, kSize, type, reason);
    if (!host || !host->Info().features.compute) {
        std::printf("rt_preview_svgf: backend unavailable: %s\n",
                    host ? "compute not supported" : reason.c_str());
        return 77;
    }
    std::printf("rt_preview_svgf: %s\n", host->Info().adapterName.c_str());
    return Run(*host, reason) ? 0 : 1;
}
