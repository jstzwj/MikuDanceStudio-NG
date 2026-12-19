// Stage 1 Ray-MMD RenderGraphPass Unit Tests + Cross-Engine A/B Tests
// (MikuDanceStudio DX9/Wine vs MikuDanceStudio-NG Vulkan RHI)
//
// Covers Passes 1 - 8:
//   1. RayForwardBasePass      (forward_base.bin)
//   2. RayGBufferOpaque/Alpha  (gbuffer1..5,8.bin)
//   3. RayPSSMCascadePass      (pssm1.bin)
//   4. RaySSAOVisibilityPass   (ssao_visibility.bin)
//   5. RayIBLProbePass         (ibl_probe.bin)
//   6. RayMultiLightPass       (multi_light_diff/spec.bin)
//   7. RayVolumetricFogPass    (volumetric_fog.bin)
//   8. RayOutlinePass          (outline.bin)
// Plus RayConfig plain-text (.txt) parser / serializer unit tests.

#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/ray_render_passes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace mikudancestudio::graphics;
using namespace mikudancestudio::ray;

namespace {

constexpr float kPi = 3.14159265359f;

int Fail(int line, const char* what) {
    std::printf("ray_stage1_passes_test FAILED at line %d: %s\n", line, what);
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

struct CpuMesh {
    std::vector<VertexPNU> vertices;
    std::vector<std::uint16_t> indices;
};

CpuMesh MakeSphere(float radius, int stacks, int slices) {
    CpuMesh m;
    for (int i = 0; i <= stacks; ++i) {
        const float v = float(i) / float(stacks);
        const float phi = v * kPi;
        for (int j = 0; j <= slices; ++j) {
            const float u = float(j) / float(slices);
            const float theta = u * 2.0f * kPi;
            const float nx = std::sin(phi) * std::cos(theta);
            const float ny = std::cos(phi);
            const float nz = std::sin(phi) * std::sin(theta);
            m.vertices.push_back({nx * radius, ny * radius, nz * radius, nx, ny, nz, u, v});
        }
    }
    const int row = slices + 1;
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            const auto a = static_cast<std::uint16_t>(i * row + j);
            const auto b = static_cast<std::uint16_t>((i + 1) * row + j);
            const auto c = static_cast<std::uint16_t>((i + 1) * row + j + 1);
            const auto d = static_cast<std::uint16_t>(i * row + j + 1);
            m.indices.push_back(a);
            m.indices.push_back(c);
            m.indices.push_back(b);
            m.indices.push_back(a);
            m.indices.push_back(d);
            m.indices.push_back(c);
        }
    }
    return m;
}

CpuMesh MakeQuad(float halfW, float halfH, bool horizontal) {
    CpuMesh m;
    if (horizontal) {
        m.vertices = {
            {-halfW, 0.0f, -halfH, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f},
            {halfW, 0.0f, -halfH, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f},
            {halfW, 0.0f, halfH, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f},
            {-halfW, 0.0f, halfH, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f},
        };
    } else {
        m.vertices = {
            {-halfW, -halfH, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f},
            {halfW, -halfH, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 1.0f},
            {halfW, halfH, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f},
            {-halfW, halfH, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f},
        };
    }
    m.indices = {0, 2, 1, 0, 3, 2};
    return m;
}

Matrix4x4 Translation(float x, float y, float z) {
    Matrix4x4 r = RayIdentityMatrix();
    r.m[12] = x;
    r.m[13] = y;
    r.m[14] = z;
    return r;
}

RenderTextureDesc TargetDesc(std::uint32_t w, std::uint32_t h, GraphicsFormat fmt) {
    RenderTextureDesc d;
    d.width = w;
    d.height = h;
    d.format = fmt;
    d.access = TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    return d;
}

float HalfToFloat(std::uint16_t h) {
    const std::uint32_t sign = (h & 0x8000u) << 16u;
    const std::uint32_t exp = (h >> 10u) & 0x1Fu;
    const std::uint32_t mant = h & 0x3FFu;
    std::uint32_t f = 0;
    if (exp == 0) {
        if (mant == 0) {
            f = sign;
        } else {
            float v = std::ldexp(static_cast<float>(mant), -24);
            return sign ? -v : v;
        }
    } else if (exp == 31) {
        f = sign | 0x7F800000u | (mant << 13u);
    } else {
        f = sign | ((exp + 112u) << 23u) | (mant << 13u);
    }
    float out = 0.0f;
    std::memcpy(&out, &f, sizeof(out));
    return out;
}

