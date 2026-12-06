#pragma once

#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/graphics_host.hpp"
#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/ray_render_passes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace mikudancestudio::ray::test_util {

using namespace mikudancestudio::graphics;

constexpr float kPi = 3.14159265359f;

struct VertexPNU {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};

struct CpuMesh {
    std::vector<VertexPNU> vertices;
    std::vector<std::uint16_t> indices;
};

inline CpuMesh MakeSphere(float radius, int stacks, int slices) {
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
            m.indices.push_back(a); m.indices.push_back(c); m.indices.push_back(b);
            m.indices.push_back(a); m.indices.push_back(d); m.indices.push_back(c);
        }
    }
    return m;
}

inline CpuMesh MakeQuad(float halfW, float halfH, bool horizontal) {
    CpuMesh m;
    if (horizontal) {
        m.vertices = {
            {-halfW, 0.0f, -halfH, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f},
            { halfW, 0.0f, -halfH, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f},
            { halfW, 0.0f,  halfH, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f},
            {-halfW, 0.0f,  halfH, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f},
        };
    } else {
        m.vertices = {
            {-halfW, -halfH, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f},
            { halfW, -halfH, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 1.0f},
            { halfW,  halfH, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f},
            {-halfW,  halfH, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f},
        };
    }
    m.indices = {0, 2, 1, 0, 3, 2};
    return m;
}

inline Matrix4x4 Translation(float x, float y, float z) {
    Matrix4x4 r = RayIdentityMatrix();
    r.m[12] = x;
    r.m[13] = y;
    r.m[14] = z;
    return r;
}

inline RenderTextureDesc TargetDesc(std::uint32_t w, std::uint32_t h, GraphicsFormat fmt) {
    RenderTextureDesc d;
    d.width = w;
    d.height = h;
    d.format = fmt;
    d.access = TextureAccess::ColorAttachment | TextureAccess::Sampled | TextureAccess::CopySource;
    return d;
}

inline MeshHandle UploadMesh(const CpuMesh& cm, std::string& reason) {
    MeshDesc md;
    md.layout = VertexLayout::PositionNormalUv;
    md.indexFormat = IndexFormat::UInt16;
    md.vertices = {cm.vertices.data(), cm.vertices.size() * sizeof(VertexPNU)};
    md.indices = {cm.indices.data(), cm.indices.size() * sizeof(std::uint16_t)};
    return Graphics::CreateMesh(md, reason);
}

