// PSSM alpha-dither A/B test.
//
// Renders the cascade-0 shadow map for four caster policies and checks the
// written coverage:
//   0. ordinary caster, legacy cutout                    -> every rasterized texel
//   1. same caster, shadow_alpha_dither = true           -> ~albedo.a of the texels
//   2. transparent caster, excluded (default)            -> no texels
//   3. transparent caster, shadow_alpha_transparent      -> ~albedo.a of the texels
//
// The cascade target is RGBA8 (the shader writes linear depth to all channels)
// so the readback uses the same path as the other pass-output tests instead of
// the R32Float production target. Skips with 77 when Vulkan is unavailable.

#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/ray_render_passes.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;

namespace {

int Fail(int line, const char* what) {
    std::printf("ray_shadow_alpha_dither_test FAILED at line %d: %s\n", line, what);
    return line;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return Fail(__LINE__, #expr);                                                          \
    } while (false)

struct VertexPNU {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};

RenderTextureDesc TargetDesc(std::uint32_t w, std::uint32_t h, GraphicsFormat fmt) {
    RenderTextureDesc d;
    d.width = w;
    d.height = h;
    d.format = fmt;
    d.access = TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    d.mips = 1;
    d.layers = 1;
    d.samples = 1;
    return d;
}

int TestConfigKeys() {
    RayConfig defaults;
    CHECK(!defaults.shadowAlphaDither);
    CHECK(!defaults.shadowAlphaTransparent);

    RayConfig cfg;
    std::string warn;
    CHECK(ParseRayConfigText("shadow_alpha_dither = true\nshadow_alpha_transparent = yes\n", cfg,
                             &warn));
    CHECK(warn.empty());
    CHECK(cfg.shadowAlphaDither);
    CHECK(cfg.shadowAlphaTransparent);

    const std::string roundTrip = SerializeRayConfigText(cfg);
    RayConfig reparsed;
    CHECK(ParseRayConfigText(roundTrip, reparsed, &warn));
    CHECK(reparsed.shadowAlphaDither);
    CHECK(reparsed.shadowAlphaTransparent);
    std::printf("  [PASS] shadow_alpha_dither / shadow_alpha_transparent config keys\n");
    return 0;
}

// The shader writes linear depth into all three channels; anything above the
// 8-bit zero threshold means the caster covered that texel.
std::size_t CountCovered(const RenderTargetReadback& readback) {
    std::size_t covered = 0;
    for (std::size_t i = 0; i + 4 <= readback.bytes.size(); i += 4) {
        if (readback.bytes[i] || readback.bytes[i + 1] || readback.bytes[i + 2])
            ++covered;
    }
    return covered;
}

} // namespace

int main() {
    if (int rc = TestConfigKeys())
        return rc;

    std::string reason;
    auto hostPtr = GraphicsHost::CreateOffscreen(64, 64, GraphicsDeviceType::Vulkan, reason);
    if (!hostPtr) {
        std::printf("ray_shadow_alpha_dither_test skipped: Vulkan unavailable (%s)\n",
                    reason.c_str());
        return 77;
    }
    GraphicsHost& host = *hostPtr;

    RayProgramLibrary lib;
    if (!lib.Initialize(reason)) {
        std::printf("RayProgramLibrary::Initialize failed: %s\n", reason.c_str());
        return 1;
    }

    MeshDesc meshDesc;
    meshDesc.layout = VertexLayout::PositionNormalUv;
    meshDesc.indexFormat = IndexFormat::UInt16;
    const std::array<VertexPNU, 4> vertices = {
        VertexPNU{-5.0f, 0.0f, -5.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f},
        VertexPNU{5.0f, 0.0f, -5.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f},
        VertexPNU{5.0f, 0.0f, 5.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f},
        VertexPNU{-5.0f, 0.0f, 5.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f},
    };
    const std::array<std::uint16_t, 6> indices = {0, 2, 1, 0, 3, 2};
    meshDesc.vertices = {vertices.data(), vertices.size() * sizeof(VertexPNU)};
    meshDesc.indices = {indices.data(), indices.size() * sizeof(std::uint16_t)};
    const auto quad = Graphics::CreateMesh(meshDesc, reason);
    CHECK(quad);

    // Light-space setup mirrors RayComputeSunCascades with fixed cascades so all
    // four cases rasterize exactly the same texels.
    const std::array<float, 3> sun = RayNormalize3({0.5f, 1.0f, -0.5f});
    const std::array<float, 3> lightEye = {sun[0] * 20.0f, sun[1] * 20.0f, sun[2] * 20.0f};
    const Matrix4x4 lightView = RayLookAtLH(lightEye, {0.0f, 1.5f, 0.0f}, {0.0f, 1.0f, 0.0f});
    const Matrix4x4 cascadeProj = RayOrthoLH(14.0f, 14.0f, 1.0f, 60.0f);

    constexpr std::uint32_t kShadowRes = 128;
    RaySceneInputs scenes[4];
    for (auto& scene : scenes) {
        scene.width = 64;
        scene.height = 64;
        scene.useCustomCascades = true;
        scene.lightView = lightView;
        scene.cascadeProj[0] = cascadeProj;
        scene.cascadeViewProj[0] = RayMultiplyMatrix(lightView, cascadeProj);
        scene.shadowNearZ = 1.0f;
        scene.shadowFarZ = 60.0f;
        scene.config.shadowMapSize = kShadowRes;
        scene.config.sunDirection = {0.5f, 1.0f, -0.5f};
        RayMeshDraw draw;
        draw.mesh = quad;
        draw.world = RayIdentityMatrix();
        draw.world.m[13] = 1.0f; // lift the quad into the cascade volume
        draw.albedoTexture = lib.WhiteTexture();
        draw.material.albedo = {0.8f, 0.8f, 0.8f, 0.5f};
        draw.material.castShadow = true;
        scene.draws.push_back(draw);
    }
    // 1: dithered cutout for an ordinary caster.
    scenes[1].config.shadowAlphaDither = true;
    // 2: alpha-blended caster, excluded (the historical default).
    scenes[2].draws.front().transparent = true;
    // 3: alpha-blended caster allowed to cast, which always dithers.
    scenes[3].draws.front().transparent = true;
    scenes[3].config.shadowAlphaTransparent = true;

    RenderTextureHandle targets[4]{};
    for (auto& target : targets) {
        target = Graphics::CreateRenderTexture(
            TargetDesc(kShadowRes, kShadowRes, GraphicsFormat::Rgba8Unorm), reason);
        CHECK(target);
    }
    const auto sinkTarget =
        Graphics::CreateRenderTexture(TargetDesc(8, 8, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(sinkTarget);

    RenderGraph graph;
    if (!graph.Begin(reason)) {
        std::printf("RenderGraph::Begin failed: %s\n", reason.c_str());
        return 1;
    }
    RayGraphHandles handles[4];
    for (int i = 0; i < 4; ++i) {
        const auto imported = graph.ImportTexture(targets[i]);
        graph.AddPass<RayPSSMCascadePass>(std::string("AlphaDitherPSSM") + std::to_string(i), lib,
                                         scenes[i], handles[i], 0, imported);
    }
    auto sink = graph.AddPass("AlphaDitherSink");
    for (int i = 0; i < 4; ++i)
        sink.ReadTexture(handles[i].pssm[0]);
    const auto gSink = graph.ImportTexture(sinkTarget);
    sink.UseColorBuffer(gSink, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
    graph.SetFinalOutput(gSink);
    if (!graph.End(reason) || !graph.Execute(nullptr, &reason)) {
        std::printf("RenderGraph execute failed: %s\n", reason.c_str());
        return 1;
    }

    std::size_t covered[4]{};
    for (int i = 0; i < 4; ++i) {
        RenderTargetReadback readback;
        if (!host.ReadTarget(targets[i], readback, reason)) {
            std::printf("ReadTarget failed for case %d: %s\n", i, reason.c_str());
            return 1;
        }
        CHECK(readback.width == kShadowRes && readback.height == kShadowRes);
        CHECK(readback.bytes.size() == std::size_t(kShadowRes) * kShadowRes * 4);
        covered[i] = CountCovered(readback);
    }

    const double texels = double(kShadowRes) * kShadowRes;
    std::printf("  coverage: cutout=%zu dither=%zu excluded=%zu transparent=%zu (of %.0f)\n",
                covered[0], covered[1], covered[2], covered[3], texels);

    // Sanity: the quad must actually rasterize into the cascade.
    CHECK(covered[0] > std::size_t(texels * 0.10));
    // The historical default must stay untouched: transparent casters write nothing.
    CHECK(covered[2] == 0);

    const double cutout = double(covered[0]);
    const double ratioDither = double(covered[1]) / cutout;
    const double ratioTransparent = double(covered[3]) / cutout;
    CHECK(ratioDither > 0.42 && ratioDither < 0.68);
    CHECK(ratioTransparent > 0.42 && ratioTransparent < 0.68);
    // Both dithered paths share the same threshold rule and geometry.
    const double difference = std::abs(double(covered[1]) - double(covered[3])) / cutout;
    CHECK(difference < 0.05);

    std::printf("  [PASS] PSSM alpha dither A/B (dither %.3f, transparent %.3f, delta %.3f)\n",
                ratioDither, ratioTransparent, difference);
    return 0;
}