bool LoadFileBytes(const std::filesystem::path& p, std::vector<std::uint8_t>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

struct CompareMetrics {
    double rmse = 0.0;
    double maxDiff = 0.0;
    std::size_t count = 0;
    bool allFinite = true;
};

CompareMetrics CompareRGBA8(const std::vector<std::uint8_t>& a,
                            const std::vector<std::uint8_t>& b) {
    CompareMetrics m{};
    m.count = (std::min)(a.size(), b.size());
    double sumSq = 0.0;
    for (std::size_t i = 0; i < m.count; ++i) {
        const double d = std::abs(double(a[i]) - double(b[i])) / 255.0;
        sumSq += d * d;
        if (d > m.maxDiff)
            m.maxDiff = d;
    }
    m.rmse = m.count ? std::sqrt(sumSq / double(m.count)) : 0.0;
    return m;
}

CompareMetrics CompareR32F(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    CompareMetrics m{};
    m.count = (std::min)(a.size(), b.size()) / 4;
    double sumSq = 0.0;
    for (std::size_t i = 0; i < m.count; ++i) {
        float va = 0.0f, vb = 0.0f;
        std::memcpy(&va, a.data() + i * 4, 4);
        std::memcpy(&vb, b.data() + i * 4, 4);
        if (!std::isfinite(va) || !std::isfinite(vb)) {
            m.allFinite = false;
            continue;
        }
        const double d = std::abs(double(va) - double(vb));
        sumSq += d * d;
        if (d > m.maxDiff)
            m.maxDiff = d;
    }
    m.rmse = m.count ? std::sqrt(sumSq / double(m.count)) : 0.0;
    return m;
}

CompareMetrics CompareRGBA16F(const std::vector<std::uint8_t>& a,
                              const std::vector<std::uint8_t>& b) {
    CompareMetrics m{};
    m.count = (std::min)(a.size(), b.size()) / 2;
    double sumSq = 0.0;
    for (std::size_t i = 0; i < m.count; ++i) {
        std::uint16_t ha = 0, hb = 0;
        std::memcpy(&ha, a.data() + i * 2, 2);
        std::memcpy(&hb, b.data() + i * 2, 2);
        const float va = HalfToFloat(ha);
        const float vb = HalfToFloat(hb);
        if (!std::isfinite(va) || !std::isfinite(vb)) {
            m.allFinite = false;
            continue;
        }
        const double d = std::abs(double(va) - double(vb));
        sumSq += d * d;
        if (d > m.maxDiff)
            m.maxDiff = d;
    }
    m.rmse = m.count ? std::sqrt(sumSq / double(m.count)) : 0.0;
    return m;
}

// Build the exact shared deterministic 3D test scene matching MikuDanceStudio/tests/ray_dx9_ab_oracle.cpp
RaySceneInputs MakeOracleScene(std::uint32_t W, std::uint32_t H, MeshHandle sphere,
                               MeshHandle ground, MeshHandle glass, const RayProgramLibrary& lib) {
    RaySceneInputs s;
    s.width = W;
    s.height = H;
    const std::array<float, 3> eye{0.0f, 3.5f, -13.0f};
    const std::array<float, 3> at{0.0f, 1.5f, 0.0f};
    const std::array<float, 3> up{0.0f, 1.0f, 0.0f};
    const float fovY = 30.0f * kPi / 180.0f;
    const float aspect = float(W) / float(H);
    s.camera.view = RayLookAtLH(eye, at, up);
    s.camera.viewInverse = RayInverseRigid(s.camera.view);
    s.camera.proj = RayPerspectiveFovLH(fovY, aspect, 0.5f, 200.0f);
    s.camera.tanHalfFovY = std::tan(fovY * 0.5f);
    s.camera.tanHalfFovX = s.camera.tanHalfFovY * aspect;

    // Match DX9 oracle exact config parameters
    s.config.shadowMapSize = 128;
    s.config.sunDirection = {0.5f, 1.0f, -0.5f};
    s.config.sunColor = {1.0f, 0.92f, 0.80f};
    s.config.sunIntensity = 2.6f;
    s.config.skyZenithColor = {0.14f, 0.28f, 0.58f};
    s.config.skyHorizonColor = {0.58f, 0.68f, 0.80f};
    s.config.skyGroundColor = {0.12f, 0.11f, 0.10f};
    s.config.iblSkyColor = {0.35f, 0.52f, 0.85f};
    s.config.iblGroundColor = {0.25f, 0.22f, 0.20f};
    s.config.iblIntensity = 1.1f;
    s.config.fogDensity = 0.012f;
    s.config.fogHeightFalloff = 0.18f;
    s.config.fogBaseHeight = 0.0f;
    s.config.fogMaxDistance = 60.0f;
    s.config.fogColor = {0.55f, 0.65f, 0.78f};
    s.config.fogMieStrength = 0.6f;
    s.config.fogMieG = 0.65f;

    // Custom cascades matching DX9 oracle exactly
    const auto sunW = RayNormalize3(s.config.sunDirection);
    const std::array<float, 3> lightEye{sunW[0] * 20.0f, sunW[1] * 20.0f, sunW[2] * 20.0f};
    const std::array<float, 3> lightAt{0.0f, 1.5f, 0.0f};
    s.useCustomCascades = true;
    s.lightView = RayLookAtLH(lightEye, lightAt, up);
    const float ext[4] = {14.0f, 28.0f, 56.0f, 112.0f};
    for (int c = 0; c < 4; ++c) {
        s.cascadeProj[c] = RayOrthoLH(ext[c], ext[c], 1.0f, 60.0f);
        s.cascadeViewProj[c] = RayMultiplyMatrix(s.lightView, s.cascadeProj[c]);
    }
    s.shadowNearZ = 1.0f;
    s.shadowFarZ = 60.0f;

    // 2 analytic lights matching DX9 oracle
    RayAnalyticLight l1;
    l1.enabled = true;
    l1.type = RayLightType::Point;
    l1.worldPosition = {-3.5f, 4.0f, -3.5f};
    l1.worldDirection = {0.0f, -1.0f, 0.0f};
    l1.color = {12.0f, 6.0f, 3.0f};
    l1.intensity = 1.0f;
    l1.range = 18.0f;
    l1.outerConeCos = 0.5f;
    l1.innerConeCos = 0.8f;

    RayAnalyticLight l2;
    l2.enabled = true;
    l2.type = RayLightType::SphereArea;
    l2.worldPosition = {4.0f, 3.5f, -3.0f};
    l2.worldDirection = {0.0f, -1.0f, 0.0f};
    l2.color = {3.5f, 7.5f, 14.0f};
    l2.intensity = 1.0f;
    l2.range = 18.0f;
    l2.areaRadius = 1.2f;
    l2.outerConeCos = 0.5f;
    l2.innerConeCos = 0.8f;
    s.extraLights = {l1, l2};

    // 0: Skin sphere
    RayMeshDraw dSkin;
    dSkin.mesh = sphere;
    dSkin.world = Translation(-1.8f, 2.2f, 0.0f);
    dSkin.albedoTexture = lib.WhiteTexture();
    dSkin.matcapTexture = lib.CheckerTexture();
    dSkin.material.albedo = {0.96f, 0.78f, 0.68f, 1.0f};
    dSkin.material.smoothness = 0.45f;
    dSkin.material.metalness = 0.0f;
    dSkin.material.customDataA = 0.75f;
    dSkin.material.shadingModel = RayShadingModel::Skin;
    dSkin.material.specularF0 = {0.04f, 0.04f, 0.04f};
    dSkin.material.ssaoVisibility = 0.85f;
    dSkin.material.customDataB = {0.95f, 0.35f, 0.22f};
    dSkin.material.drawOutline = true;
    dSkin.material.outlineColor = {0.12f, 0.08f, 0.10f};
    dSkin.material.outlineWidth = 0.045f;
    dSkin.material.outlineOpacity = 0.90f;

    // 1: Glossy metallic sphere
    RayMeshDraw dMetal;
    dMetal.mesh = sphere;
    dMetal.world = Translation(2.0f, 2.2f, 1.0f);
    dMetal.albedoTexture = lib.CheckerTexture();
    dMetal.matcapTexture = lib.CheckerTexture();
    dMetal.material.albedo = {0.85f, 0.88f, 0.94f, 1.0f};
    dMetal.material.smoothness = 0.82f;
    dMetal.material.metalness = 0.65f;
    dMetal.material.shadingModel = RayShadingModel::Default;
    dMetal.material.specularF0 = {0.04f, 0.04f, 0.04f};
    dMetal.material.ssaoVisibility = 1.0f;

    // 2: Ground plane
    RayMeshDraw dGround;
    dGround.mesh = ground;
    dGround.world = Translation(0.0f, 0.0f, 0.0f);
    dGround.albedoTexture = lib.CheckerTexture();
    dGround.matcapTexture = lib.CheckerTexture();
    dGround.material.albedo = {0.72f, 0.74f, 0.78f, 1.0f};
    dGround.material.smoothness = 0.55f;
    dGround.material.metalness = 0.0f;
    dGround.material.shadingModel = RayShadingModel::Default;
    dGround.material.specularF0 = {0.04f, 0.04f, 0.04f};
    dGround.material.ssaoVisibility = 1.0f;

    // 3: Transparent glass pane
    RayMeshDraw dGlass;
    dGlass.mesh = glass;
    dGlass.world = Translation(0.0f, 2.0f, -2.5f);
    dGlass.albedoTexture = lib.WhiteTexture();
    dGlass.transparent = true;
    dGlass.material.albedo = {0.70f, 0.90f, 1.0f, 0.55f};
    dGlass.material.smoothness = 0.90f;
    dGlass.material.customDataA = 0.65f;
    dGlass.material.shadingModel = RayShadingModel::Glass;
    dGlass.material.specularF0 = {0.08f, 0.08f, 0.08f};
    dGlass.material.ssaoVisibility = 1.0f;
    dGlass.material.customDataB = {0.4f, 0.8f, 1.0f};

    s.draws = {dSkin, dMetal, dGround, dGlass};
    return s;
}

int TestRayConfigTxt() {
    RayConfig cfg;
    const std::string txt = R"(
        # Ray-MMD plain text config
        enable_bokeh_dof = true
        sun_intensity = 3.25
        sun_color = 1.0, 0.85, 0.70
        tonemap_operator = aces
        aa_mode = smaa_high
        color_temperature = 5800
        light0_enabled = true
        light0_type = sphere_area
        light0_position = 1.0, 2.0, -3.0
        light0_intensity = 8.5
        unknown_key_ignored = 42
    )";
    std::string warn;
    CHECK(ParseRayConfigText(txt, cfg, &warn));
    CHECK(warn.empty());
    CHECK(cfg.enableBokehDOF == true);
    CHECK(std::abs(cfg.sunIntensity - 3.25f) < 1e-4f);
    CHECK(std::abs(cfg.sunColor[1] - 0.85f) < 1e-4f);
    CHECK(cfg.tonemapOperator == RayTonemapOperator::ACES);
    CHECK(cfg.aaMode == RayAntiAliasingMode::SMAAHigh);
    CHECK(std::abs(cfg.colorTemperatureKelvin - 5800.0f) < 1e-3f);
    CHECK(cfg.lights[0].enabled == true);
    CHECK(cfg.lights[0].type == RayLightType::SphereArea);
    CHECK(std::abs(cfg.lights[0].intensity - 8.5f) < 1e-4f);

    // Round-trip serialization
    const std::string roundTrip = SerializeRayConfigText(cfg);
    RayConfig cfg2;
    CHECK(ParseRayConfigText(roundTrip, cfg2, &warn));
    CHECK(cfg2.enableBokehDOF == cfg.enableBokehDOF);
    CHECK(std::abs(cfg2.sunIntensity - cfg.sunIntensity) < 1e-3f);
    CHECK(cfg2.tonemapOperator == cfg.tonemapOperator);
    CHECK(cfg2.aaMode == cfg.aaMode);
    CHECK(!cfg2.svgfEnabled && !cfg2.svgfEnabledSpecified);
    CHECK(ParseRayConfigText("svgf_enabled = false\n", cfg, &warn));
    CHECK(ParseRayConfigText(SerializeRayConfigText(cfg), cfg2, &warn));
    CHECK(!cfg2.svgfEnabled && cfg2.svgfEnabledSpecified);
    CHECK(ParseRayConfigText("svgf_enabled = true\n", cfg, &warn));
    CHECK(ParseRayConfigText(SerializeRayConfigText(cfg), cfg2, &warn));
    CHECK(cfg2.svgfEnabled && cfg2.svgfEnabledSpecified);
    std::printf("  [PASS] RayConfig .txt parse & round-trip\n");
    return 0;
}