inline float HalfToFloat(std::uint16_t h) {
    const std::uint32_t sign = (h & 0x8000u) << 16u;
    const std::uint32_t exp = (h >> 10u) & 0x1Fu;
    const std::uint32_t mant = h & 0x3FFu;
    std::uint32_t f = 0;
    if (exp == 0) {
        if (mant == 0)
            f = sign;
        else {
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

inline bool LoadFileBytes(const std::filesystem::path& p, std::vector<std::uint8_t>& out) {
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

inline CompareMetrics CompareBytes(const std::vector<std::uint8_t>& a,
                                   const std::vector<std::uint8_t>& b, GraphicsFormat fmt) {
    CompareMetrics m{};
    double sumSq = 0.0;
    if (fmt == GraphicsFormat::Rgba8Unorm || fmt == GraphicsFormat::R8Unorm) {
        m.count = (std::min)(a.size(), b.size());
        for (std::size_t i = 0; i < m.count; ++i) {
            const double d = std::abs(double(a[i]) - double(b[i])) / 255.0;
            sumSq += d * d;
            if (d > m.maxDiff)
                m.maxDiff = d;
        }
    } else if (fmt == GraphicsFormat::R32Float) {
        m.count = (std::min)(a.size(), b.size()) / 4;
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
    } else {
        m.count = (std::min)(a.size(), b.size()) / 2;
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
    }
    m.rmse = m.count ? std::sqrt(sumSq / double(m.count)) : 0.0;
    return m;
}

// Exact shared scene matching MikuDanceStudio/tests/ray_dx9_ab_oracle.cpp across ALL 19 passes.
inline RaySceneInputs MakeOracleScene(std::uint32_t W, std::uint32_t H, MeshHandle sphere,
                                      MeshHandle ground, MeshHandle glass,
                                      const RayProgramLibrary& lib) {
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

    // Exact DX9 oracle parameters for ALL 19 passes
    s.config.shadowMapSize = 128;
    s.config.sunDirection = {0.5f, 1.0f, -0.5f};
    s.config.sunColor = {1.0f, 0.96f, 0.90f};
    s.config.sunIntensity = 2.2f;
    s.config.shadowTint = {0.02f, 0.02f, 0.04f};
    s.config.envShadowStrength = 0.25f;
    s.config.skyZenithColor = {0.14f, 0.28f, 0.58f};
    s.config.skyHorizonColor = {0.58f, 0.68f, 0.80f};
    s.config.skyGroundColor = {0.12f, 0.11f, 0.10f};
    s.config.iblSkyColor = {0.35f, 0.52f, 0.85f};
    s.config.iblGroundColor = {0.25f, 0.22f, 0.20f};
    s.config.iblIntensity = 1.1f;

    s.config.cascadeSplits = {14.0f, 32.0f, 80.0f, 160.0f};
    s.config.shadowBiasMin = 0.0025f;
    s.config.shadowBiasMax = 0.009f;
    s.config.contactShadowStrength = 0.5f;
    s.config.shadowBlurDepthScale = 2.0f;

    s.config.ssdoRadius = 0.35f;
    s.config.ssdoBias = 0.06f;
    s.config.ssdoIntensity = 2.2f;
    s.config.ssdoMaxDistance = 2.5f;
    s.config.ssdoBouncePower = 1.2f;
    s.config.ssdoBlurDepthScale = 2.5f;

    s.config.enableSSSS = true;
    s.config.ssssWidth = 18.0f;
    s.config.ssssDepthFalloff = 4.0f;

    s.config.enableFog = true;
    s.config.fogDensity = 0.012f;
    s.config.fogHeightFalloff = 0.18f;
    s.config.fogBaseHeight = 0.0f;
    s.config.fogMaxDistance = 60.0f;
    s.config.fogColor = {0.55f, 0.65f, 0.78f};
    s.config.fogMieStrength = 0.6f;
    s.config.fogMieG = 0.65f;

    s.config.enableOutline = true;

    s.config.enableSSR = true;
    s.config.ssrStepLength = 0.25f;
    s.config.ssrThickness = 0.45f;
    s.config.ssrMinSmoothness = 0.35f;
    s.config.ssrIntensity = 0.65f;

    s.config.enableBokehDOF = false;
    s.config.dofFocalDistance = 9.0f;
    s.config.dofFocalRegion = 4.0f;
    s.config.dofApertureScale = 1.0f;
    s.config.dofBlurRadius = 4.0f;
    s.config.dofSkyDepth = 50.0f;

    s.config.enableEyeAdaptation = false;
    s.config.eyeKeyValue = 0.18f;
    s.config.eyeMinExposure = 0.25f;
    s.config.eyeMaxExposure = 4.0f;
    s.config.eyeAdaptationSpeed = 1.0f;

    s.config.enableBloom = true;
    s.config.bloomThreshold = 0.75f;
    s.config.bloomExposure = 1.0f;
    s.config.bloomSoftKnee = 0.25f;
    s.config.bloomIntensity = 0.35f;
    s.config.bloomStarStrength = 0.25f;
    s.config.bloomGhostStrength = 0.15f;
    s.config.bloomStreakAttenuation = 0.85f;
    s.config.bloomTint = {1.0f, 1.0f, 1.0f};

    s.config.tonemapOperator = RayTonemapOperator::Hejl2015;
    s.config.exposure = 1.25f;
    s.config.dispersion = 0.004f;
    s.config.vignette = 0.25f;
    s.config.contrast = 1.0f;
    s.config.saturation = 1.05f;
    s.config.gamma = 1.0f;
    s.config.colorTemperatureKelvin = 6600.0f;
    s.config.colorBalance = {0.0f, 0.0f, 0.0f};

    s.config.aaMode = RayAntiAliasingMode::FXAA;
    s.config.aaEdgeThreshold = 0.166f;
    s.config.aaEdgeThresholdMin = 0.0333f;

    // Custom cascades matching DX9 oracle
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

} // namespace mikudancestudio::ray::test_util