int RunStage1UnitAndABTests() {
    if (int rc = TestRayConfigTxt())
        return rc;

    std::string reason;
    auto hostPtr = GraphicsHost::CreateOffscreen(128, 96, GraphicsDeviceType::Vulkan, reason);
    if (!hostPtr) {
        std::printf("ray_stage1_passes_test skipped: Vulkan unavailable (%s)\n", reason.c_str());
        return 77;
    }
    GraphicsHost& host = *hostPtr;

    RayProgramLibrary lib;
    if (!lib.Initialize(reason)) {
        std::printf("RayProgramLibrary::Initialize failed: %s\n", reason.c_str());
        return 1;
    }

    auto uploadMesh = [&](const CpuMesh& cm) -> MeshHandle {
        MeshDesc md;
        md.layout = VertexLayout::PositionNormalUv;
        md.indexFormat = IndexFormat::UInt16;
        md.vertices = {cm.vertices.data(), cm.vertices.size() * sizeof(VertexPNU)};
        md.indices = {cm.indices.data(), cm.indices.size() * sizeof(std::uint16_t)};
        return Graphics::CreateMesh(md, reason);
    };
    const auto sphere = uploadMesh(MakeSphere(2.2f, 16, 24));
    const auto ground = uploadMesh(MakeQuad(10.0f, 10.0f, true));
    const auto glass = uploadMesh(MakeQuad(1.4f, 1.8f, false));
    CHECK(sphere && ground && glass);

    constexpr std::uint32_t W = 128, H = 96;
    const auto scene = MakeOracleScene(W, H, sphere, ground, glass, lib);

    // Create imported targets so we can ReadTarget() every Stage 1 pass output
    const auto rtScn =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtGb1 =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtGb2 =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtGb3 =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtGb4 =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtGb5 =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtGb6 =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtGb7 =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtGb8 =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtPssm1 =
        Graphics::CreateRenderTexture(TargetDesc(128, 128, GraphicsFormat::R32Float), reason);
    const auto rtSsaoVis =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::R8Unorm), reason);
    const auto rtIbl =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtMlDiff =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtMlSpec =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtFog =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba16Float), reason);
    const auto rtOutline =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    const auto rtSink =
        Graphics::CreateRenderTexture(TargetDesc(W, H, GraphicsFormat::Rgba8Unorm), reason);
    CHECK(rtScn && rtGb1 && rtGb2 && rtGb3 && rtGb4 && rtGb5 && rtGb6 && rtGb7 && rtGb8 &&
          rtPssm1 && rtSsaoVis && rtIbl && rtMlDiff && rtMlSpec && rtFog && rtOutline && rtSink);

    auto runStage1Graph = [&](std::vector<std::uint8_t>& outOutlineCopy) -> bool {
        RenderGraph graph;
        if (!graph.Begin(reason))
            return false;

        RayGraphHandles h;
        const auto gScn = graph.ImportTexture(rtScn);
        const std::array<RenderGraphTextureHandle, 4> gOp = {
            graph.ImportTexture(rtGb1), graph.ImportTexture(rtGb2), graph.ImportTexture(rtGb3),
            graph.ImportTexture(rtGb4)};
        const std::array<RenderGraphTextureHandle, 4> gAl = {
            graph.ImportTexture(rtGb5), graph.ImportTexture(rtGb6), graph.ImportTexture(rtGb7),
            graph.ImportTexture(rtGb8)};
        const auto gPssm1 = graph.ImportTexture(rtPssm1);
        const auto gSsaoVis = graph.ImportTexture(rtSsaoVis);
        const auto gIbl = graph.ImportTexture(rtIbl);
        const auto gMlDiff = graph.ImportTexture(rtMlDiff);
        const auto gMlSpec = graph.ImportTexture(rtMlSpec);
        const auto gFog = graph.ImportTexture(rtFog);
        const auto gOutline = graph.ImportTexture(rtOutline);
        const auto gSink = graph.ImportTexture(rtSink);

        // Pass 1: Forward Base
        graph.AddPass<RayForwardBasePass>("RayForwardBasePass", lib, scene, h, gScn);
        // Pass 2: Dual 4-MRT G-Buffer (Opaque + Alpha)
        AddRayGBufferPasses(graph, lib, scene, h, gOp, gAl);
        // Pass 3: PSSM Cascades 0..3
        graph.AddPass<RayPSSMCascadePass>("RayPSSMCascade0", lib, scene, h, 0, gPssm1);
        graph.AddPass<RayPSSMCascadePass>("RayPSSMCascade1", lib, scene, h, 1);
        graph.AddPass<RayPSSMCascadePass>("RayPSSMCascade2", lib, scene, h, 2);
        graph.AddPass<RayPSSMCascadePass>("RayPSSMCascade3", lib, scene, h, 3);
        // Pass 4: SSAO Visibility
        graph.AddPass<RaySSAOVisibilityPass>("RaySSAOVisibilityPass", lib, scene, h, gSsaoVis);
        // Pass 5: IBL Probe (Opaque + Alpha)
        graph.AddPass<RayIBLProbePass>("RayIBLProbePass", lib, scene, h, false, gIbl);
        graph.AddPass<RayIBLProbePass>("RayIBLProbeAlphaPass", lib, scene, h, true);
        // Pass 6: Multi-Light (Opaque + Alpha)
        graph.AddPass<RayMultiLightPass>("RayMultiLightPass", lib, scene, h, false, gMlDiff,
                                         gMlSpec);
        graph.AddPass<RayMultiLightPass>("RayMultiLightAlphaPass", lib, scene, h, true);
        // Pass 7: Volumetric Fog
        graph.AddPass<RayVolumetricFogPass>("RayVolumetricFogPass", lib, scene, h, gFog);
        // Pass 8: Outline
        graph.AddPass<RayOutlinePass>("RayOutlinePass", lib, scene, h, gOutline);

        // Keep all Stage 1 outputs live for ReadTarget() via a sink pass
        auto sink = graph.AddPass("Stage1Sink");
        sink.ReadTexture(h.scnMap);
        for (int i = 0; i < 4; ++i) {
            sink.ReadTexture(h.gbufferOpaque[i]);
            sink.ReadTexture(h.gbufferAlpha[i]);
            sink.ReadTexture(h.pssm[i]);
        }
        sink.ReadTexture(h.ssaoVisibility);
        sink.ReadTexture(h.envLight);
        sink.ReadTexture(h.envLightAlpha);
        sink.ReadTexture(h.lightDiff);
        sink.ReadTexture(h.lightSpec);
        sink.ReadTexture(h.lightAlpha);
        sink.ReadTexture(h.fogMap);
        sink.ReadTexture(h.outlineMap);
        sink.UseColorBuffer(gSink, 0, LoadOp::Clear, StoreOp::Store, Color{0, 0, 0, 1});
        graph.SetFinalOutput(gSink);

        if (!graph.End(reason))
            return false;
        if (!graph.Execute(nullptr, &reason))
            return false;
        const auto stats = graph.Stats();
        if (stats.compiledPasses < 14) {
            reason = "unexpected_culled_stage1_passes";
            return false;
        }
        RenderTargetReadback rb;
        if (!host.ReadTarget(rtOutline, rb, reason))
            return false;
        outOutlineCopy = rb.bytes;
        return true;
    };

    // Unit test 1: Determinism (two back-to-back runs produce byte-identical outputs)
    std::vector<std::uint8_t> runA, runB;
    if (!runStage1Graph(runA)) {
        std::printf("runStage1Graph(A) failed: %s\n", reason.c_str());
        return 1;
    }
    if (!runStage1Graph(runB)) {
        std::printf("runStage1Graph(B) failed: %s\n", reason.c_str());
        return 1;
    }
    CHECK(runA == runB);
    std::printf(
        "  [PASS] Stage 1 all 8 RenderGraphPass classes execute & are byte-deterministic\n");

    // Unit test 2: Odd-dimension resize resilience (127x95)
    {
        auto oddScene = MakeOracleScene(127, 95, sphere, ground, glass, lib);
        oddScene.config.shadowMapSize = 64;
        RenderGraph graph;
        CHECK(graph.Begin(reason));
        RayGraphHandles oh;
        graph.AddPass<RayForwardBasePass>("RayForwardBasePass", lib, oddScene, oh);
        AddRayGBufferPasses(graph, lib, oddScene, oh);
        graph.AddPass<RayPSSMCascadePass>("RayPSSMCascade0", lib, oddScene, oh, 0);
        graph.AddPass<RaySSAOVisibilityPass>("RaySSAOVisibilityPass", lib, oddScene, oh);
        graph.AddPass<RayIBLProbePass>("RayIBLProbePass", lib, oddScene, oh, false);
        graph.AddPass<RayMultiLightPass>("RayMultiLightPass", lib, oddScene, oh, false);
        graph.AddPass<RayVolumetricFogPass>("RayVolumetricFogPass", lib, oddScene, oh);
        graph.AddPass<RayOutlinePass>("RayOutlinePass", lib, oddScene, oh);
        graph.SetFinalOutput(oh.outlineMap);
        CHECK(graph.End(reason));
        CHECK(graph.Execute(nullptr, &reason));
        std::printf("  [PASS] Stage 1 odd-dimension (127x95) execution & graph culling\n");
    }

    // Re-run 128x96 scene for A/B readback comparison against DX9 Wine oracle
    CHECK(runStage1Graph(runA));

    // A/B comparison against MikuDanceStudio DX9 Wine Oracle
    const std::filesystem::path oracleDir =
        std::filesystem::path(MDS_TEST_SOURCE_DIR) / "out" / "evidence" / "ray-dx9-oracle";
    if (!std::filesystem::is_directory(oracleDir)) {
        std::printf("  [WARN] DX9 oracle directory not found at %s; skipping A/B diff\n",
                    oracleDir.string().c_str());
    } else {
        struct ABCheck {
            const char* name;
            const char* file;
            RenderTextureHandle rt;
            GraphicsFormat fmt;
            double maxRmse;
        };
        const ABCheck checks[] = {
            {"Pass1:RayForwardBasePass", "forward_base.bin", rtScn, GraphicsFormat::Rgba16Float,
             0.02},
            {"Pass2:RayGBuffer1(Albedo+Smooth)", "gbuffer1.bin", rtGb1, GraphicsFormat::Rgba8Unorm,
             0.03},
            {"Pass2:RayGBuffer2(Normal+CustA)", "gbuffer2.bin", rtGb2, GraphicsFormat::Rgba8Unorm,
             0.04},
            {"Pass2:RayGBuffer3(Spec/CustB)", "gbuffer3.bin", rtGb3, GraphicsFormat::Rgba8Unorm,
             0.03},
            {"Pass2:RayGBuffer4(Depth+ID)", "gbuffer4.bin", rtGb4, GraphicsFormat::Rgba16Float,
             0.15},
            {"Pass2:RayGBuffer5(AlphaAlbedo)", "gbuffer5.bin", rtGb5, GraphicsFormat::Rgba8Unorm,
             0.03},
            {"Pass2:RayGBuffer8(AlphaDepth)", "gbuffer8.bin", rtGb8, GraphicsFormat::Rgba16Float,
             0.15},
            {"Pass3:RayPSSMCascadePass(0)", "pssm1.bin", rtPssm1, GraphicsFormat::R32Float, 0.03},
            {"Pass4:RaySSAOVisibilityPass", "ssao_visibility.bin", rtSsaoVis,
             GraphicsFormat::R8Unorm, 0.03},
            {"Pass5:RayIBLProbePass", "ibl_probe.bin", rtIbl, GraphicsFormat::Rgba16Float, 0.03},
            {"Pass6:RayMultiLightPass(Diff)", "multi_light_diff.bin", rtMlDiff,
             GraphicsFormat::Rgba16Float, 0.04},
            {"Pass6:RayMultiLightPass(Spec)", "multi_light_spec.bin", rtMlSpec,
             GraphicsFormat::Rgba16Float, 0.06},
            {"Pass7:RayVolumetricFogPass", "volumetric_fog.bin", rtFog, GraphicsFormat::Rgba16Float,
             0.02},
            {"Pass8:RayOutlinePass", "outline.bin", rtOutline, GraphicsFormat::Rgba8Unorm, 0.05},
        };
        bool anyFail = false;
        for (const auto& c : checks) {
            RenderTargetReadback rb;
            if (!host.ReadTarget(c.rt, rb, reason)) {
                std::printf("ReadTarget failed for %s: %s\n", c.name, reason.c_str());
                return 1;
            }
            std::vector<std::uint8_t> ref;
            CHECK(LoadFileBytes(oracleDir / c.file, ref));
            CHECK(rb.bytes.size() == ref.size());
            CompareMetrics m{};
            if (c.fmt == GraphicsFormat::Rgba8Unorm || c.fmt == GraphicsFormat::R8Unorm)
                m = CompareRGBA8(rb.bytes, ref);
            else if (c.fmt == GraphicsFormat::R32Float)
                m = CompareR32F(rb.bytes, ref);
            else
                m = CompareRGBA16F(rb.bytes, ref);
            std::printf("  [A/B] %-34s rmse=%.5f maxDiff=%.5f finite=%s", c.name, m.rmse, m.maxDiff,
                        m.allFinite ? "true" : "false");
            if (c.fmt == GraphicsFormat::Rgba16Float && rb.bytes.size() >= 16 && ref.size() >= 16) {
                std::uint16_t ha[4], hb[4];
                std::memcpy(ha, rb.bytes.data(), 8);
                std::memcpy(hb, ref.data(), 8);
                std::printf(" ng0=(%.3f,%.3f,%.3f,%.3f) ref0=(%.3f,%.3f,%.3f,%.3f)",
                            HalfToFloat(ha[0]), HalfToFloat(ha[1]), HalfToFloat(ha[2]),
                            HalfToFloat(ha[3]), HalfToFloat(hb[0]), HalfToFloat(hb[1]),
                            HalfToFloat(hb[2]), HalfToFloat(hb[3]));
            } else if (c.fmt == GraphicsFormat::Rgba8Unorm && rb.bytes.size() >= 4 &&
                       ref.size() >= 4) {
                std::printf(" ng0=(%u,%u,%u,%u) ref0=(%u,%u,%u,%u)", rb.bytes[0], rb.bytes[1],
                            rb.bytes[2], rb.bytes[3], ref[0], ref[1], ref[2], ref[3]);
            }
            std::printf("\n");
            if (!m.allFinite || m.rmse > c.maxRmse) {
                std::printf("  [FAIL] %s exceeded threshold %.5f (got rmse=%.5f)\n", c.name,
                            c.maxRmse, m.rmse);
                anyFail = true;
            }
        }
        if (anyFail)
            return 1;
    }

    // Cleanup
    for (auto rt : {rtScn, rtGb1, rtGb2, rtGb3, rtGb4, rtGb5, rtGb6, rtGb7, rtGb8, rtPssm1,
                    rtSsaoVis, rtIbl, rtMlDiff, rtMlSpec, rtFog, rtOutline, rtSink})
        Graphics::Destroy(rt);
    Graphics::Destroy(sphere);
    Graphics::Destroy(ground);
    Graphics::Destroy(glass);
    lib.Shutdown();
    hostPtr.reset();
    std::printf("ray_stage1_passes_test ALL PASSED\n");
    return 0;
}

} // namespace

int main() {
    return RunStage1UnitAndABTests();
}
