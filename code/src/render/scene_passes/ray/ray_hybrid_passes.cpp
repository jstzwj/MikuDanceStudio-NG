#include "mikudancestudio/ray_hybrid_passes.hpp"
#include "ray_pt_preview_hlsl.hpp"
#include "ray_scene_bvh.hpp"
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
typedef unsigned char BYTE;
#include "ray_hybrid_gi_svgf_atrous_dxil.hpp"
#include "ray_hybrid_gi_svgf_temporal_dxil.hpp"
#include "ray_hybrid_refl_svgf_atrous_dxil.hpp"
#include "ray_hybrid_refl_svgf_temporal_dxil.hpp"
#include "ray_hybrid_shadow_ao_bvh_dxil.hpp"
#include "ray_hybrid_shadow_ao_query_cs.hpp"
#include "ray_hybrid_ssr_pt_bvh_dxil.hpp"
#include "ray_hybrid_glass_bvh_dxil.hpp"
#include "ray_hybrid_ssr_pt_query_cs.hpp"
#include "ray_hybrid_glass_query_cs.hpp"
#include "ray_hybrid_surfel_allocate_dxil.hpp"
#include "ray_hybrid_surfel_sample_dxil.hpp"
#include "ray_hybrid_surfel_trace_bvh_dxil.hpp"
#include "ray_hybrid_surfel_trace_query_cs.hpp"
#include "ray_hybrid_svgf_atrous_dxil.hpp"
#include "ray_hybrid_svgf_temporal_dxil.hpp"
#endif

#if defined(MIKUDANCESTUDIO_RAY_DXBC)
#if !defined(MIKUDANCESTUDIO_RAY_DXIL)
typedef unsigned char BYTE;
#endif
#include "ray_hybrid_gi_svgf_atrous_dxbc.hpp"
#include "ray_hybrid_gi_svgf_temporal_dxbc.hpp"
#include "ray_hybrid_refl_svgf_atrous_dxbc.hpp"
#include "ray_hybrid_refl_svgf_temporal_dxbc.hpp"
#include "ray_hybrid_shadow_ao_bvh_dxbc.hpp"
#include "ray_hybrid_ssr_pt_bvh_dxbc.hpp"
#include "ray_hybrid_glass_bvh_dxbc.hpp"
#include "ray_hybrid_surfel_allocate_dxbc.hpp"
#include "ray_hybrid_surfel_sample_dxbc.hpp"
#include "ray_hybrid_surfel_trace_bvh_dxbc.hpp"
#include "ray_hybrid_svgf_atrous_dxbc.hpp"
#include "ray_hybrid_svgf_temporal_dxbc.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace mikudancestudio::ray {
namespace {

constexpr std::uint32_t kGroupSize = 8;
constexpr std::uint32_t kSurfelMaxAge = 16;

// Keep the world grids stationary. Select a finer grid when one cell
// would span over 56 pixels. Retain the small-viewport density floor.
float SurfelCascadeStart(float cellSize, float tanHalfFovY, std::uint32_t height) {
    const float fov = std::max(tanHalfFovY, 0.01f);
    const float cells =
        std::max(std::clamp(5.0f / fov, 12.0f, 24.0f), float(height) / (2.f * 56.f * fov));
    return std::max(cellSize * cells, 1.0f);
}

// ============================================================================
// GPU Struct Layouts (strictly mirroring ray_hybrid_rt.hlsl & ray_hybrid_surfel_gi.hlsl)
// ============================================================================

struct alignas(16) HybridPixelHistoryGpu {
    float shadow = 1.0f;
    float ao = 1.0f;
    float shadowM2 = 1.0f;
    float aoM2 = 1.0f;
    float historyLen = 0.0f;
    float linearDepth = 0.0f;
    std::uint32_t packedWorldNormal = 0u;
    std::uint32_t packedBentNormal = 0u;
};
static_assert(sizeof(HybridPixelHistoryGpu) == 32, "HybridPixelHistoryGpu must match HLSL layout");

struct alignas(16) HybridShadowAoParamsGpu {
    float viewInvRow0[4]{};
    float viewInvRow1[4]{};
    float viewInvRow2[4]{};
    float viewInvRow3[4]{};
    float viewRow0[4]{};
    float viewRow1[4]{};
    float viewRow2[4]{};
    float sunDirRadius[4]{};
    float cameraAo[4]{};
    float aoScale[4]{};
    std::uint32_t dimsFlags[4]{};
    std::uint32_t bvhInfo[4]{};
    std::uint32_t atlasInfo[4]{};
};
static_assert(sizeof(HybridShadowAoParamsGpu) == 208,
              "HybridShadowAoParamsGpu must match HLSL cbuffer");

struct alignas(16) HybridSvgfTemporalParamsGpu {
    float viewInvRow0[4]{};
    float viewInvRow1[4]{};
    float viewInvRow2[4]{};
    float viewInvRow3[4]{};
    float prevViewRow0[4]{};
    float prevViewRow1[4]{};
    float prevViewRow2[4]{};
    float prevViewRow3[4]{};
    float prevViewProjRow0[4]{};
    float prevViewProjRow1[4]{};
    float prevViewProjRow2[4]{};
    float prevViewProjRow3[4]{};
    float cameraParams[4]{};
    float temporalParams[4]{};
    std::uint32_t dimsFlags[4]{};
};
static_assert(sizeof(HybridSvgfTemporalParamsGpu) == 240,
              "HybridSvgfTemporalParamsGpu must match HLSL cbuffer");

struct alignas(16) HybridSvgfAtrousParamsGpu {
    std::uint32_t dimsStep[4]{};
    float phiParams[4]{};
};
static_assert(sizeof(HybridSvgfAtrousParamsGpu) == 32,
              "HybridSvgfAtrousParamsGpu must match HLSL cbuffer");

struct alignas(16) SurfelDataGpu {
    float posRadius[4]{};
    float normalWeight[4]{};
    float radianceAge[4]{};
};
static_assert(sizeof(SurfelDataGpu) == 48, "SurfelDataGpu must match HLSL SurfelData");

struct alignas(16) SurfelMaterialGpu {
    float albedoOpacity[4]{0.8f, 0.8f, 0.8f, 1.0f};
    float emissionFlags[4]{0.0f, 0.0f, 0.0f, 0.0f};
    float atlasRect[4]{0.0f, 0.0f, 1.0f, 1.0f};
    float glass[4]{}; // Glass: absorption, IOR. Opaque: metal, smoothness, IOR, zero.
};
static_assert(sizeof(SurfelMaterialGpu) == 64, "SurfelMaterialGpu must match HLSL layout");

SurfelMaterialGpu PackLightingMaterial(const RayPTMaterial& m, bool atlasEnabled) {
    SurfelMaterialGpu gpu{};
    const bool glass = m.transmission > 0.5f;
    const bool cutout = glass || m.alphaCutout || m.opacity < 0.99f;
    // Preserve the metallic tint when approximating secondary glossy hits
    // with the irradiance grid. Only the diffuse fraction of a dielectric
    // returns its base color at the next bounce (see PtBsdf).
    const float dielectricGloss =
        (1.f - std::clamp(m.metallic, 0.f, 1.f)) * std::clamp(m.smoothness, 0.f, 1.f);
    for (int i = 0; i < 3; ++i) {
        gpu.albedoOpacity[i] = std::clamp(m.albedo[i], 0.f, 1.f);
        gpu.emissionFlags[i] = (std::max)(m.emission[i] * m.emissionScale, 0.f);
        if (glass)
            gpu.glass[i] = (1.f - gpu.albedoOpacity[i]) * (std::max)(0.f, m.extinction[i]);
        else
            gpu.albedoOpacity[i] *= 1.f - dielectricGloss;
    }
    // Dielectric interfaces have full coverage. Reuse their unused opacity
    // component for roughness while keeping the absorption spectrum intact.
    gpu.albedoOpacity[3] = std::clamp(glass ? m.roughness : m.opacity, 0.f, 1.f);
    gpu.emissionFlags[3] = float((atlasEnabled && m.atlas ? 1u : 0u) | (cutout ? 2u : 0u));
    const float ior = std::clamp(m.ior, 1.f, 3.f);
    if (glass) {
        gpu.glass[3] = ior;
    } else {
        gpu.glass[0] = std::clamp(m.metallic, 0.f, 1.f);
        gpu.glass[1] = std::clamp(m.smoothness, 0.f, 1.f);
        gpu.glass[2] = ior;
    }
    std::copy_n(m.atlasRect.data(), 4, gpu.atlasRect);
    return gpu;
}

std::uint32_t TriangleMaterial(const RayPTMesh& mesh, std::size_t i, std::uint32_t count) {
    return mesh.triangleMaterial.size() == mesh.indices.size() / 3
               ? (std::min)(mesh.triangleMaterial[i], count - 1u)
               : 0u;
}

// Glass uses one of the sixteen D3D binding slots for the previous frame.
// Append the material IDs to its existing index stream so it needs only
// one SRV for both lookups. Other passes still read the original prefix.
graphics::GraphicsBufferHandle CreateHybridIndices(const RayPTMesh& mesh, bool glass,
                                                   std::uint32_t materialCount,
                                                   std::string& reason) {
    std::vector<std::uint32_t> combined;
    if (glass) {
        const auto count = mesh.indices.size() / 3;
        combined.reserve(mesh.indices.size() + count);
        combined.insert(combined.end(), mesh.indices.begin(), mesh.indices.end());
        for (std::size_t i = 0; i < count; ++i)
            combined.push_back(TriangleMaterial(mesh, i, materialCount));
    }
    const auto& data = glass ? combined : mesh.indices;
    const auto bytes = data.size() * sizeof(std::uint32_t);
    graphics::BufferDesc desc{graphics::BufferUsage::Structured, bytes, false};
    desc.stride = sizeof(std::uint32_t);
    return graphics::Graphics::CreateBuffer(desc, {data.data(), bytes}, reason);
}

// Keep the per-triangle material table at its usual offsets. The tail lists
// emissive primitives for next-event estimation. Indices survive a BVH refit
// and the shader fetches the current vertex positions for animated lights.
graphics::GraphicsBufferHandle
CreateTriangleMaterialBuffer(const RayPTMesh& mesh, const std::vector<SurfelMaterialGpu>& materials,
                             std::uint32_t& emitterCount, std::string& reason) {
    const auto triangleCount = mesh.indices.size() / 3;
    std::vector<std::uint32_t> table(triangleCount);
    for (std::size_t i = 0; i < triangleCount; ++i) {
        const auto id = TriangleMaterial(mesh, i, static_cast<std::uint32_t>(materials.size()));
        table[i] = id;
        const auto& emission = materials[id].emissionFlags;
        if (emission[0] > 0.f || emission[1] > 0.f || emission[2] > 0.f)
            table.push_back(static_cast<std::uint32_t>(i));
    }
    emitterCount = static_cast<std::uint32_t>(table.size() - triangleCount);
    const auto bytes = table.size() * sizeof(std::uint32_t);
    graphics::BufferDesc desc{graphics::BufferUsage::Structured, bytes, false};
    desc.stride = sizeof(std::uint32_t);
    return graphics::Graphics::CreateBuffer(desc, {table.data(), bytes}, reason);
}

struct alignas(16) HybridGiHistoryGpu {
    std::uint32_t rgbRG = 0u;
    std::uint32_t rgbBCov = 0u;
    float mean = 0.0f;
    float secondMoment = 0.0f;
    float historyLen = 0.0f;
    float linearDepth = 0.0f;
    std::uint32_t packedWorldNormal = 0u;
    std::uint32_t reserved = 0u;
};
static_assert(sizeof(HybridGiHistoryGpu) == 32, "HybridGiHistoryGpu must match HLSL layout");

struct alignas(16) SurfelAllocateParamsGpu {
    float viewInvRow0[4]{};
    float viewInvRow1[4]{};
    float viewInvRow2[4]{};
    float viewInvRow3[4]{};
    float camPosCellSize[4]{};
    float cameraFov[4]{};
    std::uint32_t dimsFrame[4]{};
    std::uint32_t sampling[4]{};
};
static_assert(sizeof(SurfelAllocateParamsGpu) == 128,
              "SurfelAllocateParamsGpu must match HLSL cbuffer");

struct alignas(16) SurfelTraceParamsGpu {
    float camPosCellSize[4]{};
    float sunDirIntensity[4]{};
    float sunColorBounce[4]{};
    float skyZenithIbl[4]{};
    float skyHorizonMax[4]{};
    float skyGroundBias[4]{};
    std::uint32_t frameRayCounts[4]{};
    std::uint32_t bvhInfo[4]{};
    std::uint32_t atlasInfo[4]{};
    float skyboxInfo[4]{};
    std::uint32_t lightMeta[4]{};
    float lightPosRange[4][4]{};
    float lightColorType[4][4]{};
    float lightDirOuter[4][4]{};
    float lightAux[4][4]{};
    std::uint32_t skyLayout[4]{};
};
static_assert(sizeof(SurfelTraceParamsGpu) == 448, "SurfelTraceParamsGpu must match HLSL cbuffer");

struct alignas(16) SurfelSampleParamsGpu {
    float viewInvRow0[4]{};
    float viewInvRow1[4]{};
    float viewInvRow2[4]{};
    float viewInvRow3[4]{};
    float camPosCellSize[4]{};
    float cameraFov[4]{};
    std::uint32_t dimsFrame[4]{};
};
static_assert(sizeof(SurfelSampleParamsGpu) == 112,
              "SurfelSampleParamsGpu must match HLSL cbuffer");

struct alignas(16) HybridReflHistoryGpu {
    std::uint32_t rgbRG = 0u;
    std::uint32_t rgbBHitDist = 0u;
    float mean = 0.0f;
    float secondMoment = 0.0f;
    float historyLen = 0.0f;
    float linearDepth = 0.0f;
    std::uint32_t packedWorldNormal = 0u;
    std::uint32_t packedSmooth = 0u;
};
static_assert(sizeof(HybridReflHistoryGpu) == 32, "HybridReflHistoryGpu must match HLSL layout");

struct alignas(16) SsrPtParamsGpu {
    float viewInvRow0[4]{};
    float viewInvRow1[4]{};
    float viewInvRow2[4]{};
    float viewInvRow3[4]{};
    float camPosCellSize[4]{};
    float sunDirIntensity[4]{};
    float sunColorBounce[4]{};
    float skyZenithIbl[4]{};
    float skyHorizonMax[4]{};
    float skyGroundBias[4]{};
    float cameraSsr[4]{};
    std::uint32_t dimsFrame[4]{};
    std::uint32_t bvhMatInfo[4]{};
    std::uint32_t atlasInfo[4]{};
    float skyboxInfo[4]{};
    std::uint32_t lightMeta[4]{};
    float lightPosRange[4][4]{};
    float lightColorType[4][4]{};
    float lightDirOuter[4][4]{};
    float lightAux[4][4]{};
    std::uint32_t samplingInfo[4]{};
};
static_assert(sizeof(SsrPtParamsGpu) == 528, "SsrPtParamsGpu must match HLSL cbuffer");

struct alignas(16) ReflSvgfTemporalParamsGpu {
    float viewInvRow0[4]{};
    float viewInvRow1[4]{};
    float viewInvRow2[4]{};
    float viewInvRow3[4]{};
    float prevViewRow0[4]{};
    float prevViewRow1[4]{};
    float prevViewRow2[4]{};
    float prevViewRow3[4]{};
    float prevViewProjRow0[4]{};
    float prevViewProjRow1[4]{};
    float prevViewProjRow2[4]{};
    float prevViewProjRow3[4]{};
    float cameraParams[4]{};
    float temporalParams[4]{};
    float camPosZPad[4]{};
    std::uint32_t dimsFlags[4]{};
};
static_assert(sizeof(ReflSvgfTemporalParamsGpu) == 256,
              "ReflSvgfTemporalParamsGpu must match HLSL cbuffer");

void CopyRow(float dst[4], const graphics::Matrix4x4& m, int row) {
    dst[0] = m.m[row * 4 + 0];
    dst[1] = m.m[row * 4 + 1];
    dst[2] = m.m[row * 4 + 2];
    dst[3] = m.m[row * 4 + 3];
}

bool IsZeroMatrix(const graphics::Matrix4x4& m) {
    float sum = 0.0f;
    for (float v : m.m)
        sum += std::fabs(v);
    return sum < 1e-6f;
}

float SrgbToLinear(float c) {
    return std::pow(std::clamp(c, 0.0f, 1.0f), 2.2f);
}

float HalfToFloat(std::uint16_t half) {
    const std::uint32_t sign = (half >> 15) & 0x1u;
    const std::uint32_t exponent = (half >> 10) & 0x1Fu;
    const std::uint32_t mantissa = half & 0x3FFu;
    std::uint32_t bits = sign << 31;
    if (exponent == 0) {
        if (mantissa == 0)
            return 0.0f;
        float value = float(mantissa) / 1024.0f;
        value *= std::ldexp(1.0f, 1 - 15);
        return sign ? -value : value;
    }
    if (exponent == 31)
        bits |= 0x7F800000u | (mantissa << 13);
    else
        bits |= ((exponent + (127 - 15)) << 23) | (mantissa << 13);
    float result = 0.0f;
    std::memcpy(&result, &bits, sizeof(result));
    return result;
}

bool ReadRgba16FloatTexture(graphics::ComputeTextureHandle tex, std::uint32_t width,
                            std::uint32_t height, std::vector<float>& outRgba, std::string& reason,
                            std::uint32_t stride = 1u) {
    if (!tex || !width || !height) {
        reason = "hybrid_rt_texture_unavailable";
        return false;
    }
    const std::size_t rowBytes = std::size_t(width) * 8u;
    std::vector<std::uint16_t> halfs(std::size_t(width) * height * 4u, 0u);
    if (!graphics::Graphics::ReadComputeTexture(tex, halfs.data(), rowBytes,
                                                halfs.size() * sizeof(std::uint16_t), reason))
        return false;
    const auto cols = (width + stride - 1u) / stride;
    const auto rows = (height + stride - 1u) / stride;
    outRgba.resize(std::size_t(cols) * rows * 4u);
    std::size_t index = 0;
    for (std::uint32_t y = 0; y < height; y += stride) {
        for (std::uint32_t x = 0; x < width; x += stride) {
            const auto base = (std::size_t(y) * width + x) * 4u;
            for (unsigned c = 0; c < 4; ++c)
                outRgba[index++] = HalfToFloat(halfs[base + c]);
        }
    }
    return true;
}

std::uint32_t GroupCount(std::uint32_t dim, std::uint32_t groupSize = kGroupSize) {
    return (dim + groupSize - 1u) / groupSize;
}

void AddBinding(graphics::ComputeProgramDesc& desc, graphics::ShaderBindingKind kind,
                std::uint32_t slot, std::size_t bytes = 0, bool readOnly = false) {
    graphics::ShaderBinding b;
    b.kind = kind;
    b.slot = slot;
    b.stages = 4;
    b.bytes = bytes;
    b.readOnly = readOnly;
    desc.bindings.push_back(b);
}

void FillHybridAnalyticLights(const RaySceneInputs& scene, std::uint32_t lightMeta[4],
                              float posRange[4][4], float colorType[4][4], float dirOuter[4][4],
                              float aux[4][4]) {
    std::uint32_t count = 0u;
    auto pushLight = [&](const RayAnalyticLight& l) {
        if (count >= 4u || !l.enabled || l.intensity <= 0.0f)
            return;
        const std::uint32_t i = count++;
        posRange[i][0] = l.worldPosition[0];
        posRange[i][1] = l.worldPosition[1];
        posRange[i][2] = l.worldPosition[2];
        posRange[i][3] = (std::max)(l.range, 0.01f);
        colorType[i][0] = l.color[0] * l.intensity;
        colorType[i][1] = l.color[1] * l.intensity;
        colorType[i][2] = l.color[2] * l.intensity;
        colorType[i][3] = static_cast<float>(static_cast<int>(l.type));
        const auto dir = RayNormalize3(l.worldDirection);
        dirOuter[i][0] = dir[0];
        dirOuter[i][1] = dir[1];
        dirOuter[i][2] = dir[2];
        dirOuter[i][3] = std::clamp(l.outerConeCos, -1.0f, 1.0f);
        aux[i][0] = std::clamp(l.innerConeCos, dirOuter[i][3], 1.0f);
        aux[i][1] = (std::max)(l.areaRadius, 0.0f);
        aux[i][2] = l.castShadow ? 1.0f : 0.0f;
        aux[i][3] = (std::max)(l.rectHalfHeight, 0.0f);
    };
    if (!scene.extraLights.empty()) {
        for (const auto& l : scene.extraLights)
            pushLight(l);
    } else {
        for (const auto& l : scene.config.lights)
            pushLight(l);
    }
    lightMeta[0] = count;
    lightMeta[1] = 0u;
    lightMeta[2] = 0u;
    lightMeta[3] = 0u;
}

// ============================================================================
// Compute Program Builders (M1 Shadow/AO/SVGF + M2 SurfelGI/GI SVGF)
// ============================================================================

graphics::ComputeProgramHandle CreateShadowAoProgram(bool useRayQuery, std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = useRayQuery ? "ray_hybrid_shadow_ao_query" : "ray_hybrid_shadow_ao_bvh";
    desc.entry = "RayHybridShadowAoCS";

    const auto deviceType = graphics::SystemInfo::Current().deviceType;
    if (useRayQuery) {
        if (deviceType == graphics::GraphicsDeviceType::Direct3D12) {
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
            desc.dxil.assign(ray_hybrid_shadow_ao_query_cs,
                             ray_hybrid_shadow_ao_query_cs + sizeof(ray_hybrid_shadow_ao_query_cs));
#else
            reason = "ray_hybrid_dxil_unavailable";
            return {};
#endif
        } else {
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
            const auto* bytes =
                reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_shadow_ao_query_cs);
            desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_shadow_ao_query_cs));
#else
            reason = "ray_hybrid_spirv_unavailable";
            return {};
#endif
        }
    } else {
        desc.hlsl = "#define MDS_HYBRID_SHADOW_AO 1\n";
        desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_rt),
                         rhi::hlsl::ray_hybrid_rt_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
        if (deviceType == graphics::GraphicsDeviceType::Direct3D11) {
            desc.dxbc.assign(ray_hybrid_shadow_ao_bvh_dxbc,
                             ray_hybrid_shadow_ao_bvh_dxbc + sizeof(ray_hybrid_shadow_ao_bvh_dxbc));
            desc.hlsl.clear();
        }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
        if (deviceType == graphics::GraphicsDeviceType::Direct3D12) {
            desc.dxil.assign(ray_hybrid_shadow_ao_bvh_dxil,
                             ray_hybrid_shadow_ao_bvh_dxil + sizeof(ray_hybrid_shadow_ao_bvh_dxil));
            desc.hlsl.clear();
        }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        const auto* bytes =
            reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_shadow_ao_bvh_cs);
        desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_shadow_ao_bvh_cs));
#endif
    }

    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0, sizeof(HybridShadowAoParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 3);
    if (useRayQuery)
        AddBinding(desc, graphics::ShaderBindingKind::AccelerationStructure, 4);
    else
        AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 5, 0, false);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 11, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 12);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 6);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 13, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 7, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 8, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 9, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 10);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateSvgfTemporalProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_svgf_temporal";
    desc.entry = "RayHybridSvgfTemporalCS";
    desc.hlsl = "#define MDS_HYBRID_SVGF_TEMPORAL 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_rt),
                     rhi::hlsl::ray_hybrid_rt_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D11) {
        desc.dxbc.assign(ray_hybrid_svgf_temporal_dxbc,
                         ray_hybrid_svgf_temporal_dxbc + sizeof(ray_hybrid_svgf_temporal_dxbc));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        desc.dxil.assign(ray_hybrid_svgf_temporal_dxil,
                         ray_hybrid_svgf_temporal_dxil + sizeof(ray_hybrid_svgf_temporal_dxil));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto* bytes =
        reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_svgf_temporal_cs);
    desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_svgf_temporal_cs));
#endif
    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0,
               sizeof(HybridSvgfTemporalParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 3, 0, false);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 5, 0, false);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 6);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 7);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 8);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 9);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 10);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateSvgfAtrousProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_svgf_atrous";
    desc.entry = "RayHybridSvgfAtrousCS";
    desc.hlsl = "#define MDS_HYBRID_SVGF_ATROUS 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_rt),
                     rhi::hlsl::ray_hybrid_rt_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D11) {
        desc.dxbc.assign(ray_hybrid_svgf_atrous_dxbc,
                         ray_hybrid_svgf_atrous_dxbc + sizeof(ray_hybrid_svgf_atrous_dxbc));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        desc.dxil.assign(ray_hybrid_svgf_atrous_dxil,
                         ray_hybrid_svgf_atrous_dxil + sizeof(ray_hybrid_svgf_atrous_dxil));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto* bytes =
        reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_svgf_atrous_cs);
    desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_svgf_atrous_cs));
#endif
    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0, sizeof(HybridSvgfAtrousParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 3);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 4);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 5);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 6);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 7);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 8, 0, true);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateSurfelAllocateProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_surfel_allocate";
    desc.entry = "RayHybridSurfelAllocateCS";
    desc.hlsl = "#define MDS_SURFEL_ALLOCATE 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_surfel_gi),
                     rhi::hlsl::ray_hybrid_surfel_gi_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D11) {
        desc.dxbc.assign(ray_hybrid_surfel_allocate_dxbc,
                         ray_hybrid_surfel_allocate_dxbc + sizeof(ray_hybrid_surfel_allocate_dxbc));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        desc.dxil.assign(ray_hybrid_surfel_allocate_dxil,
                         ray_hybrid_surfel_allocate_dxil + sizeof(ray_hybrid_surfel_allocate_dxil));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto* bytes =
        reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_surfel_allocate_cs);
    desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_surfel_allocate_cs));
#endif
    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0, sizeof(SurfelAllocateParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 3, 0, false);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 4, 0, false);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 7);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateSurfelTraceProgram(bool useRayQuery, std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = useRayQuery ? "ray_hybrid_surfel_trace_query" : "ray_hybrid_surfel_trace_bvh";
    desc.entry = "RayHybridSurfelTraceCS";
    const auto deviceType = graphics::SystemInfo::Current().deviceType;
    if (useRayQuery) {
        if (deviceType == graphics::GraphicsDeviceType::Direct3D12) {
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
            desc.dxil.assign(ray_hybrid_surfel_trace_query_cs,
                             ray_hybrid_surfel_trace_query_cs +
                                 sizeof(ray_hybrid_surfel_trace_query_cs));
#else
            reason = "ray_hybrid_dxil_unavailable";
            return {};
#endif
        } else {
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
            const auto* bytes =
                reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_surfel_trace_query_cs);
            desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_surfel_trace_query_cs));
#else
            reason = "ray_hybrid_spirv_unavailable";
            return {};
#endif
        }
    } else {
        desc.hlsl = "#define MDS_SURFEL_TRACE 1\n";
        desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_surfel_gi),
                         rhi::hlsl::ray_hybrid_surfel_gi_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
        if (deviceType == graphics::GraphicsDeviceType::Direct3D11) {
            desc.dxbc.assign(ray_hybrid_surfel_trace_bvh_dxbc,
                             ray_hybrid_surfel_trace_bvh_dxbc +
                                 sizeof(ray_hybrid_surfel_trace_bvh_dxbc));
            desc.hlsl.clear();
        }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
        if (deviceType == graphics::GraphicsDeviceType::Direct3D12) {
            desc.dxil.assign(ray_hybrid_surfel_trace_bvh_dxil,
                             ray_hybrid_surfel_trace_bvh_dxil +
                                 sizeof(ray_hybrid_surfel_trace_bvh_dxil));
            desc.hlsl.clear();
        }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        const auto* bytes =
            reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_surfel_trace_bvh_cs);
        desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_surfel_trace_bvh_cs));
#endif
    }

    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0, sizeof(SurfelTraceParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 1, 0, false);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 2, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 3, 0, false);
    if (useRayQuery)
        AddBinding(desc, graphics::ShaderBindingKind::AccelerationStructure, 4);
    else
        AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 5, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 6, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 7, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 8, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 9, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 10);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 11);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateSurfelSampleProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_surfel_sample";
    desc.entry = "RayHybridSurfelSampleCS";
    desc.hlsl = "#define MDS_SURFEL_SAMPLE 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_surfel_gi),
                     rhi::hlsl::ray_hybrid_surfel_gi_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D11) {
        desc.dxbc.assign(ray_hybrid_surfel_sample_dxbc,
                         ray_hybrid_surfel_sample_dxbc + sizeof(ray_hybrid_surfel_sample_dxbc));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        desc.dxil.assign(ray_hybrid_surfel_sample_dxil,
                         ray_hybrid_surfel_sample_dxil + sizeof(ray_hybrid_surfel_sample_dxil));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto* bytes =
        reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_surfel_sample_cs);
    desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_surfel_sample_cs));
#endif
    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0, sizeof(SurfelSampleParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 3, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 5);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 6);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 7);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateGiSvgfTemporalProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_gi_svgf_temporal";
    desc.entry = "RayHybridGiSvgfTemporalCS";
    desc.hlsl = "#define MDS_GI_SVGF_TEMPORAL 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_surfel_gi),
                     rhi::hlsl::ray_hybrid_surfel_gi_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D11) {
        desc.dxbc.assign(ray_hybrid_gi_svgf_temporal_dxbc,
                         ray_hybrid_gi_svgf_temporal_dxbc +
                             sizeof(ray_hybrid_gi_svgf_temporal_dxbc));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        desc.dxil.assign(ray_hybrid_gi_svgf_temporal_dxil,
                         ray_hybrid_gi_svgf_temporal_dxil +
                             sizeof(ray_hybrid_gi_svgf_temporal_dxil));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto* bytes =
        reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_gi_svgf_temporal_cs);
    desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_gi_svgf_temporal_cs));
#endif
    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0,
               sizeof(HybridSvgfTemporalParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 3);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 5, 0, false);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 6);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 7);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateGiSvgfAtrousProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_gi_svgf_atrous";
    desc.entry = "RayHybridGiSvgfAtrousCS";
    desc.hlsl = "#define MDS_GI_SVGF_ATROUS 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_surfel_gi),
                     rhi::hlsl::ray_hybrid_surfel_gi_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D11) {
        desc.dxbc.assign(ray_hybrid_gi_svgf_atrous_dxbc,
                         ray_hybrid_gi_svgf_atrous_dxbc + sizeof(ray_hybrid_gi_svgf_atrous_dxbc));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        desc.dxil.assign(ray_hybrid_gi_svgf_atrous_dxil,
                         ray_hybrid_gi_svgf_atrous_dxil + sizeof(ray_hybrid_gi_svgf_atrous_dxil));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto* bytes =
        reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_gi_svgf_atrous_cs);
    desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_gi_svgf_atrous_cs));
#endif
    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0, sizeof(HybridSvgfAtrousParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 3);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 4);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 5);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateSsrPtProgram(bool useRayQuery, std::string& reason,
                                                  bool glass = false) {
    graphics::ComputeProgramDesc desc;
    desc.name = glass ? "ray_hybrid_glass"
                      : (useRayQuery ? "ray_hybrid_ssr_pt_query" : "ray_hybrid_ssr_pt_bvh");
    desc.entry = glass ? "RayHybridGlassCS" : "RayHybridSsrPtFallbackCS";
    if (!useRayQuery) {
        desc.hlsl = "#define MDS_HYBRID_SSR_PT 1\n";
        if (glass)
            desc.hlsl += "#define MDS_HYBRID_GLASS 1\n";
        desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_ssr_pt),
                         rhi::hlsl::ray_hybrid_ssr_pt_size);
    }
    const auto setBinary = [](auto& target, const auto& blob) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(blob);
        target.assign(bytes, bytes + sizeof(blob));
    };
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
    if (!useRayQuery &&
        graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D11) {
        if (glass)
            setBinary(desc.dxbc, ray_hybrid_glass_bvh_dxbc);
        else
            setBinary(desc.dxbc, ray_hybrid_ssr_pt_bvh_dxbc);
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        if (useRayQuery) {
            if (glass)
                setBinary(desc.dxil, ray_hybrid_glass_query_cs);
            else
                setBinary(desc.dxil, ray_hybrid_ssr_pt_query_cs);
        } else {
            if (glass)
                setBinary(desc.dxil, ray_hybrid_glass_bvh_dxil);
            else
                setBinary(desc.dxil, ray_hybrid_ssr_pt_bvh_dxil);
            desc.hlsl.clear();
        }
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    if (useRayQuery) {
        if (glass)
            setBinary(desc.spirv, rhi::spirv::ray_hybrid_glass_query_cs);
        else
            setBinary(desc.spirv, rhi::spirv::ray_hybrid_ssr_pt_query_cs);
    } else {
        if (glass)
            setBinary(desc.spirv, rhi::spirv::ray_hybrid_glass_bvh_cs);
        else
            setBinary(desc.spirv, rhi::spirv::ray_hybrid_ssr_pt_bvh_cs);
    }
#endif
    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0, sizeof(SsrPtParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 3);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 4);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 5);
    if (useRayQuery)
        AddBinding(desc, graphics::ShaderBindingKind::AccelerationStructure, 6);
    else
        AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 6, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 7, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 8, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 9, 0, true);
    if (glass)
        AddBinding(desc, graphics::ShaderBindingKind::Texture, 10);
    else
        AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 10, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 11, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 12, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 13, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 14);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 15);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateReflSvgfTemporalProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_refl_svgf_temporal";
    desc.entry = "RayHybridReflSvgfTemporalCS";
    desc.hlsl = "#define MDS_REFL_SVGF_TEMPORAL 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_ssr_pt),
                     rhi::hlsl::ray_hybrid_ssr_pt_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D11) {
        desc.dxbc.assign(ray_hybrid_refl_svgf_temporal_dxbc,
                         ray_hybrid_refl_svgf_temporal_dxbc +
                             sizeof(ray_hybrid_refl_svgf_temporal_dxbc));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        desc.dxil.assign(ray_hybrid_refl_svgf_temporal_dxil,
                         ray_hybrid_refl_svgf_temporal_dxil +
                             sizeof(ray_hybrid_refl_svgf_temporal_dxil));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto* bytes =
        reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_refl_svgf_temporal_cs);
    desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_refl_svgf_temporal_cs));
#endif
    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0, sizeof(ReflSvgfTemporalParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 3);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 4);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 5, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 6, 0, false);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 7);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 8);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateReflSvgfAtrousProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_refl_svgf_atrous";
    desc.entry = "RayHybridReflSvgfAtrousCS";
    desc.hlsl = "#define MDS_REFL_SVGF_ATROUS 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_ssr_pt),
                     rhi::hlsl::ray_hybrid_ssr_pt_size);
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D11) {
        desc.dxbc.assign(ray_hybrid_refl_svgf_atrous_dxbc,
                         ray_hybrid_refl_svgf_atrous_dxbc +
                             sizeof(ray_hybrid_refl_svgf_atrous_dxbc));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        desc.dxil.assign(ray_hybrid_refl_svgf_atrous_dxil,
                         ray_hybrid_refl_svgf_atrous_dxil +
                             sizeof(ray_hybrid_refl_svgf_atrous_dxil));
        desc.hlsl.clear();
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    const auto* bytes =
        reinterpret_cast<const std::uint8_t*>(rhi::spirv::ray_hybrid_refl_svgf_atrous_cs);
    desc.spirv.assign(bytes, bytes + sizeof(rhi::spirv::ray_hybrid_refl_svgf_atrous_cs));
#endif
    AddBinding(desc, graphics::ShaderBindingKind::Constants, 0, sizeof(HybridSvgfAtrousParamsGpu));
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 1);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 2);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 3);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 4);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 5);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 6);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 7);
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 8);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

void PackVertices(const RayPTMesh& mesh, std::vector<float>& pos4, std::vector<float>& norm4) {
    const auto vertexCount = mesh.positions.size() / 3;
    // Pack vertex UVs into the unused .w components of positions (uv.x) and normals (uv.y)
    // so Shadow/AO, SurfelGI, and SSR-PT can sample textures without an extra SRV binding.
    pos4.assign(vertexCount * 4u, 0.0f);
    norm4.assign(vertexCount * 4u, 0.0f);
    const bool hasNormals = (mesh.normals.size() == vertexCount * 3u);
    const bool hasUvs = (mesh.uvs.size() == vertexCount * 2u);
    for (std::size_t v = 0; v < vertexCount; ++v) {
        pos4[v * 4u + 0u] = mesh.positions[v * 3u + 0u];
        pos4[v * 4u + 1u] = mesh.positions[v * 3u + 1u];
        pos4[v * 4u + 2u] = mesh.positions[v * 3u + 2u];
        pos4[v * 4u + 3u] = hasUvs ? mesh.uvs[v * 2u + 0u] : 0.0f;
        if (hasNormals) {
            norm4[v * 4u + 0u] = mesh.normals[v * 3u + 0u];
            norm4[v * 4u + 1u] = mesh.normals[v * 3u + 1u];
            norm4[v * 4u + 2u] = mesh.normals[v * 3u + 2u];
        } else {
            norm4[v * 4u + 1u] = 1.0f;
        }
        norm4[v * 4u + 3u] = hasUvs ? mesh.uvs[v * 2u + 1u] : 0.0f;
    }
}

bool SameLightingMaterial(const RayPTMaterial& a, const RayPTMaterial& b) {
    return a.albedo == b.albedo && a.opacity == b.opacity && a.emission == b.emission &&
           a.emissionScale == b.emissionScale && a.atlas == b.atlas &&
           a.alphaCutout == b.alphaCutout && a.atlasRect == b.atlasRect &&
           a.transmission == b.transmission && a.ior == b.ior && a.roughness == b.roughness &&
           a.extinction == b.extinction && a.smoothness == b.smoothness && a.metallic == b.metallic;
}

} // namespace

bool ExtractRayPTMeshFromSceneRenderList(const render::SceneRenderList& sceneList,
                                         RayPTMesh& outMesh,
                                         std::vector<RayPTMaterial>* outMaterials) {
    outMesh.positions.clear();
    outMesh.normals.clear();
    outMesh.uvs.clear();
    outMesh.indices.clear();
    outMesh.triangleMaterial.clear();
    outMesh.triangleAlbedos.clear();
    if (outMaterials)
        outMaterials->clear();

    for (const auto& item : sceneList.draws) {
        if (!item.vertices || item.vertices->bytes.empty() || item.indexCount < 3u)
            continue;
        if (item.material.additive || item.material.diffuse[3] < 0.05f)
            continue;

        const std::size_t stride = 32u + rhi::AdditionalVertexUvs(item.vertexLayout) * 16u;
        const auto& vbytes = item.vertices->bytes;
        const std::size_t vcount = vbytes.size() / stride;
        if (vcount < 3u)
            continue;

        const bool indexed = item.indices && !item.indices->bytes.empty();
        const std::size_t elemSize =
            indexed && item.indices->indexFormat == rhi::IndexFormat::UInt32 ? 4u : 2u;
        const std::size_t available = indexed ? (item.indices->bytes.size() / elemSize) : vcount;
        if (item.firstIndex > available || item.indexCount > available - item.firstIndex)
            continue;

        graphics::Matrix4x4 world{};
        std::memcpy(world.m, item.world.data(), sizeof(world.m));

        const std::uint32_t materialIdx =
            outMaterials ? static_cast<std::uint32_t>(outMaterials->size()) : 0u;
        if (outMaterials) {
            const float colorScale = (item.sceneObject >= 257u) ? 10.0f : 1.0f;
            const float r = std::clamp(item.material.diffuse[0] * colorScale +
                                           item.material.ambient[0] * colorScale * 0.5f,
                                       0.0f, 1.0f);
            const float g = std::clamp(item.material.diffuse[1] * colorScale +
                                           item.material.ambient[1] * colorScale * 0.5f,
                                       0.0f, 1.0f);
            const float b = std::clamp(item.material.diffuse[2] * colorScale +
                                           item.material.ambient[2] * colorScale * 0.5f,
                                       0.0f, 1.0f);
            RayPTMaterial mat;
            mat.albedo = {SrgbToLinear(r), SrgbToLinear(g), SrgbToLinear(b)};
            if (item.sceneObject >= 257u) {
                mat.emission = {SrgbToLinear(item.material.emissive[0]),
                                SrgbToLinear(item.material.emissive[1]),
                                SrgbToLinear(item.material.emissive[2])};
            }
            mat.opacity = item.material.diffuse[3];
            mat.alphaCutout = (mat.opacity < 0.99f);
            outMaterials->push_back(mat);
        }

        const auto fetchIndex = [&](std::size_t offset) -> std::uint32_t {
            const std::size_t pos = item.firstIndex + offset;
            if (!indexed)
                return static_cast<std::uint32_t>(pos);
            std::uint32_t idx = 0u;
            std::memcpy(&idx, item.indices->bytes.data() + pos * elemSize, elemSize);
            return idx;
        };

        // Transform shared corners only once per draw. Number vertices by
        // first index use so animated poses retain the same connectivity.
        std::vector<std::uint32_t> remap(vcount, UINT32_MAX);
        const auto vertexPtr = [&](std::uint32_t index) {
            return vbytes.data() + std::size_t(index) * stride;
        };
        const auto valid = [&](std::uint32_t index) {
            if (index >= vcount)
                return false;
            if (remap[index] != UINT32_MAX)
                return true;
            std::array<float, 3> position;
            std::memcpy(position.data(), vertexPtr(index), 12u);
            return std::isfinite(position[0]) && std::isfinite(position[1]) &&
                   std::isfinite(position[2]);
        };
        for (std::size_t t = 0; t + 2u < item.indexCount; t += 3u) {
            const std::uint32_t triangle[] = {fetchIndex(t), fetchIndex(t + 1), fetchIndex(t + 2)};
            if (!valid(triangle[0]) || !valid(triangle[1]) || !valid(triangle[2]))
                continue;
            for (auto index : triangle) {
                auto& local = remap[index];
                if (local == UINT32_MAX) {
                    local = static_cast<std::uint32_t>(outMesh.positions.size() / 3u);
                    const auto* ptr = vertexPtr(index);
                    std::array<float, 3> pos, normal;
                    std::array<float, 2> uv;
                    std::memcpy(pos.data(), ptr, 12u);
                    std::memcpy(normal.data(), ptr + 12u, 12u);
                    std::memcpy(uv.data(), ptr + 24u, 8u);
                    pos = RayTransformPoint(pos, world);
                    normal = RayNormalize3(RayTransformDir(normal, world));
                    outMesh.positions.insert(outMesh.positions.end(), pos.begin(), pos.end());
                    outMesh.normals.insert(outMesh.normals.end(), normal.begin(), normal.end());
                    outMesh.uvs.insert(outMesh.uvs.end(), uv.begin(), uv.end());
                }
                outMesh.indices.push_back(local);
            }
            outMesh.triangleMaterial.push_back(materialIdx);
        }
    }
    return !outMesh.indices.empty();
}

// Only the split, animated entry point may carry samples across geometry updates.
// Compare topology exactly: equal counts alone cannot identify a compatible pose.
struct RayHybridRtResources::GeometryCache {
    std::uint64_t stageKey = 0;
    std::size_t staticVertices = 0;
    std::size_t dynamicVertices = 0;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> triangleMaterials;
    std::vector<RayPTMaterial> materials;
    SceneBvh bvh;
    std::vector<float> positions, normals;
};

// Refracted endpoints have no single opaque motion vector. Reuse only
// across identical camera, geometry and lighting inputs. In particular a
// topology-preserving refit can move an offscreen object in a reflection.
struct RayHybridRtResources::SpecularHistory {
    graphics::ComputeTextureHandle images[2]{};
    std::uint32_t previous = 0;
    bool valid = false;
    bool prepared = false;
    bool reuse = false;
    std::uint32_t stableFrames = 0;
    struct Key {
        SsrPtParamsGpu params{};
        graphics::Matrix4x4 projection{};
        graphics::TextureHandle sky{};
    } last, pending;

    void Prepare(const SsrPtParamsGpu& params, const RaySceneInputs& scene, bool allow) {
        pending = {params, scene.camera.proj, scene.skyboxTexture};
        pending.params.dimsFrame[2] = 0;  // frame index
        pending.params.bvhMatInfo[3] = 0; // surfel update stamp
        reuse =
            allow && valid && pending.sky.value == last.sky.value &&
            std::memcmp(&pending.params, &last.params, sizeof(params)) == 0 &&
            std::memcmp(pending.projection.m, last.projection.m, sizeof(pending.projection.m)) == 0;
    }

    void Commit() {
        valid = prepared;
        if (prepared) {
            stableFrames = reuse ? stableFrames + 1u : 1u;
            previous ^= 1u;
            last = pending;
            prepared = false;
        }
    }

    void Invalidate() { valid = prepared = reuse = false; }
};

graphics::ComputeTextureHandle RayHybridRtResources::GlassTexture() const {
    if (!glassHistory_)
        return {};
    return glassHistory_->images[glassHistory_->previous ^ std::uint32_t(glassHistory_->prepared)];
}

graphics::ComputeTextureHandle RayHybridRtResources::PreviousGlassTexture() const {
    return glassHistory_ ? glassHistory_->images[glassHistory_->previous]
                         : graphics::ComputeTextureHandle{};
}

bool RayHybridRtResources::ReusingGlass() const {
    return glassHistory_ && glassHistory_->prepared && glassHistory_->reuse;
}

RayHybridRtResources::RayHybridRtResources() = default;

RayHybridRtResources::~RayHybridRtResources() {
    Release();
}

void RayHybridRtResources::SetAlbedoAtlas(std::vector<std::uint8_t> rgba, std::uint32_t width,
                                          std::uint32_t height) {
    if (!width || !height || rgba.size() < std::size_t(width) * height * 4u) {
        ClearAlbedoAtlas();
        return;
    }
    stagedAtlasRgba_ = std::move(rgba);
    stagedAtlasWidth_ = width;
    stagedAtlasHeight_ = height;
}

void RayHybridRtResources::ClearAlbedoAtlas() {
    stagedAtlasRgba_.clear();
    stagedAtlasWidth_ = 0;
    stagedAtlasHeight_ = 0;
}

void RayHybridRtResources::ReleaseGeometry(bool keepStaticBlas, bool keepAtlas) {
    if (glassHistory_)
        glassHistory_->Invalidate();
    if (mirrorHistory_)
        mirrorHistory_->Invalidate();
    geometryCache_.reset();
    if (tlas_) {
        graphics::Graphics::Destroy(tlas_);
        tlas_ = {};
    }
    if (blas_) {
        graphics::Graphics::Destroy(blas_);
        blas_ = {};
    }
    if (dynamicBlas_) {
        graphics::Graphics::Destroy(dynamicBlas_);
        dynamicBlas_ = {};
    }
    if (!keepStaticBlas) {
        if (staticBlas_) {
            graphics::Graphics::Destroy(staticBlas_);
            staticBlas_ = {};
        }
        cachedStaticKey_ = 0;
        staticHasAlphaCutout_ = false;
    }
    for (auto* buf : {&bvhBuffer_, &positionsBuffer_, &normalsBuffer_, &indicesBuffer_,
                      &triMaterialBuffer_, &materialsBuffer_}) {
        if (*buf) {
            graphics::Graphics::Destroy(*buf);
            *buf = {};
        }
    }
    if (!keepAtlas) {
        if (albedoAtlasTex_) {
            graphics::Graphics::Destroy(albedoAtlasTex_);
            albedoAtlasTex_ = {};
        }
        atlasEnabled_ = false;
        atlasWidth_ = 1;
        atlasHeight_ = 1;
    }
    if (dummyWhiteTex_) {
        graphics::Graphics::Destroy(dummyWhiteTex_);
        dummyWhiteTex_ = {};
    }
    usesRayQuery_ = false;
    hasAlphaCutout_ = false;
    bvhNodeCount_ = 0;
    firstNonGlassNode_ = 0;
    bvhTriangleOffset_ = 0;
    triangleCount_ = 0;
    emitterTriangleCount_ = 0;
    materialCount_ = 0;
}

void RayHybridRtResources::ReleaseRenderTargets() {
    for (auto* prog : {&shadowAoProgram_, &svgfTemporalProgram_, &svgfAtrousProgram_}) {
        if (*prog) {
            graphics::Graphics::Destroy(*prog);
            *prog = {};
        }
    }
    shadowAoProgramIsRayQuery_ = false;

    glassLightCapacity_ = 0;
    hasFocusHistory_ = false;
    for (auto* buf : {&shadowAoParams_, &svgfTemporalParams_, &glassLight_, &glassClearParams_}) {
        if (*buf) {
            graphics::Graphics::Destroy(*buf);
            *buf = {};
        }
    }
    for (auto& buf : svgfAtrousParams_) {
        if (buf) {
            graphics::Graphics::Destroy(buf);
            buf = {};
        }
    }
    for (auto& buf : historyBuffers_) {
        if (buf) {
            graphics::Graphics::Destroy(buf);
            buf = {};
        }
    }
    for (auto* tex : {&rawShadowAo_, &bentNormalTex_, &atrousPing_[0], &atrousPing_[1],
                      &outputShadow_, &outputSsdo_}) {
        if (*tex) {
            graphics::Graphics::Destroy(*tex);
            *tex = {};
        }
    }
    width_ = height_ = 0;
    hasHistory_ = false;
    shadowAoPrepared_ = false;
}

void RayHybridRtResources::ReleaseSurfelGiResources() {
    for (auto* prog : {&surfelAllocateProgram_, &surfelTraceProgram_, &surfelSampleProgram_,
                       &giSvgfTemporalProgram_, &giSvgfAtrousProgram_}) {
        if (*prog) {
            graphics::Graphics::Destroy(*prog);
            *prog = {};
        }
    }
    surfelTraceProgramIsRayQuery_ = false;

    for (auto& buf : surfelPool_) {
        if (buf) {
            graphics::Graphics::Destroy(buf);
            buf = {};
        }
    }
    for (auto* buf : {&surfelStamp_, &surfelAllocateParams_, &surfelResolveParams_,
                      &surfelTraceParams_, &surfelSampleParams_, &surfelDebugParams_,
                      &surfelScheduleParams_, &giSvgfTemporalParams_}) {
        if (*buf) {
            graphics::Graphics::Destroy(*buf);
            *buf = {};
        }
    }
    for (auto& buf : giSvgfAtrousParams_) {
        if (buf) {
            graphics::Graphics::Destroy(buf);
            buf = {};
        }
    }
    for (auto& buf : giHistoryBuffers_) {
        if (buf) {
            graphics::Graphics::Destroy(buf);
            buf = {};
        }
    }
    for (auto* tex :
         {&rawSurfelGi_, &giAtrousPing_[0], &giAtrousPing_[1], &outputGi_, &surfelFullDebug_}) {
        if (*tex) {
            graphics::Graphics::Destroy(*tex);
            *tex = {};
        }
    }
    giWidth_ = giHeight_ = 0;
    hasGiHistory_ = false;
    hasSurfelCache_ = false;
    surfelsFrozen_ = false;
    surfelGiPrepared_ = false;
}

void RayHybridRtResources::ReleaseSsrPtResources() {
    for (auto* prog :
         {&glassProgram_, &ssrPtProgram_, &reflSvgfTemporalProgram_, &reflSvgfAtrousProgram_}) {
        if (*prog) {
            graphics::Graphics::Destroy(*prog);
            *prog = {};
        }
    }
    ssrPtProgramIsRayQuery_ = false;

    for (auto* buf :
         {&ssrPtParams_, &reflSvgfTemporalParams_, &dummySurfelPool_, &dummySurfelStamp_}) {
        if (*buf) {
            graphics::Graphics::Destroy(*buf);
            *buf = {};
        }
    }
    for (auto& buf : reflSvgfAtrousParams_) {
        if (buf) {
            graphics::Graphics::Destroy(buf);
            buf = {};
        }
    }
    for (auto& buf : reflHistoryBuffers_) {
        if (buf) {
            graphics::Graphics::Destroy(buf);
            buf = {};
        }
    }
    for (auto* history : {&glassHistory_, &mirrorHistory_}) {
        if (!*history)
            continue;
        for (auto image : (*history)->images)
            if (image)
                graphics::Graphics::Destroy(image);
        history->reset();
    }
    for (auto* tex :
         {&rawReflection_, &reflAtrousPing_[0], &reflAtrousPing_[1], &outputReflection_}) {
        if (*tex) {
            graphics::Graphics::Destroy(*tex);
            *tex = {};
        }
    }
    reflWidth_ = reflHeight_ = 0;
    hasReflHistory_ = false;
    reflPrepared_ = false;
}

void RayHybridRtResources::Release() {
    ReleaseSsrPtResources();
    ReleaseSurfelGiResources();
    ReleaseRenderTargets();
    ReleaseGeometry();
    ResetHistory();
}

void RayHybridRtResources::ResetHistory(bool keepSurfelCache) {
    if (glassHistory_)
        glassHistory_->Invalidate();
    if (mirrorHistory_)
        mirrorHistory_->Invalidate();
    hasHistory_ = false;
    hasFocusHistory_ = false;
    hasGiHistory_ = false;
    surfelsFrozen_ = false;
    hasReflHistory_ = false;
    shadowAoPrepared_ = false;
    surfelGiPrepared_ = false;
    reflPrepared_ = false;
    frameIndex_ = 0;
    historyIndex_ = 0;
    giHistoryIndex_ = 0;
    reflHistoryIndex_ = 0;
    // Advancing surfelFrameStamp_ by > SURFEL_MAX_AGE invalidates all cached surfels in O(1).
    if (!keepSurfelCache) {
        hasSurfelCache_ = false;
        surfelFrameStamp_ += kSurfelMaxAge + 2u;
    }
    prevView_ = RayIdentityMatrix();
    prevViewProj_ = RayIdentityMatrix();
}

bool RayHybridRtResources::BuildGeometry(const RayPTMesh& mesh, std::string& reason,
                                         RayPTTraversal traversal,
                                         const std::vector<RayPTMaterial>* materials) {
    const bool built = BuildMergedGeometry(mesh, reason, traversal, materials, false);
    // Standalone builds never refit the CPU tree.
    geometryCache_.reset();
    return built;
}

bool RayHybridRtResources::BuildMergedGeometry(const RayPTMesh& mesh, std::string& reason,
                                               RayPTTraversal traversal,
                                               const std::vector<RayPTMaterial>* materials,
                                               bool continuing) {
    ReleaseGeometry(false, continuing);
    const std::size_t vertexCount = mesh.positions.size() / 3u;
    const std::size_t triCount = mesh.indices.size() / 3u;
    if (vertexCount < 3u || triCount == 0u) {
        reason = "invalid_hybrid_rt_mesh";
        return false;
    }
    for (std::uint32_t idx : mesh.indices) {
        if (idx >= vertexCount) {
            reason = "hybrid_rt_index_out_of_range";
            return false;
        }
    }

    const auto info = graphics::SystemInfo::Current();
    if (!info.features.compute) {
        reason = "hybrid_rt_compute_not_supported";
        return false;
    }
    if (traversal == RayPTTraversal::Auto) {
        const bool disabled = std::getenv("MDS_RT_DISABLE_RAY_QUERY") != nullptr;
        traversal = (info.features.rayQuery && !info.features.softwareDevice && !disabled)
                        ? RayPTTraversal::RayQuery
                        : RayPTTraversal::ComputeBvh;
    }
    if (traversal == RayPTTraversal::RayQuery && !info.features.rayQuery) {
        reason = "ray_query_not_supported";
        return false;
    }

    usesRayQuery_ = (traversal == RayPTTraversal::RayQuery);
    triangleCount_ = static_cast<std::uint32_t>(triCount);

    // Upload RGBA8 albedo+alpha atlas (or 1x1 white fallback) and shared 1x1 white dummy texture.
    const std::uint8_t whitePixel[4] = {255u, 255u, 255u, 255u};
    dummyWhiteTex_ = graphics::Graphics::CreateTexture(
        graphics::TextureDesc{1u, 1u, graphics::GraphicsFormat::Rgba8Unorm},
        graphics::ByteView{whitePixel, sizeof(whitePixel)}, reason);
    if (!dummyWhiteTex_) {
        ReleaseGeometry();
        return false;
    }
    if (!continuing) {
        if (!stagedAtlasRgba_.empty() && stagedAtlasWidth_ > 0u && stagedAtlasHeight_ > 0u) {
            albedoAtlasTex_ = graphics::Graphics::CreateTexture(
                graphics::TextureDesc{stagedAtlasWidth_, stagedAtlasHeight_,
                                      graphics::GraphicsFormat::Rgba8Unorm},
                graphics::ByteView{stagedAtlasRgba_.data(), stagedAtlasRgba_.size()}, reason);
            if (!albedoAtlasTex_) {
                ReleaseGeometry();
                return false;
            }
            atlasEnabled_ = true;
            atlasWidth_ = stagedAtlasWidth_;
            atlasHeight_ = stagedAtlasHeight_;
        } else {
            albedoAtlasTex_ = graphics::Graphics::CreateTexture(
                graphics::TextureDesc{1u, 1u, graphics::GraphicsFormat::Rgba8Unorm},
                graphics::ByteView{whitePixel, sizeof(whitePixel)}, reason);
            if (!albedoAtlasTex_) {
                ReleaseGeometry();
                return false;
            }
            atlasEnabled_ = false;
            atlasWidth_ = 1u;
            atlasHeight_ = 1u;
        }
    }

    std::vector<SurfelMaterialGpu> gpuMaterials;
    hasAlphaCutout_ = false;
    if (materials && !materials->empty()) {
        gpuMaterials.reserve(materials->size());
        for (const auto& m : *materials) {
            gpuMaterials.push_back(PackLightingMaterial(m, atlasEnabled_));
            hasAlphaCutout_ |= (std::uint32_t(gpuMaterials.back().emissionFlags[3]) & 2u) != 0;
        }
    } else {
        gpuMaterials.push_back(SurfelMaterialGpu{});
    }
    hasGlass_ = std::any_of(gpuMaterials.begin(), gpuMaterials.end(),
                            [](const auto& m) { return m.glass[3] > 0.f; });
    materialCount_ = static_cast<std::uint32_t>(gpuMaterials.size());

    if (usesRayQuery_) {
        graphics::AccelerationStructureTriangleGeometry geom;
        geom.positions = mesh.positions.data();
        geom.vertexCount = static_cast<std::uint32_t>(vertexCount);
        geom.vertexStride = 12u;
        geom.indices = mesh.indices.data();
        geom.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
        geom.opaque = !hasAlphaCutout_;
        blas_ = graphics::Graphics::CreateBottomLevelAS(&geom, 1u, reason);
        if (!blas_) {
            ReleaseGeometry();
            return false;
        }
        graphics::AccelerationStructureInstance inst;
        inst.blas = blas_;
        tlas_ = graphics::Graphics::CreateTopLevelAS(&inst, 1u, reason);
        if (!tlas_) {
            ReleaseGeometry();
            return false;
        }
    } else {
        std::vector<std::uint8_t> glass;
        if (hasGlass_) {
            glass.resize(triCount);
            for (std::size_t i = 0; i < triCount; ++i)
                glass[i] = gpuMaterials[TriangleMaterial(mesh, i, materialCount_)].glass[3] > 0.f;
        }
        SceneBvh bvh = BuildSceneBvh(mesh.positions, mesh.indices, glass);
        firstNonGlassNode_ = bvh.firstNonGlassNode;
        if (bvh.data.empty() || bvh.nodeCount == 0u) {
            reason = "hybrid_rt_bvh_build_failed";
            ReleaseGeometry();
            return false;
        }
        bvhNodeCount_ = bvh.nodeCount;
        bvhTriangleOffset_ = bvh.triangleIdOffset;

        graphics::BufferDesc bvhDesc{graphics::BufferUsage::Structured,
                                     bvh.data.size() * sizeof(float), false};
        bvhDesc.stride = 16u;
        bvhBuffer_ = graphics::Graphics::CreateBuffer(
            bvhDesc, {bvh.data.data(), bvh.data.size() * sizeof(float)}, reason);
        if (!bvhBuffer_) {
            ReleaseGeometry();
            return false;
        }
        geometryCache_ = std::make_unique<GeometryCache>();
        geometryCache_->bvh = std::move(bvh);
    }

    std::vector<float> pos4, norm4;
    PackVertices(mesh, pos4, norm4);

    graphics::BufferDesc posDesc{graphics::BufferUsage::Structured, pos4.size() * sizeof(float),
                                 false};
    posDesc.stride = 16u;
    positionsBuffer_ = graphics::Graphics::CreateBuffer(
        posDesc, {pos4.data(), pos4.size() * sizeof(float)}, reason);
    if (!positionsBuffer_) {
        ReleaseGeometry();
        return false;
    }

    graphics::BufferDesc normDesc{graphics::BufferUsage::Structured, norm4.size() * sizeof(float),
                                  false};
    normDesc.stride = 16u;
    normalsBuffer_ = graphics::Graphics::CreateBuffer(
        normDesc, {norm4.data(), norm4.size() * sizeof(float)}, reason);
    if (!normalsBuffer_) {
        ReleaseGeometry();
        return false;
    }

    indicesBuffer_ = CreateHybridIndices(mesh, hasGlass_, materialCount_, reason);
    if (!indicesBuffer_) {
        ReleaseGeometry();
        return false;
    }

    triMaterialBuffer_ =
        CreateTriangleMaterialBuffer(mesh, gpuMaterials, emitterTriangleCount_, reason);
    if (!triMaterialBuffer_) {
        ReleaseGeometry();
        return false;
    }

    graphics::BufferDesc matDesc{graphics::BufferUsage::Structured,
                                 gpuMaterials.size() * sizeof(SurfelMaterialGpu), false};
    matDesc.stride = sizeof(SurfelMaterialGpu);
    materialsBuffer_ = graphics::Graphics::CreateBuffer(
        matDesc, {gpuMaterials.data(), gpuMaterials.size() * sizeof(SurfelMaterialGpu)}, reason);
    if (!materialsBuffer_) {
        ReleaseGeometry();
        return false;
    }

    if (shadowAoProgram_ && shadowAoProgramIsRayQuery_ != usesRayQuery_) {
        graphics::Graphics::Destroy(shadowAoProgram_);
        shadowAoProgram_ = {};
    }
    if (surfelTraceProgram_ && surfelTraceProgramIsRayQuery_ != usesRayQuery_) {
        graphics::Graphics::Destroy(surfelTraceProgram_);
        surfelTraceProgram_ = {};
    }
    if (ssrPtProgram_ && ssrPtProgramIsRayQuery_ != usesRayQuery_) {
        graphics::Graphics::Destroy(ssrPtProgram_);
        ssrPtProgram_ = {};
    }
    if (width_ > 0 && height_ > 0 && !EnsurePrograms(reason))
        return false;
    if (giWidth_ > 0 && giHeight_ > 0 && !EnsureSurfelGiPrograms(reason))
        return false;
    if (reflWidth_ > 0 && reflHeight_ > 0 && !EnsureSsrPtPrograms(reason))
        return false;

    if (!continuing)
        ResetHistory();
    reason.clear();
    return true;
}

bool RayHybridRtResources::BuildGeometrySplit(const RayPTMesh& staticMesh,
                                              const std::vector<RayPTMaterial>& staticMaterials,
                                              std::uint64_t staticKey, const RayPTMesh& dynamicMesh,
                                              const std::vector<RayPTMaterial>& dynamicMaterials,
                                              bool atlasChanged, std::string& reason,
                                              RayPTTraversal traversal) {
    const std::size_t staticVerts = staticMesh.positions.size() / 3u;
    const std::size_t staticTris = staticMesh.indices.size() / 3u;
    const std::size_t dynVerts = dynamicMesh.positions.size() / 3u;
    const std::size_t dynTris = dynamicMesh.indices.size() / 3u;
    const auto validPart = [](const RayPTMesh& mesh, std::size_t vertices) {
        return mesh.positions.size() % 3u == 0 && mesh.indices.size() % 3u == 0 &&
               std::all_of(mesh.indices.begin(), mesh.indices.end(),
                           [vertices](std::uint32_t index) { return index < vertices; });
    };
    if ((!staticTris && !dynTris) || !validPart(staticMesh, staticVerts) ||
        !validPart(dynamicMesh, dynVerts)) {
        reason = "invalid_hybrid_rt_split_mesh";
        return false;
    }

    const auto info = graphics::SystemInfo::Current();
    if (!info.features.compute) {
        reason = "hybrid_rt_compute_not_supported";
        return false;
    }
    if (traversal == RayPTTraversal::Auto) {
        const bool disabled = std::getenv("MDS_RT_DISABLE_RAY_QUERY") != nullptr;
        traversal = (info.features.rayQuery && !info.features.softwareDevice && !disabled)
                        ? RayPTTraversal::RayQuery
                        : RayPTTraversal::ComputeBvh;
    }
    const bool wantRayQuery = (traversal == RayPTTraversal::RayQuery) && info.features.rayQuery;

    RayPTMesh merged;
    std::vector<RayPTMaterial> mergedMats;
    const std::size_t totalVerts = staticVerts + dynVerts;
    const std::size_t totalTris = staticTris + dynTris;
    merged.positions.reserve(totalVerts * 3u);
    merged.normals.reserve(totalVerts * 3u);
    merged.uvs.reserve(totalVerts * 2u);
    merged.indices.reserve(totalTris * 3u);
    merged.triangleMaterial.reserve(totalTris);
    mergedMats.reserve(staticMaterials.size() + dynamicMaterials.size());

    auto appendPart = [&](const RayPTMesh& src, const std::vector<RayPTMaterial>& mats) {
        const std::uint32_t baseV = static_cast<std::uint32_t>(merged.positions.size() / 3u);
        const std::uint32_t baseM = static_cast<std::uint32_t>(mergedMats.size());
        const std::size_t partTris = src.indices.size() / 3u;
        if (!partTris)
            return;
        merged.positions.insert(merged.positions.end(), src.positions.begin(), src.positions.end());
        if (src.normals.size() == src.positions.size())
            merged.normals.insert(merged.normals.end(), src.normals.begin(), src.normals.end());
        else
            merged.normals.resize(merged.positions.size(), 0.0f);
        if (src.uvs.size() == (src.positions.size() / 3u) * 2u)
            merged.uvs.insert(merged.uvs.end(), src.uvs.begin(), src.uvs.end());
        else
            merged.uvs.resize((merged.positions.size() / 3u) * 2u, 0.0f);
        for (std::uint32_t idx : src.indices)
            merged.indices.push_back(baseV + idx);
        mergedMats.insert(mergedMats.end(), mats.begin(), mats.end());
        for (std::size_t t = 0; t < partTris; ++t) {
            const std::uint32_t m = t < src.triangleMaterial.size() ? src.triangleMaterial[t] : 0u;
            merged.triangleMaterial.push_back(baseM + m);
        }
    };
    appendPart(staticMesh, staticMaterials);
    appendPart(dynamicMesh, dynamicMaterials);

    const auto* previous = geometryCache_.get();
    const bool continuing =
        previous && HasGeometry() && wantRayQuery == usesRayQuery_ && !atlasChanged &&
        staticKey == previous->stageKey && staticVerts == previous->staticVertices &&
        dynVerts == previous->dynamicVertices && merged.indices == previous->indices &&
        merged.triangleMaterial == previous->triangleMaterials &&
        std::equal(mergedMats.begin(), mergedMats.end(), previous->materials.begin(),
                   previous->materials.end(), SameLightingMaterial);
    if (continuing && !wantRayQuery) {
        auto& cache = *geometryCache_;
        if (glassHistory_)
            glassHistory_->Invalidate();
        if (mirrorHistory_)
            mirrorHistory_->Invalidate();
        RefitSceneBvh(cache.bvh, merged.positions, merged.indices);
        PackVertices(merged, cache.positions, cache.normals);
        const auto upload = [&](graphics::GraphicsBufferHandle handle,
                                const std::vector<float>& data) {
            return graphics::Graphics::WriteBuffer(
                handle, {data.data(), data.size() * sizeof(float)}, reason);
        };
        if (upload(bvhBuffer_, cache.bvh.data) && upload(positionsBuffer_, cache.positions) &&
            upload(normalsBuffer_, cache.normals))
            return true;
        // A partial upload cannot be used for the next frame.
        ReleaseGeometry();
        ResetHistory();
        return false;
    }
    const auto rememberGeometry = [&] {
        if (!geometryCache_)
            geometryCache_ = std::make_unique<GeometryCache>();
        auto& cache = *geometryCache_;
        cache.stageKey = staticKey;
        cache.staticVertices = staticVerts;
        cache.dynamicVertices = dynVerts;
        cache.indices = std::move(merged.indices);
        cache.triangleMaterials = std::move(merged.triangleMaterial);
        cache.materials = std::move(mergedMats);
    };
    if (!wantRayQuery || staticTris == 0u || dynTris == 0u) {
        if (!BuildMergedGeometry(merged, reason,
                                 wantRayQuery ? RayPTTraversal::RayQuery
                                              : RayPTTraversal::ComputeBvh,
                                 &mergedMats, continuing))
            return false;
        rememberGeometry();
        return true;
    }

    auto hasCutout = [](const std::vector<RayPTMaterial>& mats) {
        for (const auto& m : mats) {
            if (m.transmission > 0.5f || m.alphaCutout || m.opacity < 0.99f)
                return true;
        }
        return false;
    };
    const bool curStaticCutout = hasCutout(staticMaterials);
    const bool reuseStaticBlas = continuing && staticKey != 0ull && staticKey == cachedStaticKey_ &&
                                 bool(staticBlas_) && (curStaticCutout == staticHasAlphaCutout_);
    const bool keepAtlas = !atlasChanged && bool(albedoAtlasTex_);
    ReleaseGeometry(reuseStaticBlas, keepAtlas);

    usesRayQuery_ = true;
    triangleCount_ = static_cast<std::uint32_t>(totalTris);

    const std::uint8_t whitePixel[4] = {255u, 255u, 255u, 255u};
    dummyWhiteTex_ = graphics::Graphics::CreateTexture(
        graphics::TextureDesc{1u, 1u, graphics::GraphicsFormat::Rgba8Unorm},
        graphics::ByteView{whitePixel, sizeof(whitePixel)}, reason);
    if (!dummyWhiteTex_) {
        ReleaseGeometry();
        return false;
    }
    if (!keepAtlas) {
        if (!stagedAtlasRgba_.empty() && stagedAtlasWidth_ > 0u && stagedAtlasHeight_ > 0u) {
            albedoAtlasTex_ = graphics::Graphics::CreateTexture(
                graphics::TextureDesc{stagedAtlasWidth_, stagedAtlasHeight_,
                                      graphics::GraphicsFormat::Rgba8Unorm},
                graphics::ByteView{stagedAtlasRgba_.data(), stagedAtlasRgba_.size()}, reason);
            atlasEnabled_ = bool(albedoAtlasTex_);
            atlasWidth_ = atlasEnabled_ ? stagedAtlasWidth_ : 1u;
            atlasHeight_ = atlasEnabled_ ? stagedAtlasHeight_ : 1u;
        } else {
            albedoAtlasTex_ = graphics::Graphics::CreateTexture(
                graphics::TextureDesc{1u, 1u, graphics::GraphicsFormat::Rgba8Unorm},
                graphics::ByteView{whitePixel, sizeof(whitePixel)}, reason);
            atlasEnabled_ = false;
            atlasWidth_ = 1u;
            atlasHeight_ = 1u;
        }
        if (!albedoAtlasTex_) {
            ReleaseGeometry();
            return false;
        }
    }

    const bool dynCutout = hasCutout(dynamicMaterials);
    if (!reuseStaticBlas) {
        staticHasAlphaCutout_ = curStaticCutout;
        graphics::AccelerationStructureTriangleGeometry sGeom;
        sGeom.positions = staticMesh.positions.data();
        sGeom.vertexCount = static_cast<std::uint32_t>(staticVerts);
        sGeom.vertexStride = 12u;
        sGeom.indices = staticMesh.indices.data();
        sGeom.indexCount = static_cast<std::uint32_t>(staticMesh.indices.size());
        sGeom.opaque = !staticHasAlphaCutout_;
        staticBlas_ = graphics::Graphics::CreateBottomLevelAS(&sGeom, 1u, reason);
        if (!staticBlas_) {
            ReleaseGeometry();
            return false;
        }
        cachedStaticKey_ = staticKey;
    }

    graphics::AccelerationStructureTriangleGeometry dGeom;
    dGeom.positions = dynamicMesh.positions.data();
    dGeom.vertexCount = static_cast<std::uint32_t>(dynVerts);
    dGeom.vertexStride = 12u;
    dGeom.indices = dynamicMesh.indices.data();
    dGeom.indexCount = static_cast<std::uint32_t>(dynamicMesh.indices.size());
    dGeom.opaque = !dynCutout;
    dynamicBlas_ = graphics::Graphics::CreateBottomLevelAS(&dGeom, 1u, reason);
    if (!dynamicBlas_) {
        ReleaseGeometry();
        return false;
    }

    graphics::AccelerationStructureInstance insts[2];
    insts[0].blas = staticBlas_;
    insts[0].customIndex = 0u;
    insts[0].forceOpaque = !staticHasAlphaCutout_;
    insts[1].blas = dynamicBlas_;
    insts[1].customIndex = static_cast<std::uint32_t>(staticTris);
    insts[1].forceOpaque = !dynCutout;
    tlas_ = graphics::Graphics::CreateTopLevelAS(insts, 2u, reason);
    if (!tlas_) {
        ReleaseGeometry();
        return false;
    }

    std::vector<SurfelMaterialGpu> gpuMaterials;
    hasAlphaCutout_ = staticHasAlphaCutout_ || dynCutout;
    gpuMaterials.reserve(mergedMats.size());
    for (const auto& m : mergedMats)
        gpuMaterials.push_back(PackLightingMaterial(m, atlasEnabled_));
    if (gpuMaterials.empty())
        gpuMaterials.push_back(SurfelMaterialGpu{});
    hasGlass_ = std::any_of(gpuMaterials.begin(), gpuMaterials.end(),
                            [](const auto& m) { return m.glass[3] > 0.f; });
    materialCount_ = static_cast<std::uint32_t>(gpuMaterials.size());

    std::vector<float> pos4, norm4;
    PackVertices(merged, pos4, norm4);
    graphics::BufferDesc posDesc{graphics::BufferUsage::Structured, pos4.size() * sizeof(float),
                                 false};
    posDesc.stride = 16u;
    positionsBuffer_ = graphics::Graphics::CreateBuffer(
        posDesc, {pos4.data(), pos4.size() * sizeof(float)}, reason);
    graphics::BufferDesc normDesc{graphics::BufferUsage::Structured, norm4.size() * sizeof(float),
                                  false};
    normDesc.stride = 16u;
    normalsBuffer_ = graphics::Graphics::CreateBuffer(
        normDesc, {norm4.data(), norm4.size() * sizeof(float)}, reason);
    indicesBuffer_ = CreateHybridIndices(merged, hasGlass_, materialCount_, reason);
    triMaterialBuffer_ =
        CreateTriangleMaterialBuffer(merged, gpuMaterials, emitterTriangleCount_, reason);
    graphics::BufferDesc matDesc{graphics::BufferUsage::Structured,
                                 gpuMaterials.size() * sizeof(SurfelMaterialGpu), false};
    matDesc.stride = sizeof(SurfelMaterialGpu);
    materialsBuffer_ = graphics::Graphics::CreateBuffer(
        matDesc, {gpuMaterials.data(), gpuMaterials.size() * sizeof(SurfelMaterialGpu)}, reason);
    if (!positionsBuffer_ || !normalsBuffer_ || !indicesBuffer_ || !triMaterialBuffer_ ||
        !materialsBuffer_) {
        ReleaseGeometry();
        return false;
    }

    if (shadowAoProgram_ && shadowAoProgramIsRayQuery_ != usesRayQuery_) {
        graphics::Graphics::Destroy(shadowAoProgram_);
        shadowAoProgram_ = {};
    }
    if (surfelTraceProgram_ && surfelTraceProgramIsRayQuery_ != usesRayQuery_) {
        graphics::Graphics::Destroy(surfelTraceProgram_);
        surfelTraceProgram_ = {};
    }
    if (ssrPtProgram_ && ssrPtProgramIsRayQuery_ != usesRayQuery_) {
        graphics::Graphics::Destroy(ssrPtProgram_);
        ssrPtProgram_ = {};
    }
    if (width_ > 0 && height_ > 0 && !EnsurePrograms(reason))
        return false;
    if (giWidth_ > 0 && giHeight_ > 0 && !EnsureSurfelGiPrograms(reason))
        return false;
    if (reflWidth_ > 0 && reflHeight_ > 0 && !EnsureSsrPtPrograms(reason))
        return false;

    rememberGeometry();
    if (!continuing)
        ResetHistory();
    reason.clear();
    return true;
}

bool RayHybridRtResources::EnsurePrograms(std::string& reason) {
    if (!shadowAoProgram_ || shadowAoProgramIsRayQuery_ != usesRayQuery_) {
        if (shadowAoProgram_) {
            graphics::Graphics::Destroy(shadowAoProgram_);
            shadowAoProgram_ = {};
        }
        shadowAoProgram_ = CreateShadowAoProgram(usesRayQuery_, reason);
        if (!shadowAoProgram_)
            return false;
        shadowAoProgramIsRayQuery_ = usesRayQuery_;
    }
    if (!svgfTemporalProgram_) {
        svgfTemporalProgram_ = CreateSvgfTemporalProgram(reason);
        if (!svgfTemporalProgram_)
            return false;
    }
    if (!svgfAtrousProgram_) {
        svgfAtrousProgram_ = CreateSvgfAtrousProgram(reason);
        if (!svgfAtrousProgram_)
            return false;
    }
    return true;
}

bool RayHybridRtResources::EnsureSurfelGiPrograms(std::string& reason) {
    if (!surfelAllocateProgram_) {
        surfelAllocateProgram_ = CreateSurfelAllocateProgram(reason);
        if (!surfelAllocateProgram_)
            return false;
    }
    if (!surfelTraceProgram_ || surfelTraceProgramIsRayQuery_ != usesRayQuery_) {
        if (surfelTraceProgram_) {
            graphics::Graphics::Destroy(surfelTraceProgram_);
            surfelTraceProgram_ = {};
        }
        surfelTraceProgram_ = CreateSurfelTraceProgram(usesRayQuery_, reason);
        if (!surfelTraceProgram_)
            return false;
        surfelTraceProgramIsRayQuery_ = usesRayQuery_;
    }
    if (!surfelSampleProgram_) {
        surfelSampleProgram_ = CreateSurfelSampleProgram(reason);
        if (!surfelSampleProgram_)
            return false;
    }
    if (!giSvgfTemporalProgram_) {
        giSvgfTemporalProgram_ = CreateGiSvgfTemporalProgram(reason);
        if (!giSvgfTemporalProgram_)
            return false;
    }
    if (!giSvgfAtrousProgram_) {
        giSvgfAtrousProgram_ = CreateGiSvgfAtrousProgram(reason);
        if (!giSvgfAtrousProgram_)
            return false;
    }
    return true;
}

bool RayHybridRtResources::EnsureSsrPtPrograms(std::string& reason) {
    if (glassProgram_ && ssrPtProgramIsRayQuery_ != usesRayQuery_) {
        graphics::Graphics::Destroy(glassProgram_);
        glassProgram_ = {};
    }
    if (!ssrPtProgram_ || ssrPtProgramIsRayQuery_ != usesRayQuery_) {
        if (ssrPtProgram_) {
            graphics::Graphics::Destroy(ssrPtProgram_);
            ssrPtProgram_ = {};
        }
        ssrPtProgram_ = CreateSsrPtProgram(usesRayQuery_, reason);
        if (!ssrPtProgram_)
            return false;
        ssrPtProgramIsRayQuery_ = usesRayQuery_;
    }
    if (!reflSvgfTemporalProgram_) {
        reflSvgfTemporalProgram_ = CreateReflSvgfTemporalProgram(reason);
        if (!reflSvgfTemporalProgram_)
            return false;
    }
    if (!reflSvgfAtrousProgram_) {
        reflSvgfAtrousProgram_ = CreateReflSvgfAtrousProgram(reason);
        if (!reflSvgfAtrousProgram_)
            return false;
    }
    return true;
}

bool RayHybridRtResources::EnsureRenderTargets(std::uint32_t width, std::uint32_t height,
                                               std::string& reason, bool halfRes) {
    reason.clear();
    const std::uint32_t traceW = halfRes ? (std::max)(1u, (width + 1u) / 2u) : width;
    const std::uint32_t traceH = halfRes ? (std::max)(1u, (height + 1u) / 2u) : height;
    const std::uint64_t pixels = std::uint64_t(traceW) * traceH;
    constexpr std::uint64_t kMaxStorageBytes = 128ull * 1024ull * 1024ull;
    if (!width || !height || !pixels || pixels > kMaxStorageBytes / sizeof(HybridPixelHistoryGpu)) {
        reason = "hybrid_rt_invalid_extent";
        return false;
    }
    if (width_ == width && height_ == height && halfRes_ == halfRes && rawShadowAo_ &&
        outputShadow_ && outputSsdo_ && EnsurePrograms(reason)) {
        return true;
    }

    ReleaseRenderTargets();
    if (!EnsurePrograms(reason)) {
        ReleaseRenderTargets();
        return false;
    }

    const HybridShadowAoParamsGpu initShadowAo{};
    shadowAoParams_ = graphics::Graphics::CreateBuffer(
        {graphics::BufferUsage::Constant, sizeof(initShadowAo), true},
        {&initShadowAo, sizeof(initShadowAo)}, reason);
    if (!shadowAoParams_) {
        ReleaseRenderTargets();
        return false;
    }

    const HybridSvgfTemporalParamsGpu initTemporal{};
    svgfTemporalParams_ = graphics::Graphics::CreateBuffer(
        {graphics::BufferUsage::Constant, sizeof(initTemporal), true},
        {&initTemporal, sizeof(initTemporal)}, reason);
    if (!svgfTemporalParams_) {
        ReleaseRenderTargets();
        return false;
    }

    const HybridSvgfAtrousParamsGpu initAtrous{};
    for (auto& buf : svgfAtrousParams_) {
        buf = graphics::Graphics::CreateBuffer(
            {graphics::BufferUsage::Constant, sizeof(initAtrous), true},
            {&initAtrous, sizeof(initAtrous)}, reason);
        if (!buf) {
            ReleaseRenderTargets();
            return false;
        }
    }

    const std::vector<HybridPixelHistoryGpu> zeroHistory(static_cast<std::size_t>(pixels));
    for (auto& buf : historyBuffers_) {
        graphics::BufferDesc hd{graphics::BufferUsage::Structured,
                                zeroHistory.size() * sizeof(HybridPixelHistoryGpu), false};
        hd.stride = sizeof(HybridPixelHistoryGpu);
        hd.preferDeviceLocal = true;
        buf = graphics::Graphics::CreateBuffer(
            hd, {zeroHistory.data(), zeroHistory.size() * sizeof(HybridPixelHistoryGpu)}, reason);
        if (!buf) {
            ReleaseRenderTargets();
            return false;
        }
    }

    const graphics::ComputeTextureDesc traceDesc{traceW, traceH,
                                                 graphics::GraphicsFormat::Rgba16Float};
    const graphics::ComputeTextureDesc fullDesc{width, height,
                                                graphics::GraphicsFormat::Rgba16Float};
    for (auto* tex : {&rawShadowAo_, &bentNormalTex_, &atrousPing_[0], &atrousPing_[1]}) {
        *tex = graphics::Graphics::CreateComputeTexture(traceDesc, reason);
        if (!*tex) {
            ReleaseRenderTargets();
            return false;
        }
    }
    for (auto* tex : {&outputShadow_, &outputSsdo_}) {
        *tex = graphics::Graphics::CreateComputeTexture(fullDesc, reason);
        if (!*tex) {
            ReleaseRenderTargets();
            return false;
        }
    }

    width_ = width;
    height_ = height;
    traceWidth_ = traceW;
    traceHeight_ = traceH;
    halfRes_ = halfRes;
    hasHistory_ = false;
    return true;
}

bool RayHybridRtResources::EnsureSurfelGiResources(std::uint32_t width, std::uint32_t height,
                                                   std::string& reason, bool halfRes,
                                                   bool guiding) {
    reason.clear();
    const std::uint32_t traceW = halfRes ? (std::max)(1u, (width + 1u) / 2u) : width;
    const std::uint32_t traceH = halfRes ? (std::max)(1u, (height + 1u) / 2u) : height;
    const std::uint64_t pixels = std::uint64_t(traceW) * traceH;
    constexpr std::uint64_t kMaxStorageBytes = 128ull * 1024ull * 1024ull;
    if (!width || !height || !pixels || pixels > kMaxStorageBytes / sizeof(HybridGiHistoryGpu)) {
        reason = "hybrid_surfel_gi_invalid_extent";
        return false;
    }
    if (giWidth_ == width && giHeight_ == height && giHalfRes_ == halfRes &&
        giGuiding_ == guiding && surfelPool_[0] && surfelPool_[1] && surfelStamp_ && rawSurfelGi_ &&
        outputGi_ && EnsureSurfelGiPrograms(reason)) {
        return true;
    }

    ReleaseSurfelGiResources();
    if (!EnsureSurfelGiPrograms(reason)) {
        ReleaseSurfelGiResources();
        return false;
    }

    const std::vector<SurfelDataGpu> zeroSurfels(kSurfelTotalSlots);
    for (auto& pool : surfelPool_) {
        graphics::BufferDesc sd{graphics::BufferUsage::Structured,
                                zeroSurfels.size() * sizeof(SurfelDataGpu), false};
        sd.stride = sizeof(SurfelDataGpu);
        sd.preferDeviceLocal = true;
        pool = graphics::Graphics::CreateBuffer(
            sd, {zeroSurfels.data(), zeroSurfels.size() * sizeof(SurfelDataGpu)}, reason);
        if (!pool) {
            ReleaseSurfelGiResources();
            return false;
        }
    }

    // The stamp and vote planes retain their original offsets for reflection readers.
    // Four words per slot store GI statistics without changing the hot 48-byte pool.
    // One scheduling word per lane, followed by 64-lane group offsets and total.
    // 6x6 half-precision directional estimates only when guiding is enabled.
    const auto guideWords = guiding ? kSurfelGuideWords * kSurfelTotalSlots : 0u;
    const std::vector<std::uint32_t> zeroStamps(kSurfelGuideOffset + guideWords, 0u);
    graphics::BufferDesc stampDesc{graphics::BufferUsage::Structured,
                                   zeroStamps.size() * sizeof(std::uint32_t), false};
    stampDesc.stride = sizeof(std::uint32_t);
    stampDesc.preferDeviceLocal = true;
    surfelStamp_ = graphics::Graphics::CreateBuffer(
        stampDesc, {zeroStamps.data(), zeroStamps.size() * sizeof(std::uint32_t)}, reason);
    if (!surfelStamp_) {
        ReleaseSurfelGiResources();
        return false;
    }

    const SurfelAllocateParamsGpu initAlloc{};
    surfelAllocateParams_ =
        graphics::Graphics::CreateBuffer({graphics::BufferUsage::Constant, sizeof(initAlloc), true},
                                         {&initAlloc, sizeof(initAlloc)}, reason);
    surfelResolveParams_ =
        graphics::Graphics::CreateBuffer({graphics::BufferUsage::Constant, sizeof(initAlloc), true},
                                         {&initAlloc, sizeof(initAlloc)}, reason);
    surfelScheduleParams_ =
        graphics::Graphics::CreateBuffer({graphics::BufferUsage::Constant, sizeof(initAlloc), true},
                                         {&initAlloc, sizeof(initAlloc)}, reason);
    const SurfelTraceParamsGpu initTrace{};
    surfelTraceParams_ =
        graphics::Graphics::CreateBuffer({graphics::BufferUsage::Constant, sizeof(initTrace), true},
                                         {&initTrace, sizeof(initTrace)}, reason);
    const SurfelSampleParamsGpu initSample{};
    surfelSampleParams_ = graphics::Graphics::CreateBuffer(
        {graphics::BufferUsage::Constant, sizeof(initSample), true},
        {&initSample, sizeof(initSample)}, reason);
    const HybridSvgfTemporalParamsGpu initGiTemp{};
    giSvgfTemporalParams_ = graphics::Graphics::CreateBuffer(
        {graphics::BufferUsage::Constant, sizeof(initGiTemp), true},
        {&initGiTemp, sizeof(initGiTemp)}, reason);
    if (!surfelAllocateParams_ || !surfelResolveParams_ || !surfelScheduleParams_ ||
        !surfelTraceParams_ || !surfelSampleParams_ || !giSvgfTemporalParams_) {
        ReleaseSurfelGiResources();
        return false;
    }

    const HybridSvgfAtrousParamsGpu initAtrous{};
    for (auto& buf : giSvgfAtrousParams_) {
        buf = graphics::Graphics::CreateBuffer(
            {graphics::BufferUsage::Constant, sizeof(initAtrous), true},
            {&initAtrous, sizeof(initAtrous)}, reason);
        if (!buf) {
            ReleaseSurfelGiResources();
            return false;
        }
    }

    const std::vector<HybridGiHistoryGpu> zeroGiHist(static_cast<std::size_t>(pixels));
    for (auto& buf : giHistoryBuffers_) {
        graphics::BufferDesc hd{graphics::BufferUsage::Structured,
                                zeroGiHist.size() * sizeof(HybridGiHistoryGpu), false};
        hd.stride = sizeof(HybridGiHistoryGpu);
        hd.preferDeviceLocal = true;
        buf = graphics::Graphics::CreateBuffer(
            hd, {zeroGiHist.data(), zeroGiHist.size() * sizeof(HybridGiHistoryGpu)}, reason);
        if (!buf) {
            ReleaseSurfelGiResources();
            return false;
        }
    }

    const graphics::ComputeTextureDesc traceDesc{traceW, traceH,
                                                 graphics::GraphicsFormat::Rgba16Float};
    const graphics::ComputeTextureDesc fullDesc{width, height,
                                                graphics::GraphicsFormat::Rgba16Float};
    for (auto* tex : {&rawSurfelGi_, &giAtrousPing_[0], &giAtrousPing_[1]}) {
        *tex = graphics::Graphics::CreateComputeTexture(traceDesc, reason);
        if (!*tex) {
            ReleaseSurfelGiResources();
            return false;
        }
    }
    outputGi_ = graphics::Graphics::CreateComputeTexture(fullDesc, reason);
    if (!outputGi_) {
        ReleaseSurfelGiResources();
        return false;
    }

    giWidth_ = width;
    giHeight_ = height;
    giTraceWidth_ = traceW;
    giTraceHeight_ = traceH;
    giHalfRes_ = halfRes;
    giGuiding_ = guiding;
    hasGiHistory_ = false;
    hasSurfelCache_ = false;
    surfelsFrozen_ = false;
    return true;
}

bool RayHybridRtResources::CreateSpecularInputs(std::string& reason) {
    const SsrPtParamsGpu initSsr{};
    ssrPtParams_ =
        graphics::Graphics::CreateBuffer({graphics::BufferUsage::Constant, sizeof(initSsr), true},
                                         {&initSsr, sizeof(initSsr)}, reason);
    if (!ssrPtParams_)
        return false;
    // 1-element dummy SurfelGI buffers bound when SurfelGI is disabled.
    const SurfelDataGpu dummySurfel{};
    graphics::BufferDesc dsd{graphics::BufferUsage::Structured, sizeof(dummySurfel), false};
    dsd.stride = sizeof(SurfelDataGpu);
    dummySurfelPool_ =
        graphics::Graphics::CreateBuffer(dsd, {&dummySurfel, sizeof(dummySurfel)}, reason);
    const std::uint32_t dummyStamp = 0u;
    graphics::BufferDesc dst{graphics::BufferUsage::Structured, sizeof(dummyStamp), false};
    dst.stride = sizeof(std::uint32_t);
    dummySurfelStamp_ =
        graphics::Graphics::CreateBuffer(dst, {&dummyStamp, sizeof(dummyStamp)}, reason);
    return dummySurfelPool_ && dummySurfelStamp_;
}

bool RayHybridRtResources::EnsureGlassResources(std::uint32_t width, std::uint32_t height,
                                                std::string& reason) {
    if (!HasGeometry() || !width || !height) {
        reason = "hybrid_glass_requires_trace_resources";
        return false;
    }
    // When reflections are disabled, skip SSR programs, history buffers and
    // the wavelet chain. Glass only needs the shared tracing inputs.
    if (reflWidth_ != width || reflHeight_ != height || ssrPtProgramIsRayQuery_ != usesRayQuery_) {
        ReleaseSsrPtResources();
        if (!CreateSpecularInputs(reason)) {
            ReleaseSsrPtResources();
            return false;
        }
        reflWidth_ = reflTraceWidth_ = width;
        reflHeight_ = reflTraceHeight_ = height;
        ssrPtProgramIsRayQuery_ = usesRayQuery_;
    }
    if (!glassProgram_)
        glassProgram_ = CreateSsrPtProgram(usesRayQuery_, reason, true);
    if (!glassProgram_)
        return false;
    if (!glassHistory_)
        glassHistory_ = std::make_unique<SpecularHistory>();
    for (auto& image : glassHistory_->images) {
        if (!image)
            image = graphics::Graphics::CreateComputeTexture(
                {reflWidth_, reflHeight_, graphics::GraphicsFormat::Rgba16Float}, reason);
        if (!image)
            return false;
    }
    return true;
}

bool RayHybridRtResources::EnsureSsrPtResources(std::uint32_t width, std::uint32_t height,
                                                std::string& reason, bool halfRes) {
    reason.clear();
    const std::uint32_t traceW = halfRes ? (std::max)(1u, (width + 1u) / 2u) : width;
    const std::uint32_t traceH = halfRes ? (std::max)(1u, (height + 1u) / 2u) : height;
    const std::uint64_t pixels = std::uint64_t(traceW) * traceH;
    constexpr std::uint64_t kMaxStorageBytes = 128ull * 1024ull * 1024ull;
    if (!width || !height || !pixels || pixels > kMaxStorageBytes / sizeof(HybridReflHistoryGpu)) {
        reason = "hybrid_ssr_pt_invalid_extent";
        return false;
    }
    if (reflWidth_ == width && reflHeight_ == height && reflHalfRes_ == halfRes && rawReflection_ &&
        OutputReflectionTexture() && dummySurfelPool_ && dummySurfelStamp_ &&
        EnsureSsrPtPrograms(reason)) {
        return true;
    }

    ReleaseSsrPtResources();
    if (!EnsureSsrPtPrograms(reason) || !CreateSpecularInputs(reason)) {
        ReleaseSsrPtResources();
        return false;
    }

    const ReflSvgfTemporalParamsGpu initTemp{};
    reflSvgfTemporalParams_ =
        graphics::Graphics::CreateBuffer({graphics::BufferUsage::Constant, sizeof(initTemp), true},
                                         {&initTemp, sizeof(initTemp)}, reason);
    if (!reflSvgfTemporalParams_) {
        ReleaseSsrPtResources();
        return false;
    }

    const HybridSvgfAtrousParamsGpu initAtrous{};
    for (auto& buf : reflSvgfAtrousParams_) {
        buf = graphics::Graphics::CreateBuffer(
            {graphics::BufferUsage::Constant, sizeof(initAtrous), true},
            {&initAtrous, sizeof(initAtrous)}, reason);
        if (!buf) {
            ReleaseSsrPtResources();
            return false;
        }
    }

    const std::vector<HybridReflHistoryGpu> zeroReflHist(static_cast<std::size_t>(pixels));
    for (auto& buf : reflHistoryBuffers_) {
        graphics::BufferDesc hd{graphics::BufferUsage::Structured,
                                zeroReflHist.size() * sizeof(HybridReflHistoryGpu), false};
        hd.stride = sizeof(HybridReflHistoryGpu);
        hd.preferDeviceLocal = true;
        buf = graphics::Graphics::CreateBuffer(
            hd, {zeroReflHist.data(), zeroReflHist.size() * sizeof(HybridReflHistoryGpu)}, reason);
        if (!buf) {
            ReleaseSsrPtResources();
            return false;
        }
    }

    const graphics::ComputeTextureDesc traceDesc{traceW, traceH,
                                                 graphics::GraphicsFormat::Rgba16Float};
    const graphics::ComputeTextureDesc fullDesc{width, height,
                                                graphics::GraphicsFormat::Rgba16Float};
    for (auto* tex : {&rawReflection_, &reflAtrousPing_[0], &reflAtrousPing_[1]}) {
        const auto& desc = tex == &rawReflection_ ? fullDesc : traceDesc;
        *tex = graphics::Graphics::CreateComputeTexture(desc, reason);
        if (!*tex) {
            ReleaseSsrPtResources();
            return false;
        }
    }
    if (halfRes) {
        mirrorHistory_ = std::make_unique<SpecularHistory>();
        for (auto& image : mirrorHistory_->images) {
            image = graphics::Graphics::CreateComputeTexture(fullDesc, reason);
            if (!image) {
                ReleaseSsrPtResources();
                return false;
            }
        }
    } else {
        outputReflection_ = graphics::Graphics::CreateComputeTexture(fullDesc, reason);
    }
    if (!OutputReflectionTexture()) {
        ReleaseSsrPtResources();
        return false;
    }

    reflWidth_ = width;
    reflHeight_ = height;
    reflTraceWidth_ = traceW;
    reflTraceHeight_ = traceH;
    reflHalfRes_ = halfRes;
    hasReflHistory_ = false;
    return true;
}

bool RayHybridRtResources::Build(const RayPTMesh& mesh, std::uint32_t width, std::uint32_t height,
                                 std::string& reason, RayPTTraversal traversal,
                                 const std::vector<RayPTMaterial>* materials) {
    if (!BuildGeometry(mesh, reason, traversal, materials))
        return false;
    return EnsureRenderTargets(width, height, reason);
}

bool RayHybridRtResources::UpdateParams(const RaySceneInputs& scene, bool traceShadows,
                                        bool traceAo, std::string& reason, bool allowHistory,
                                        bool hasMotionVectors, bool hasGlassMask) {
    shadowAoPrepared_ = false;
    if (!Valid() || scene.width != width_ || scene.height != height_) {
        reason = "hybrid_rt_resources_not_ready";
        return false;
    }

    const graphics::Matrix4x4 view = scene.camera.view;
    const graphics::Matrix4x4 viewInv =
        IsZeroMatrix(scene.camera.viewInverse) ? RayInverseRigid(view) : scene.camera.viewInverse;
    const graphics::Matrix4x4 currViewProj = RayMultiplyMatrix(view, scene.camera.proj);
    const auto sunDirW = RayNormalize3(scene.config.sunDirection);

    HybridShadowAoParamsGpu pShadow{};
    CopyRow(pShadow.viewInvRow0, viewInv, 0);
    CopyRow(pShadow.viewInvRow1, viewInv, 1);
    CopyRow(pShadow.viewInvRow2, viewInv, 2);
    CopyRow(pShadow.viewInvRow3, viewInv, 3);
    CopyRow(pShadow.viewRow0, view, 0);
    CopyRow(pShadow.viewRow1, view, 1);
    CopyRow(pShadow.viewRow2, view, 2);
    pShadow.sunDirRadius[0] = sunDirW[0];
    pShadow.sunDirRadius[1] = sunDirW[1];
    pShadow.sunDirRadius[2] = sunDirW[2];
    pShadow.sunDirRadius[3] = std::clamp(scene.config.hybridSunAngularRadius, 0.0f, 0.25f);
    pShadow.cameraAo[0] = scene.camera.tanHalfFovX;
    pShadow.cameraAo[1] = scene.camera.tanHalfFovY;
    pShadow.cameraAo[2] = std::clamp(scene.config.hybridRtaoRadius, 0.05f, 100.0f);
    pShadow.cameraAo[3] = std::clamp(scene.config.hybridRtaoBias, 0.0005f, 1.0f);
    pShadow.aoScale[0] = std::clamp(scene.config.hybridRtaoIntensity, 0.05f, 4.0f);
    pShadow.aoScale[1] = float(std::clamp(scene.config.hybridShadowSamples, 1u, 16u));
    pShadow.aoScale[2] = float(std::clamp(scene.config.hybridRtaoSamples, 1u, 32u));
    pShadow.aoScale[3] = hasGlassMask ? 1.f : 0.f;
    pShadow.dimsFlags[0] = traceWidth_;
    pShadow.dimsFlags[1] = traceHeight_;
    pShadow.dimsFlags[2] = frameIndex_;
    pShadow.dimsFlags[3] = (traceShadows ? 1u : 0u) | (traceAo ? 2u : 0u);
    pShadow.bvhInfo[0] = bvhNodeCount_;
    pShadow.bvhInfo[1] = bvhTriangleOffset_;
    pShadow.bvhInfo[2] = (std::max)(materialCount_, 1u);
    // Chroma is kept separate from scalar SVGF moments and the bent AO normal.
    const bool glassLight = traceShadows && hasGlass_;
    focusSunlight_ = glassLight && scene.config.sunIntensity > 0.f;
    pShadow.bvhInfo[3] = (glassLight ? 1u : 0u) | (focusSunlight_ ? 2u : 0u);
    if (focusSunlight_ && !glassClearParams_) {
        // The trace dimensions remain fixed for the lifetime of these targets.
        HybridShadowAoParamsGpu clear{};
        clear.dimsFlags[0] = traceWidth_;
        clear.dimsFlags[1] = traceHeight_;
        clear.dimsFlags[3] = 4u;
        glassClearParams_ =
            graphics::Graphics::CreateBuffer({graphics::BufferUsage::Constant, sizeof(clear), true},
                                             {&clear, sizeof(clear)}, reason);
        if (!glassClearParams_)
            return false;
    }
    // Two uint2 records per raw pixel, plus two disjoint FP16 RGBA history
    // planes only when focusing. At most 32 B/pixel, like the SVGF history.
    const std::size_t count =
        glassLight ? std::size_t(traceWidth_) * traceHeight_ * (focusSunlight_ ? 4u : 2u) : 1u;
    if (count > glassLightCapacity_) {
        graphics::BufferDesc desc{graphics::BufferUsage::Structured, count * 8u, false};
        desc.stride = 8;
        desc.preferDeviceLocal = true;
        auto buffer = graphics::Graphics::CreateBuffer(desc, {}, reason);
        if (!buffer)
            return false;
        if (glassLight_)
            graphics::Graphics::Destroy(glassLight_);
        glassLight_ = buffer;
        glassLightCapacity_ = count;
        hasFocusHistory_ = false;
    }
    pShadow.atlasInfo[0] = atlasWidth_;
    pShadow.atlasInfo[1] = atlasHeight_;
    pShadow.atlasInfo[2] = atlasEnabled_ ? 1u : 0u;
    pShadow.atlasInfo[3] = hasAlphaCutout_ ? 1u : 0u;
    if (!graphics::Graphics::WriteBuffer(shadowAoParams_, {&pShadow, sizeof(pShadow)}, reason))
        return false;

    const bool useSvgf = scene.config.hybridSvgf;
    const bool reuseHistory = useSvgf && allowHistory && hasHistory_;
    const graphics::Matrix4x4 prevV = reuseHistory ? prevView_ : view;
    const graphics::Matrix4x4 prevVP = reuseHistory ? prevViewProj_ : currViewProj;

    HybridSvgfTemporalParamsGpu pTemp{};
    CopyRow(pTemp.viewInvRow0, viewInv, 0);
    CopyRow(pTemp.viewInvRow1, viewInv, 1);
    CopyRow(pTemp.viewInvRow2, viewInv, 2);
    CopyRow(pTemp.viewInvRow3, viewInv, 3);
    CopyRow(pTemp.prevViewRow0, prevV, 0);
    CopyRow(pTemp.prevViewRow1, prevV, 1);
    CopyRow(pTemp.prevViewRow2, prevV, 2);
    CopyRow(pTemp.prevViewRow3, prevV, 3);
    CopyRow(pTemp.prevViewProjRow0, prevVP, 0);
    CopyRow(pTemp.prevViewProjRow1, prevVP, 1);
    CopyRow(pTemp.prevViewProjRow2, prevVP, 2);
    CopyRow(pTemp.prevViewProjRow3, prevVP, 3);
    pTemp.cameraParams[0] = scene.camera.tanHalfFovX;
    pTemp.cameraParams[1] = scene.camera.tanHalfFovY;
    pTemp.cameraParams[2] = std::clamp(scene.config.svgfDepthRel, 0.01f, 0.25f);
    pTemp.cameraParams[3] = std::clamp(scene.config.svgfNormalDot, 0.5f, 0.999f);
    pTemp.temporalParams[0] = float(std::clamp(scene.config.hybridSvgfMaxHistory, 1u, 64u));
    pTemp.temporalParams[1] = std::clamp(scene.config.hybridSvgfTemporalAlpha, 0.01f, 1.0f);
    pTemp.temporalParams[2] = pShadow.aoScale[2];
    const bool softSun = traceShadows && pShadow.sunDirRadius[3] > 1e-5f;
    pTemp.temporalParams[3] = softSun ? pShadow.aoScale[1] : 0.f;
    pTemp.dimsFlags[0] = traceWidth_;
    pTemp.dimsFlags[1] = traceHeight_;
    pTemp.dimsFlags[2] = reuseHistory ? 1u : 0u;
    pendingSun_ = {sunDirW[0], sunDirW[1], sunDirW[2], pShadow.sunDirRadius[3]};
    const bool reuseFocus =
        focusSunlight_ && reuseHistory && hasFocusHistory_ && pendingSun_ == previousSun_;
    pTemp.dimsFlags[3] = (useSvgf ? 0u : 1u) | (hasMotionVectors ? 2u : 0u) |
                         (focusSunlight_ ? 4u : 0u) | (historyIndex_ << 3u) |
                         (reuseFocus ? 16u : 0u);
    if (!graphics::Graphics::WriteBuffer(svgfTemporalParams_, {&pTemp, sizeof(pTemp)}, reason))
        return false;

    const std::uint32_t iterations =
        useSvgf ? std::clamp(scene.config.hybridSvgfAtrousIterations, 1u, kMaxAtrousIterations)
                : 1u;
    activeAtrousIterations_ = iterations;
    for (std::uint32_t iter = 0; iter < iterations; ++iter) {
        const bool isFinal = (iter + 1u == iterations);
        const bool upsample = isFinal && halfRes_;
        HybridSvgfAtrousParamsGpu pAtrous{};
        pAtrous.dimsStep[0] = upsample ? width_ : traceWidth_;
        pAtrous.dimsStep[1] = upsample ? height_ : traceHeight_;
        pAtrous.dimsStep[2] = useSvgf ? (1u << iter) : 0u;
        pAtrous.dimsStep[3] =
            isFinal ? (1u | (pShadow.bvhInfo[3] << 1u) | (historyIndex_ << 3u)) : 0u;
        pAtrous.phiParams[0] = std::clamp(scene.config.hybridSvgfPhiColor, 0.1f, 64.0f);
        pAtrous.phiParams[1] = std::clamp(scene.config.hybridSvgfPhiNormal, 1.0f, 256.0f);
        pAtrous.phiParams[2] = std::clamp(scene.config.hybridSvgfPhiDepth, 0.05f, 32.0f);
        pAtrous.phiParams[3] = upsample ? 2.0f : (softSun ? 1.0f : 0.0f);
        if (!graphics::Graphics::WriteBuffer(svgfAtrousParams_[iter], {&pAtrous, sizeof(pAtrous)},
                                             reason))
            return false;
    }

    pendingView_ = view;
    pendingViewProj_ = currViewProj;
    shadowAoPrepared_ = true;
    reason.clear();
    return true;
}

bool RayHybridRtResources::GiLighting::ChangedFrom(const GiLighting& previous) const {
    // Ignore camera motion and numerical jitter. Local changes below these
    // thresholds are handled by the per-surfel innovation test.
    const auto changed = [](const auto& a, const auto& b, float floor, float relative) {
        for (std::size_t i = 0; i < a.size(); ++i)
            if (std::abs(a[i] - b[i]) >
                floor + relative * (std::max)(std::abs(a[i]), std::abs(b[i])))
                return true;
        return false;
    };
    if (sky != previous.sky || std::abs(skyRotation - previous.skyRotation) > 0.12f ||
        std::abs(skyScale - previous.skyScale) > 0.02f + 0.25f * previous.skyScale ||
        changed(sun, previous.sun, .02f, .25f) ||
        changed(direction, previous.direction, .12f, 0.f) ||
        changed(zenith, previous.zenith, .02f, .25f) ||
        changed(horizon, previous.horizon, .02f, .25f) ||
        changed(ground, previous.ground, .02f, .25f))
        return true;
    for (std::size_t i = 0; i < lights.size(); ++i) {
        for (std::size_t j = 0; j < lights[i].size(); ++j) {
            const float a = lights[i][j], b = previous.lights[i][j];
            // A translation is measured in world units, independent of the origin.
            const float tolerance =
                j < 3 ? .25f : .02f + .25f * (std::max)(std::abs(a), std::abs(b));
            if (std::abs(a - b) > tolerance)
                return true;
        }
    }
    return false;
}

bool RayHybridRtResources::UpdateSurfelGiParams(const RaySceneInputs& scene, std::string& reason,
                                                bool allowHistory, bool hasMotionVectors,
                                                bool hasGlassMask) {
    surfelGiPrepared_ = false;
    if (!SurfelGiValid() || scene.width != giWidth_ || scene.height != giHeight_) {
        reason = "hybrid_surfel_gi_not_ready";
        return false;
    }

    const graphics::Matrix4x4 view = scene.camera.view;
    const graphics::Matrix4x4 viewInv =
        IsZeroMatrix(scene.camera.viewInverse) ? RayInverseRigid(view) : scene.camera.viewInverse;
    const graphics::Matrix4x4 currViewProj = RayMultiplyMatrix(view, scene.camera.proj);
    const auto sunDirW = RayNormalize3(scene.config.sunDirection);
    const float cellSize = std::clamp(scene.config.hybridSurfelCellSize, 0.05f, 8.0f);

    SurfelAllocateParamsGpu pAlloc{};
    CopyRow(pAlloc.viewInvRow0, viewInv, 0);
    CopyRow(pAlloc.viewInvRow1, viewInv, 1);
    CopyRow(pAlloc.viewInvRow2, viewInv, 2);
    CopyRow(pAlloc.viewInvRow3, viewInv, 3);
    pAlloc.camPosCellSize[0] = viewInv.m[12];
    pAlloc.camPosCellSize[1] = viewInv.m[13];
    pAlloc.camPosCellSize[2] = viewInv.m[14];
    pAlloc.camPosCellSize[3] = cellSize;
    pAlloc.cameraFov[0] = scene.camera.tanHalfFovX;
    pAlloc.cameraFov[1] = scene.camera.tanHalfFovY;
    pAlloc.cameraFov[2] = SurfelCascadeStart(cellSize, scene.camera.tanHalfFovY, scene.height);
    pAlloc.cameraFov[3] = hasGlassMask && hasGlass_ && emitterTriangleCount_ ? 1.f : 0.f;
    pAlloc.dimsFrame[0] = giWidth_;
    pAlloc.dimsFrame[1] = giHeight_;
    // A cold or invalidated cache gets one population frame before freezing.
    surfelsFrozen_ = scene.config.freezeSurfels && hasSurfelCache_;
    pAlloc.dimsFrame[2] = surfelFrameStamp_;
    static_assert(kSurfelTileSize == 4 && kGroupSize == 8,
                  "Surfel allocation uses four 4x4 tiles per 8x8 group");
    pAlloc.dimsFrame[3] = kSurfelTileSize;
    const auto baseRays = std::clamp(scene.config.hybridSurfelRaysPerSurfel, 1u, 32u);
    const auto slices = std::clamp(scene.config.hybridSurfelTimeSlice, 1u, 8u);
    const auto maxHistory = std::clamp(scene.config.hybridSvgfMaxHistory, 1u, 64u);
    const auto warmup = (std::min)(maxHistory, emitterTriangleCount_ && slices > 1u ? 4u : 2u);
    pAlloc.sampling[0] = baseRays;
    pAlloc.sampling[1] = slices;
    pAlloc.sampling[2] = warmup;
    pAlloc.sampling[3] = giGuiding_ ? 1u : 0u;
    SurfelTraceParamsGpu pTrace{};
    pTrace.camPosCellSize[0] = viewInv.m[12];
    pTrace.camPosCellSize[1] = viewInv.m[13];
    pTrace.camPosCellSize[2] = viewInv.m[14];
    pTrace.camPosCellSize[3] = cellSize;
    pTrace.sunDirIntensity[0] = sunDirW[0];
    pTrace.sunDirIntensity[1] = sunDirW[1];
    pTrace.sunDirIntensity[2] = sunDirW[2];
    pTrace.sunDirIntensity[3] = (std::max)(scene.config.sunIntensity, 0.0f);
    pTrace.sunColorBounce[0] = scene.config.sunColor[0];
    pTrace.sunColorBounce[1] = scene.config.sunColor[1];
    pTrace.sunColorBounce[2] = scene.config.sunColor[2];
    pTrace.sunColorBounce[3] = 0.95f;
    const auto sky = scene.config.LightingSkyColors();
    for (int i = 0; i < 3; ++i) {
        pTrace.skyZenithIbl[i] = sky[0][i];
        pTrace.skyHorizonMax[i] = sky[1][i];
        pTrace.skyGroundBias[i] = sky[2][i];
    }
    pTrace.skyZenithIbl[3] = (std::max)(scene.config.iblIntensity, 0.0f);
    pTrace.skyHorizonMax[3] = std::clamp(scene.config.hybridSurfelMaxRadiance, 1.0f, 100.0f);
    pTrace.skyGroundBias[3] = std::clamp(scene.config.hybridRtaoBias, 0.001f, 0.5f);
    pTrace.frameRayCounts[0] = surfelFrameStamp_;
    pTrace.frameRayCounts[1] = baseRays;
    pTrace.frameRayCounts[2] = maxHistory;
    pTrace.frameRayCounts[3] = (std::max)(materialCount_, 1u);
    pTrace.bvhInfo[0] = bvhNodeCount_;
    pTrace.bvhInfo[1] = bvhTriangleOffset_;
    pTrace.bvhInfo[2] = triangleCount_;
    pTrace.bvhInfo[3] = emitterTriangleCount_;
    pTrace.atlasInfo[0] = atlasWidth_;
    pTrace.atlasInfo[1] = atlasHeight_;
    pTrace.atlasInfo[2] = atlasEnabled_ ? 1u : 0u;
    pTrace.atlasInfo[3] = hasAlphaCutout_ ? 1u : 0u;
    pTrace.skyboxInfo[0] = scene.skyboxTexture ? (std::max)(scene.skyboxMaxRange, 0.0f) : 0.0f;
    pTrace.skyLayout[0] = scene.skyboxSourceHeight;
    const auto budget = scene.config.hybridSurfelRayBudget;
    pTrace.skyLayout[1] = budget ? (std::min)(budget, 32u * kSurfelTotalSlots)
                                 : kSurfelTotalSlots * baseRays / slices;
    pTrace.skyLayout[2] = pAlloc.sampling[3];
    pTrace.skyLayout[3] = warmup;
    pTrace.skyboxInfo[1] = scene.config.skyboxRotation;
    pTrace.skyboxInfo[3] = pAlloc.cameraFov[2];
    pTrace.skyboxInfo[2] = scene.config.SkyboxRadianceScale();
    FillHybridAnalyticLights(scene, pTrace.lightMeta, pTrace.lightPosRange, pTrace.lightColorType,
                             pTrace.lightDirOuter, pTrace.lightAux);
    GiLighting lighting{};
    for (int i = 0; i < 3; ++i) {
        lighting.sun[i] = pTrace.sunColorBounce[i] * pTrace.sunDirIntensity[3];
        lighting.direction[i] = pTrace.sunDirIntensity[3] > 0.f ? sunDirW[i] : 0.f;
        lighting.zenith[i] = sky[0][i] * pTrace.skyZenithIbl[3];
        lighting.horizon[i] = sky[1][i] * pTrace.skyZenithIbl[3];
        lighting.ground[i] = sky[2][i] * pTrace.skyZenithIbl[3];
    }
    lighting.sky = scene.skyboxTexture.value;
    if (lighting.sky) {
        lighting.skyRotation = pTrace.skyboxInfo[1];
        lighting.skyScale = pTrace.skyboxInfo[2];
    }
    for (std::uint32_t i = 0; i < pTrace.lightMeta[0]; ++i) {
        auto& dst = lighting.lights[i];
        std::copy_n(pTrace.lightPosRange[i], 4, dst.begin());
        std::copy_n(pTrace.lightColorType[i], 4, dst.begin() + 4);
        std::copy_n(pTrace.lightDirOuter[i], 4, dst.begin() + 8);
        std::copy_n(pTrace.lightAux[i], 4, dst.begin() + 12);
    }
    const bool relight = hasSurfelCache_ && !surfelsFrozen_ && lighting.ChangedFrom(giLighting_);
    pendingGiLighting_ = (hasSurfelCache_ && !relight) ? giLighting_ : lighting;
    if (relight)
        pAlloc.sampling[3] |= 2u;
    if (!graphics::Graphics::WriteBuffer(surfelAllocateParams_, {&pAlloc, sizeof(pAlloc)}, reason))
        return false;
    pAlloc.dimsFrame[3] = 0; // Resolve one vote per pool slot instead of one candidate per tile.
    if (!graphics::Graphics::WriteBuffer(surfelResolveParams_, {&pAlloc, sizeof(pAlloc)}, reason))
        return false;

    pAlloc.dimsFrame[3] = 1; // Scan the resolved groups in one workgroup.
    if (!graphics::Graphics::WriteBuffer(surfelScheduleParams_, {&pAlloc, sizeof(pAlloc)}, reason))
        return false;

    pTrace.lightMeta[1] = slices;
    pTrace.lightMeta[2] = !relight && hasGiHistory_ && frameIndex_ >= 1u ? 1u : 0u;
    pTrace.lightMeta[3] = hasGlass_ ? 1u : 0u;
    if (!graphics::Graphics::WriteBuffer(surfelTraceParams_, {&pTrace, sizeof(pTrace)}, reason))
        return false;

    SurfelSampleParamsGpu pSample{};
    CopyRow(pSample.viewInvRow0, viewInv, 0);
    CopyRow(pSample.viewInvRow1, viewInv, 1);
    CopyRow(pSample.viewInvRow2, viewInv, 2);
    CopyRow(pSample.viewInvRow3, viewInv, 3);
    pSample.camPosCellSize[0] = viewInv.m[12];
    pSample.camPosCellSize[1] = viewInv.m[13];
    pSample.camPosCellSize[2] = viewInv.m[14];
    pSample.camPosCellSize[3] = cellSize;
    pSample.cameraFov[0] = scene.camera.tanHalfFovX;
    pSample.cameraFov[1] = scene.camera.tanHalfFovY;
    pSample.cameraFov[2] = pAlloc.cameraFov[2];
    pSample.cameraFov[3] = pAlloc.cameraFov[3];
    pSample.dimsFrame[0] = giTraceWidth_;
    pSample.dimsFrame[1] = giTraceHeight_;
    pSample.dimsFrame[2] = surfelFrameStamp_ - (surfelsFrozen_ ? 1u : 0u);
    if (!graphics::Graphics::WriteBuffer(surfelSampleParams_, {&pSample, sizeof(pSample)}, reason))
        return false;

    if (scene.config.surfelDebug != SurfelDebugView::Off) {
        pSample.dimsFrame[3] = static_cast<std::uint32_t>(scene.config.surfelDebug);
        if (IsFullResolutionSurfelView(scene.config.surfelDebug)) {
            // Use the full G-buffer for disk, coverage and resolved GI views.
            pSample.dimsFrame[0] = giWidth_;
            pSample.dimsFrame[1] = giHeight_;
            if (!surfelFullDebug_)
                surfelFullDebug_ = graphics::Graphics::CreateComputeTexture(
                    {giWidth_, giHeight_, graphics::GraphicsFormat::Rgba16Float}, reason);
            if (!surfelFullDebug_)
                return false;
        }
        if (!surfelDebugParams_)
            surfelDebugParams_ = graphics::Graphics::CreateBuffer(
                {graphics::BufferUsage::Constant, sizeof(pSample), true},
                {&pSample, sizeof(pSample)}, reason);
        else if (!graphics::Graphics::WriteBuffer(surfelDebugParams_, {&pSample, sizeof(pSample)},
                                                  reason))
            return false;
        if (!surfelDebugParams_)
            return false;
    }

    const bool useSvgf = scene.config.hybridSvgf;
    const bool reuseHistory = useSvgf && allowHistory && hasGiHistory_ && !relight;
    const graphics::Matrix4x4 prevV = reuseHistory ? prevView_ : view;
    const graphics::Matrix4x4 prevVP = reuseHistory ? prevViewProj_ : currViewProj;

    HybridSvgfTemporalParamsGpu pGiTemp{};
    CopyRow(pGiTemp.viewInvRow0, viewInv, 0);
    CopyRow(pGiTemp.viewInvRow1, viewInv, 1);
    CopyRow(pGiTemp.viewInvRow2, viewInv, 2);
    CopyRow(pGiTemp.viewInvRow3, viewInv, 3);
    CopyRow(pGiTemp.prevViewRow0, prevV, 0);
    CopyRow(pGiTemp.prevViewRow1, prevV, 1);
    CopyRow(pGiTemp.prevViewRow2, prevV, 2);
    CopyRow(pGiTemp.prevViewRow3, prevV, 3);
    CopyRow(pGiTemp.prevViewProjRow0, prevVP, 0);
    CopyRow(pGiTemp.prevViewProjRow1, prevVP, 1);
    CopyRow(pGiTemp.prevViewProjRow2, prevVP, 2);
    CopyRow(pGiTemp.prevViewProjRow3, prevVP, 3);
    pGiTemp.cameraParams[0] = scene.camera.tanHalfFovX;
    pGiTemp.cameraParams[1] = scene.camera.tanHalfFovY;
    pGiTemp.cameraParams[2] = std::clamp(scene.config.svgfDepthRel, 0.01f, 0.25f);
    pGiTemp.cameraParams[3] = std::clamp(scene.config.svgfNormalDot, 0.5f, 0.999f);
    pGiTemp.temporalParams[0] = float(std::clamp(scene.config.hybridSvgfMaxHistory, 1u, 64u));
    pGiTemp.temporalParams[1] = std::clamp(scene.config.hybridSvgfTemporalAlpha, 0.01f, 1.0f);
    pGiTemp.temporalParams[2] = float(pTrace.lightMeta[1]);
    pGiTemp.dimsFlags[0] = giTraceWidth_;
    pGiTemp.dimsFlags[1] = giTraceHeight_;
    pGiTemp.dimsFlags[2] = reuseHistory ? 1u : 0u;
    pGiTemp.dimsFlags[3] = (useSvgf ? 0u : 1u) | (hasMotionVectors ? 2u : 0u);
    if (!graphics::Graphics::WriteBuffer(giSvgfTemporalParams_, {&pGiTemp, sizeof(pGiTemp)},
                                         reason))
        return false;

    // At half resolution the last dispatch is an upsample, not a filter.
    // Reserve it separately and cover an extra scale for low-frequency GI noise.
    const auto scales =
        std::clamp(scene.config.hybridSvgfAtrousIterations, 1u, kMaxAtrousIterations);
    const auto iterations =
        useSvgf ? std::min(scales + (giHalfRes_ ? 2u : 0u), kMaxAtrousIterations) : 1u;
    activeGiAtrousIterations_ = iterations;
    for (std::uint32_t iter = 0; iter < iterations; ++iter) {
        const bool isFinal = (iter + 1u == iterations);
        const bool upsample = isFinal && giHalfRes_;
        HybridSvgfAtrousParamsGpu pAtrous{};
        pAtrous.dimsStep[0] = upsample ? giWidth_ : giTraceWidth_;
        pAtrous.dimsStep[1] = upsample ? giHeight_ : giTraceHeight_;
        pAtrous.dimsStep[2] = useSvgf ? (1u << iter) : 0u;
        pAtrous.dimsStep[3] = isFinal ? 1u : 0u;
        pAtrous.phiParams[0] = std::clamp(scene.config.hybridSvgfPhiColor, 0.1f, 64.0f);
        pAtrous.phiParams[1] = std::clamp(scene.config.hybridSvgfPhiNormal, 1.0f, 256.0f);
        pAtrous.phiParams[2] = std::clamp(scene.config.hybridSvgfPhiDepth, 0.05f, 32.0f);
        pAtrous.phiParams[3] = upsample ? 2.0f : 1.0f;
        if (!graphics::Graphics::WriteBuffer(giSvgfAtrousParams_[iter], {&pAtrous, sizeof(pAtrous)},
                                             reason))
            return false;
    }

    pendingView_ = view;
    pendingViewProj_ = currViewProj;
    surfelGiPrepared_ = true;
    reason.clear();
    return true;
}

bool RayHybridRtResources::UpdateSsrPtParams(const RaySceneInputs& scene, bool useSurfelGi,
                                             std::string& reason, bool allowHistory,
                                             bool hasMotionVectors, bool glassOnly,
                                             bool traceGlass) {
    reflPrepared_ = false;
    if (glassHistory_)
        glassHistory_->prepared = false;
    if (mirrorHistory_)
        mirrorHistory_->prepared = false;
    const bool ready = glassOnly
                           ? (HasGeometry() && glassProgram_ && GlassTexture() && ssrPtParams_)
                           : SsrPtValid();
    if (!ready || scene.width != reflWidth_ || scene.height != reflHeight_) {
        reason = "hybrid_ssr_pt_not_ready";
        return false;
    }

    const graphics::Matrix4x4 view = scene.camera.view;
    const graphics::Matrix4x4 viewInv =
        IsZeroMatrix(scene.camera.viewInverse) ? RayInverseRigid(view) : scene.camera.viewInverse;
    const graphics::Matrix4x4 currViewProj = RayMultiplyMatrix(view, scene.camera.proj);
    const auto sunDirW = RayNormalize3(scene.config.sunDirection);
    const float cellSize = std::clamp(scene.config.hybridSurfelCellSize, 0.05f, 8.0f);
    const bool surfelReady = useSurfelGi && SurfelGiValid();

    SsrPtParamsGpu pSsr{};
    CopyRow(pSsr.viewInvRow0, viewInv, 0);
    CopyRow(pSsr.viewInvRow1, viewInv, 1);
    CopyRow(pSsr.viewInvRow2, viewInv, 2);
    CopyRow(pSsr.viewInvRow3, viewInv, 3);
    pSsr.camPosCellSize[0] = viewInv.m[12];
    pSsr.camPosCellSize[1] = viewInv.m[13];
    pSsr.camPosCellSize[2] = viewInv.m[14];
    pSsr.camPosCellSize[3] = cellSize;
    pSsr.sunDirIntensity[0] = sunDirW[0];
    pSsr.sunDirIntensity[1] = sunDirW[1];
    pSsr.sunDirIntensity[2] = sunDirW[2];
    pSsr.sunDirIntensity[3] = (std::max)(scene.config.sunIntensity, 0.0f);
    pSsr.sunColorBounce[0] = scene.config.sunColor[0];
    pSsr.sunColorBounce[1] = scene.config.sunColor[1];
    pSsr.sunColorBounce[2] = scene.config.sunColor[2];
    const auto sky = scene.config.LightingSkyColors();
    for (int i = 0; i < 3; ++i) {
        pSsr.skyZenithIbl[i] = sky[0][i];
        pSsr.skyHorizonMax[i] = sky[1][i];
        pSsr.skyGroundBias[i] = sky[2][i];
    }
    pSsr.skyZenithIbl[3] = (std::max)(scene.config.iblIntensity, 0.0f);
    pSsr.skyHorizonMax[3] = std::clamp(scene.config.hybridSsrMaxRadiance, 1.0f, 1000.0f);
    pSsr.skyGroundBias[3] = std::clamp(scene.config.hybridRtaoBias, 0.001f, 0.5f);
    pSsr.cameraSsr[0] = scene.camera.tanHalfFovX;
    pSsr.cameraSsr[1] = scene.camera.tanHalfFovY;
    pSsr.cameraSsr[2] = std::clamp(scene.config.ssrMinSmoothness, 0.0f, 1.0f);
    pSsr.cameraSsr[3] = float(std::clamp(scene.config.hybridSsrPtSamples, 1u, 8u));
    pSsr.dimsFrame[0] = reflTraceWidth_;
    pSsr.dimsFrame[1] = reflTraceHeight_;
    pSsr.dimsFrame[2] = frameIndex_;
    pSsr.dimsFrame[3] = (surfelReady ? 1u : 0u) | (scene.config.enableShadows ? 2u : 0u);
    pSsr.bvhMatInfo[0] = bvhNodeCount_;
    pSsr.bvhMatInfo[1] = bvhTriangleOffset_;
    pSsr.bvhMatInfo[2] = (std::max)(materialCount_, 1u);
    pSsr.bvhMatInfo[3] = surfelFrameStamp_ - (surfelsFrozen_ ? 1u : 0u);
    pSsr.atlasInfo[0] = atlasWidth_;
    pSsr.atlasInfo[1] = atlasHeight_;
    pSsr.atlasInfo[2] = atlasEnabled_ ? 1u : 0u;
    pSsr.atlasInfo[3] = hasAlphaCutout_ ? 1u : 0u;
    pSsr.skyboxInfo[0] = scene.skyboxTexture ? (std::max)(scene.skyboxMaxRange, 0.0f) : 0.0f;
    pSsr.samplingInfo[0] = scene.skyboxSourceHeight;
    pSsr.skyboxInfo[1] = scene.config.skyboxRotation;
    pSsr.skyboxInfo[3] = SurfelCascadeStart(cellSize, scene.camera.tanHalfFovY, scene.height);
    pSsr.skyboxInfo[2] = scene.config.SkyboxRadianceScale();
    FillHybridAnalyticLights(scene, pSsr.lightMeta, pSsr.lightPosRange, pSsr.lightColorType,
                             pSsr.lightDirOuter, pSsr.lightAux);
    pSsr.lightMeta[1] = hasGlass_ ? triangleCount_ * 3u : 0u;
    pSsr.lightMeta[2] = firstNonGlassNode_;
    const bool glass = traceGlass || glassOnly;
    if (glass) {
        if (!glassHistory_ || !glassProgram_ || !glassHistory_->images[0] ||
            !glassHistory_->images[1]) {
            reason = "hybrid_glass_not_ready";
            return false;
        }
        glassHistory_->Prepare(pSsr, scene, allowHistory && scene.config.hybridSvgf);
    }
    const bool useSvgf = scene.config.hybridSvgf;
    const bool reuseHistory = useSvgf && allowHistory && hasReflHistory_;
    // Compare the scene inputs before adding either path's transient scheduling flags.
    if (mirrorHistory_ && !glassOnly) {
        mirrorHistory_->Prepare(pSsr, scene, reuseHistory);
        // Warm both histories at full rate. Interleave only the single-sample
        // half-resolution path, and only after consecutive committed frames.
        constexpr std::uint32_t warmup = 16;
        if (mirrorHistory_->reuse && mirrorHistory_->stableFrames >= warmup &&
            scene.config.hybridSvgfMaxHistory >= warmup && pSsr.cameraSsr[3] == 1.f) {
            pSsr.samplingInfo[1] = mirrorHistory_->stableFrames - warmup + 1u;
        }
    }
    if (glass && glassHistory_->reuse) {
        pSsr.dimsFrame[3] |= 4u;
        pSsr.samplingInfo[2] = glassHistory_->stableFrames;
        pSsr.samplingInfo[3] = std::clamp(scene.config.hybridSvgfMaxHistory, 1u, 64u);
    }
    if (!graphics::Graphics::WriteBuffer(ssrPtParams_, {&pSsr, sizeof(pSsr)}, reason))
        return false;
    if (glassOnly) {
        pendingView_ = view;
        pendingViewProj_ = currViewProj;
        glassHistory_->prepared = true;
        hasReflHistory_ = false;
        return true;
    }

    const graphics::Matrix4x4 prevV = reuseHistory ? prevView_ : view;
    const graphics::Matrix4x4 prevVP = reuseHistory ? prevViewProj_ : currViewProj;

    ReflSvgfTemporalParamsGpu pTemp{};
    CopyRow(pTemp.viewInvRow0, viewInv, 0);
    CopyRow(pTemp.viewInvRow1, viewInv, 1);
    CopyRow(pTemp.viewInvRow2, viewInv, 2);
    CopyRow(pTemp.viewInvRow3, viewInv, 3);
    CopyRow(pTemp.prevViewRow0, prevV, 0);
    CopyRow(pTemp.prevViewRow1, prevV, 1);
    CopyRow(pTemp.prevViewRow2, prevV, 2);
    CopyRow(pTemp.prevViewRow3, prevV, 3);
    CopyRow(pTemp.prevViewProjRow0, prevVP, 0);
    CopyRow(pTemp.prevViewProjRow1, prevVP, 1);
    CopyRow(pTemp.prevViewProjRow2, prevVP, 2);
    CopyRow(pTemp.prevViewProjRow3, prevVP, 3);
    pTemp.cameraParams[0] = scene.camera.tanHalfFovX;
    pTemp.cameraParams[1] = scene.camera.tanHalfFovY;
    pTemp.cameraParams[2] = std::clamp(scene.config.svgfDepthRel, 0.01f, 0.25f);
    pTemp.cameraParams[3] = std::clamp(scene.config.svgfNormalDot, 0.5f, 0.999f);
    pTemp.temporalParams[0] = float(std::clamp(scene.config.hybridSvgfMaxHistory, 1u, 64u));
    pTemp.temporalParams[1] = std::clamp(scene.config.hybridSvgfTemporalAlpha, 0.01f, 1.0f);
    pTemp.temporalParams[2] = viewInv.m[12];
    pTemp.temporalParams[3] = viewInv.m[13];
    pTemp.camPosZPad[0] = viewInv.m[14];
    pTemp.dimsFlags[0] = reflTraceWidth_;
    pTemp.dimsFlags[1] = reflTraceHeight_;
    pTemp.dimsFlags[2] = reuseHistory ? 1u : 0u;
    const bool interleave = pSsr.samplingInfo[1] != 0u;
    pTemp.dimsFlags[3] =
        (useSvgf ? 0u : 1u) | (hasMotionVectors ? 2u : 0u) | (interleave ? 4u : 0u);
    if (!graphics::Graphics::WriteBuffer(reflSvgfTemporalParams_, {&pTemp, sizeof(pTemp)}, reason))
        return false;

    // The half-resolution resolve only interpolates. Keep the requested
    // wavelet scales even on the one-iteration performance preset.
    const auto scales =
        std::clamp(scene.config.hybridSvgfAtrousIterations, 1u, kMaxAtrousIterations);
    const auto iterations =
        useSvgf ? std::min(scales + (reflHalfRes_ ? 1u : 0u), kMaxAtrousIterations) : 1u;
    activeReflAtrousIterations_ = iterations;
    for (std::uint32_t iter = 0; iter < iterations; ++iter) {
        const bool isFinal = (iter + 1u == iterations);
        const bool upsample = isFinal && reflHalfRes_;
        HybridSvgfAtrousParamsGpu pAtrous{};
        pAtrous.dimsStep[0] = upsample ? reflWidth_ : reflTraceWidth_;
        pAtrous.dimsStep[1] = upsample ? reflHeight_ : reflTraceHeight_;
        pAtrous.dimsStep[2] = useSvgf ? (1u << iter) : 0u;
        pAtrous.dimsStep[3] = isFinal ? 1u : 0u;
        pAtrous.phiParams[0] = std::clamp(scene.config.hybridSvgfPhiColor, 0.1f, 64.0f);
        pAtrous.phiParams[1] = std::clamp(scene.config.hybridSvgfPhiNormal, 1.0f, 256.0f);
        pAtrous.phiParams[2] = std::clamp(scene.config.hybridSvgfPhiDepth, 0.05f, 32.0f);
        pAtrous.phiParams[3] = upsample ? 2.0f : 1.0f;
        if (upsample && mirrorHistory_ && mirrorHistory_->reuse)
            pAtrous.phiParams[3] = 3.0f;
        if (!graphics::Graphics::WriteBuffer(reflSvgfAtrousParams_[iter],
                                             {&pAtrous, sizeof(pAtrous)}, reason))
            return false;
    }

    pendingView_ = view;
    pendingViewProj_ = currViewProj;
    if (glass)
        glassHistory_->prepared = true;
    if (mirrorHistory_)
        mirrorHistory_->prepared = true;
    reflPrepared_ = true;
    reason.clear();
    return true;
}

void RayHybridRtResources::CommitFrame() {
    const bool glass = glassHistory_ && glassHistory_->prepared;
    if (glassHistory_)
        glassHistory_->Commit();
    if (mirrorHistory_)
        mirrorHistory_->Commit();
    if (!shadowAoPrepared_ && !surfelGiPrepared_ && !reflPrepared_ && !glass)
        return;
    if (shadowAoPrepared_) {
        historyIndex_ ^= 1u;
        hasHistory_ = true;
        previousSun_ = pendingSun_;
        hasFocusHistory_ = focusSunlight_;
        shadowAoPrepared_ = false;
    } else {
        hasFocusHistory_ = false;
    }
    if (surfelGiPrepared_) {
        if (!surfelsFrozen_) {
            surfelPoolIndex_ ^= 1u;
            ++surfelFrameStamp_;
            giLighting_ = pendingGiLighting_;
            hasSurfelCache_ = true;
        }
        giHistoryIndex_ ^= 1u;
        hasGiHistory_ = true;
        surfelGiPrepared_ = false;
    }
    if (reflPrepared_) {
        reflHistoryIndex_ ^= 1u;
        hasReflHistory_ = true;
        reflPrepared_ = false;
    }
    prevView_ = pendingView_;
    prevViewProj_ = pendingViewProj_;
    ++frameIndex_;
}

bool RayHybridRtResources::ReadRawShadowAo(std::vector<float>& outRgba, std::string& reason) const {
    return ReadRgba16FloatTexture(rawShadowAo_, width_, height_, outRgba, reason);
}

bool RayHybridRtResources::ReadOutputShadow(std::vector<float>& outRgba,
                                            std::string& reason) const {
    return ReadRgba16FloatTexture(outputShadow_, width_, height_, outRgba, reason);
}

bool RayHybridRtResources::ReadOutputSsdo(std::vector<float>& outRgba, std::string& reason) const {
    return ReadRgba16FloatTexture(outputSsdo_, width_, height_, outRgba, reason);
}

bool RayHybridRtResources::ReadRawSurfelGi(std::vector<float>& outRgba, std::string& reason) const {
    return ReadRgba16FloatTexture(rawSurfelGi_, giTraceWidth_, giTraceHeight_, outRgba, reason);
}

bool RayHybridRtResources::ReadOutputSurfelGi(std::vector<float>& outRgba,
                                              std::string& reason) const {
    return ReadRgba16FloatTexture(outputGi_, giWidth_, giHeight_, outRgba, reason);
}

bool RayHybridRtResources::ReadRawReflection(std::vector<float>& outRgba,
                                             std::string& reason) const {
    // Preserve the diagnostic trace grid even when mirrors fill the gaps.
    return ReadRgba16FloatTexture(rawReflection_, reflWidth_, reflHeight_, outRgba, reason,
                                  reflHalfRes_ ? 2u : 1u);
}

graphics::ComputeTextureHandle RayHybridRtResources::OutputReflectionTexture() const {
    if (!mirrorHistory_)
        return outputReflection_;
    return mirrorHistory_
        ->images[mirrorHistory_->previous ^ std::uint32_t(mirrorHistory_->prepared)];
}

graphics::ComputeTextureHandle RayHybridRtResources::PreviousReflectionTexture() const {
    return mirrorHistory_ ? mirrorHistory_->images[mirrorHistory_->previous] : rawReflection_;
}

bool RayHybridRtResources::ReadOutputReflection(std::vector<float>& outRgba,
                                                std::string& reason) const {
    return ReadRgba16FloatTexture(OutputReflectionTexture(), reflWidth_, reflHeight_, outRgba,
                                  reason);
}

// ============================================================================
// M1 RenderGraphPass Implementations
// ============================================================================

RayHybridShadowAoPass::RayHybridShadowAoPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphAccelerationStructureHandle tlas, graphics::RenderGraphBufferHandle bvhBuf,
    graphics::RenderGraphBufferHandle positionsBuf, graphics::RenderGraphBufferHandle normalsBuf,
    graphics::RenderGraphBufferHandle indicesBuf, graphics::RenderGraphBufferHandle triMaterialBuf,
    graphics::RenderGraphBufferHandle materialsBuf, graphics::TextureHandle albedoAtlasTex,
    graphics::ComputeTextureHandle rawOutput, graphics::ComputeTextureHandle shadowGuide,
    graphics::RenderGraphBufferHandle glassLight, graphics::RenderGraphTextureHandle glassMask,
    bool clear)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      paramsBuf_(paramsBuf), tlas_(tlas), bvhBuf_(bvhBuf), positionsBuf_(positionsBuf),
      normalsBuf_(normalsBuf), indicesBuf_(indicesBuf), triMaterialBuf_(triMaterialBuf),
      materialsBuf_(materialsBuf), albedoAtlasTex_(albedoAtlasTex), rawOutput_(rawOutput),
      shadowGuide_(shadowGuide), glassLight_(glassLight), glassMask_(glassMask), clear_(clear) {
}

void RayHybridShadowAoPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    builder.SetName(clear_ ? "RayHybridClearGlassLightPass" : "RayHybridShadowAoPass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferNormal_});
    bindings.graphRenderTextures.push_back({2, gbufferDepth_});
    bindings.graphStorageTextures.push_back({3, rawOutput_});
    bindings.buffers.push_back({5, glassLight_});
    bindings.graphRenderTextures.push_back({12, glassMask_ ? glassMask_ : gbufferDepth_});
    bindings.buffers.push_back({11, positionsBuf_});
    bindings.graphStorageTextures.push_back({6, shadowGuide_});
    bindings.buffers.push_back({13, normalsBuf_});
    bindings.buffers.push_back({7, indicesBuf_});
    bindings.buffers.push_back({8, triMaterialBuf_});
    bindings.buffers.push_back({9, materialsBuf_});
    bindings.graphTextures.push_back({10, albedoAtlasTex_});
    const std::uint32_t gx = GroupCount(resources_.TraceWidth());
    const std::uint32_t gy = GroupCount(resources_.TraceHeight());
    if (resources_.UsesRayQuery()) {
        bindings.accelerationStructures.push_back({4, tlas_});
        builder.DispatchRayQuery(resources_.ShadowAoProgram(), bindings, gx, gy, 1);
    } else {
        bindings.buffers.push_back({4, bvhBuf_});
        builder.DispatchCompute(resources_.ShadowAoProgram(), bindings, gx, gy, 1);
    }
}

void RayHybridShadowAoPass::Execute(graphics::RenderGraphContext&) {
}

RayHybridSvgfTemporalPass::RayHybridSvgfTemporalPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth,
    graphics::RenderGraphTextureHandle motionVectors, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphBufferHandle prevHistory, graphics::RenderGraphBufferHandle currHistory,
    graphics::ComputeTextureHandle rawShadowAo, graphics::ComputeTextureHandle shadowGuide,
    graphics::ComputeTextureHandle atrousInit, graphics::ComputeTextureHandle bentNormalOut,
    graphics::RenderGraphBufferHandle glassLight)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      motionVectors_(motionVectors), paramsBuf_(paramsBuf), prevHistory_(prevHistory),
      currHistory_(currHistory), rawShadowAo_(rawShadowAo), shadowGuide_(shadowGuide),
      atrousInit_(atrousInit), bentNormalOut_(bentNormalOut), glassLight_(glassLight) {
}

void RayHybridSvgfTemporalPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    builder.SetName("RayHybridSvgfTemporalPass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferNormal_});
    bindings.graphRenderTextures.push_back({2, gbufferDepth_});
    bindings.buffers.push_back({3, glassLight_});
    bindings.buffers.push_back({4, prevHistory_});
    bindings.buffers.push_back({5, currHistory_});
    bindings.graphStorageTextures.push_back({6, atrousInit_});
    bindings.graphStorageTextures.push_back({7, bentNormalOut_});
    bindings.graphRenderTextures.push_back({8, motionVectors_});
    bindings.graphSampledComputeTextures.push_back({9, rawShadowAo_});
    bindings.graphSampledComputeTextures.push_back({10, shadowGuide_});
    builder.DispatchCompute(resources_.SvgfTemporalProgram(), bindings,
                            GroupCount(resources_.TraceWidth()),
                            GroupCount(resources_.TraceHeight()), 1);
}

void RayHybridSvgfTemporalPass::Execute(graphics::RenderGraphContext&) {
}

RayHybridSvgfAtrousPass::RayHybridSvgfAtrousPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::ComputeTextureHandle atrousIn, graphics::ComputeTextureHandle bentNormalIn,
    graphics::ComputeTextureHandle atrousOut, graphics::ComputeTextureHandle outputShadow,
    graphics::ComputeTextureHandle outputSsdo, graphics::RenderGraphBufferHandle glassLight,
    bool isFinalPass)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      paramsBuf_(paramsBuf), atrousIn_(atrousIn), bentNormalIn_(bentNormalIn),
      atrousOut_(atrousOut), outputShadow_(outputShadow), outputSsdo_(outputSsdo),
      glassLight_(glassLight), isFinalPass_(isFinalPass) {
}

void RayHybridSvgfAtrousPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferNormal_});
    bindings.graphRenderTextures.push_back({2, gbufferDepth_});
    bindings.graphSampledComputeTextures.push_back({3, atrousIn_});
    bindings.graphSampledComputeTextures.push_back({4, bentNormalIn_});
    bindings.graphStorageTextures.push_back({5, atrousOut_});
    bindings.graphStorageTextures.push_back({6, outputShadow_});
    bindings.graphStorageTextures.push_back({7, outputSsdo_});
    bindings.buffers.push_back({8, glassLight_});
    const std::uint32_t dw = isFinalPass_ ? resources_.Width() : resources_.TraceWidth();
    const std::uint32_t dh = isFinalPass_ ? resources_.Height() : resources_.TraceHeight();
    builder.DispatchCompute(resources_.SvgfAtrousProgram(), bindings, GroupCount(dw),
                            GroupCount(dh), 1);
}

void RayHybridSvgfAtrousPass::Execute(graphics::RenderGraphContext&) {
}

bool AddRayHybridShadowAoPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                                const RaySceneInputs& scene, RayGraphHandles& handles,
                                bool traceShadows, bool traceAo, std::string* reason) {
    if (!traceShadows && !traceAo)
        return true;
    std::string localReason;
    if (!resources.EnsureRenderTargets(scene.width, scene.height, localReason,
                                       scene.config.hybridHalfRes)) {
        if (reason)
            *reason = localReason;
        return false;
    }
    const bool hasMv = bool(handles.motionVectorMap);
    if (!resources.UpdateParams(scene, traceShadows, traceAo, localReason, true, hasMv,
                                bool(handles.glassMask))) {
        if (reason)
            *reason = localReason;
        return false;
    }

    const auto gGb2 = handles.gbufferOpaque[1];
    const auto gGb4 = handles.gbufferOpaque[3];
    const auto gMv = hasMv ? handles.motionVectorMap : gGb4;
    const auto gRaw = graph.ImportComputeTexture(resources.RawShadowAoTexture());
    const auto gGlassLight = graph.ImportBuffer(resources.GlassLightBuffer());
    const auto gBent = graph.ImportComputeTexture(resources.BentNormalTexture());
    const auto gPing0 = graph.ImportComputeTexture(resources.AtrousTexture(0));
    // The second wavelet target is unused until temporal reconstruction
    // finishes. Carry the blocker footprint there without an extra allocation.
    const auto gPing1 = graph.ImportComputeTexture(resources.AtrousTexture(1));
    const auto gOutShadow = graph.ImportComputeTexture(resources.OutputShadowTexture());
    const auto gOutSsdo = graph.ImportComputeTexture(resources.OutputSsdoTexture());

    const auto gShadowParams = graph.ImportBuffer(resources.ShadowAoParamsBuffer());
    const auto gTemporalParams = graph.ImportBuffer(resources.SvgfTemporalParamsBuffer());
    const auto gPrevHist = graph.ImportBuffer(resources.PrevHistoryBuffer());
    const auto gCurrHist = graph.ImportBuffer(resources.CurrHistoryBuffer());

    const auto gPos = graph.ImportBuffer(resources.PositionsBuffer());
    const auto gNorm = graph.ImportBuffer(resources.NormalsBuffer());
    const auto gIdx = graph.ImportBuffer(resources.IndicesBuffer());
    const auto gTriMat = graph.ImportBuffer(resources.TriMaterialBuffer());
    const auto gMats = graph.ImportBuffer(resources.MaterialsBuffer());
    const auto gAtlas = graph.ImportTexture(resources.AlbedoAtlasTexture());

    graphics::RenderGraphAccelerationStructureHandle gTlas{};
    graphics::RenderGraphBufferHandle gBvh{};
    if (resources.UsesRayQuery())
        gTlas = graph.ImportAccelerationStructure(resources.Tlas());
    else
        gBvh = graph.ImportBuffer(resources.BvhBuffer());

    if (auto clear = resources.GlassClearParamsBuffer()) {
        graph.AddPass<RayHybridShadowAoPass>("RayHybridClearGlassLightPass", resources, gGb2, gGb4,
                                             graph.ImportBuffer(clear), gTlas, gBvh, gPos, gNorm,
                                             gIdx, gTriMat, gMats, gAtlas, gRaw, gPing1,
                                             gGlassLight, handles.glassMask, true);
    }
    graph.AddPass<RayHybridShadowAoPass>(
        "RayHybridShadowAoPass", resources, gGb2, gGb4, gShadowParams, gTlas, gBvh, gPos, gNorm,
        gIdx, gTriMat, gMats, gAtlas, gRaw, gPing1, gGlassLight, handles.glassMask);

    graph.AddPass<RayHybridSvgfTemporalPass>("RayHybridSvgfTemporalPass", resources, gGb2, gGb4,
                                             gMv, gTemporalParams, gPrevHist, gCurrHist, gRaw,
                                             gPing1, gPing0, gBent, gGlassLight);

    const std::uint32_t iterations = resources.ActiveAtrousIterations();
    for (std::uint32_t iter = 0; iter < iterations; ++iter) {
        const auto gAtrousParams = graph.ImportBuffer(resources.SvgfAtrousParamsBuffer(iter));
        const auto inTex = (iter & 1u) == 0u ? gPing0 : gPing1;
        const auto outTex = (iter & 1u) == 0u ? gPing1 : gPing0;
        graph.AddPass<RayHybridSvgfAtrousPass>(
            "RayHybridSvgfAtrousPass" + std::to_string(iter), resources, gGb2, gGb4, gAtrousParams,
            inTex, gBent, outTex, gOutShadow, gOutSsdo, gGlassLight, iter + 1u == iterations);
    }

    if (traceShadows)
        handles.hybridShadowTex = resources.OutputShadowTexture();
    if (traceAo)
        handles.hybridSsdoTex = resources.OutputSsdoTexture();
    return true;
}

// ============================================================================
// M2 RenderGraphPass Implementations: SurfelGI + GI SVGF
// ============================================================================

RayHybridSurfelAllocatePass::RayHybridSurfelAllocatePass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphBufferHandle surfelPool, graphics::RenderGraphBufferHandle surfelStamp,
    Phase phase, graphics::RenderGraphTextureHandle glassMask)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      paramsBuf_(paramsBuf), surfelPool_(surfelPool), surfelStamp_(surfelStamp), phase_(phase),
      glassMask_(glassMask) {
}

void RayHybridSurfelAllocatePass::Setup(graphics::RenderGraphPassBuilder& builder) {
    builder.SetName(phase_ == Phase::Schedule  ? "RayHybridSurfelSchedulePass"
                    : phase_ == Phase::Resolve ? "RayHybridSurfelResolvePass"
                                               : "RayHybridSurfelAllocatePass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferNormal_});
    bindings.graphRenderTextures.push_back({2, gbufferDepth_});
    bindings.buffers.push_back({3, surfelPool_});
    bindings.buffers.push_back({4, surfelStamp_});
    bindings.graphRenderTextures.push_back({7, glassMask_ ? glassMask_ : gbufferDepth_});
    if (phase_ == Phase::Schedule) {
        builder.DispatchCompute(resources_.SurfelAllocateProgram(), bindings, 1, 1, 1);
        return;
    }
    if (phase_ == Phase::Resolve) {
        builder.DispatchCompute(resources_.SurfelAllocateProgram(), bindings, 1,
                                GroupCount(RayHybridRtResources::kSurfelTotalSlots, 64u), 1);
        return;
    }
    // One lane per full-resolution G-buffer pixel, including odd-sized edges.
    builder.DispatchCompute(resources_.SurfelAllocateProgram(), bindings,
                            GroupCount(resources_.GiWidth()), GroupCount(resources_.GiHeight()), 1);
}

void RayHybridSurfelAllocatePass::Execute(graphics::RenderGraphContext&) {
}

RayHybridSurfelTracePass::RayHybridSurfelTracePass(
    const RayHybridRtResources& resources, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphBufferHandle surfelOut, graphics::RenderGraphBufferHandle surfelIn,
    graphics::RenderGraphBufferHandle surfelStamp,
    graphics::RenderGraphAccelerationStructureHandle tlas, graphics::RenderGraphBufferHandle bvhBuf,
    graphics::RenderGraphBufferHandle positionsBuf, graphics::RenderGraphBufferHandle normalsBuf,
    graphics::RenderGraphBufferHandle indicesBuf, graphics::RenderGraphBufferHandle triMaterialBuf,
    graphics::RenderGraphBufferHandle materialsBuf, graphics::TextureHandle albedoAtlasTex,
    graphics::TextureHandle skyboxTex)
    : resources_(resources), paramsBuf_(paramsBuf), surfelOut_(surfelOut), surfelIn_(surfelIn),
      surfelStamp_(surfelStamp), tlas_(tlas), bvhBuf_(bvhBuf), positionsBuf_(positionsBuf),
      normalsBuf_(normalsBuf), indicesBuf_(indicesBuf), triMaterialBuf_(triMaterialBuf),
      materialsBuf_(materialsBuf), albedoAtlasTex_(albedoAtlasTex), skyboxTex_(skyboxTex) {
}

void RayHybridSurfelTracePass::Setup(graphics::RenderGraphPassBuilder& builder) {
    builder.SetName("RayHybridSurfelTracePass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.buffers.push_back({1, surfelOut_});
    bindings.buffers.push_back({2, surfelIn_});
    bindings.buffers.push_back({3, surfelStamp_});
    bindings.buffers.push_back({5, positionsBuf_});
    bindings.buffers.push_back({6, normalsBuf_});
    bindings.buffers.push_back({7, indicesBuf_});
    bindings.buffers.push_back({8, triMaterialBuf_});
    bindings.buffers.push_back({9, materialsBuf_});
    bindings.graphTextures.push_back({10, albedoAtlasTex_});
    bindings.graphTextures.push_back({11, skyboxTex_});
    const std::uint32_t groupsX = GroupCount(RayHybridRtResources::kSurfelTotalSlots, 64u);
    if (resources_.UsesRayQuery()) {
        bindings.accelerationStructures.push_back({4, tlas_});
        builder.DispatchRayQuery(resources_.SurfelTraceProgram(), bindings, groupsX, 1, 1);
    } else {
        bindings.buffers.push_back({4, bvhBuf_});
        builder.DispatchCompute(resources_.SurfelTraceProgram(), bindings, groupsX, 1, 1);
    }
}

void RayHybridSurfelTracePass::Execute(graphics::RenderGraphContext&) {
}

RayHybridSurfelSamplePass::RayHybridSurfelSamplePass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphBufferHandle surfelIn, graphics::RenderGraphBufferHandle surfelStamp,
    graphics::ComputeTextureHandle rawGiOut, graphics::RenderGraphBufferHandle currHistory,
    graphics::RenderGraphTextureHandle glassMask, graphics::ComputeTextureHandle resolvedGi)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      paramsBuf_(paramsBuf), surfelIn_(surfelIn), surfelStamp_(surfelStamp), rawGiOut_(rawGiOut),
      resolvedGi_(resolvedGi), currHistory_(currHistory), glassMask_(glassMask) {
}

void RayHybridSurfelSamplePass::Setup(graphics::RenderGraphPassBuilder& builder) {
    const bool fullResolution =
        rawGiOut_.value == resources_.SurfelDebugTexture(SurfelDebugView::RawDisks).value;
    const bool debug = fullResolution || rawGiOut_.value == resources_.GiAtrousTexture(1).value;
    builder.SetName(debug ? "RayHybridSurfelDebugPass" : "RayHybridSurfelSamplePass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferNormal_});
    bindings.graphRenderTextures.push_back({2, gbufferDepth_});
    bindings.buffers.push_back({3, surfelIn_});
    bindings.buffers.push_back({4, surfelStamp_});
    bindings.graphStorageTextures.push_back({5, rawGiOut_});
    bindings.buffers.push_back({6, currHistory_});
    // GI Only exits before the glass-mask lookup and uses t7 to read the final resolve.
    if (resolvedGi_)
        bindings.graphSampledComputeTextures.push_back({7, resolvedGi_});
    else
        bindings.graphRenderTextures.push_back({7, glassMask_ ? glassMask_ : gbufferDepth_});
    builder.DispatchCompute(
        resources_.SurfelSampleProgram(), bindings,
        GroupCount(fullResolution ? resources_.GiWidth() : resources_.GiTraceWidth()),
        GroupCount(fullResolution ? resources_.GiHeight() : resources_.GiTraceHeight()), 1);
}

void RayHybridSurfelSamplePass::Execute(graphics::RenderGraphContext&) {
}

RayHybridGiSvgfTemporalPass::RayHybridGiSvgfTemporalPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth,
    graphics::RenderGraphTextureHandle motionVectors, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphBufferHandle prevHistory, graphics::RenderGraphBufferHandle currHistory,
    graphics::ComputeTextureHandle rawGiIn, graphics::ComputeTextureHandle atrousInit)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      motionVectors_(motionVectors), paramsBuf_(paramsBuf), prevHistory_(prevHistory),
      currHistory_(currHistory), rawGiIn_(rawGiIn), atrousInit_(atrousInit) {
}

void RayHybridGiSvgfTemporalPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    builder.SetName("RayHybridGiSvgfTemporalPass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferNormal_});
    bindings.graphRenderTextures.push_back({2, gbufferDepth_});
    bindings.graphSampledComputeTextures.push_back({3, rawGiIn_});
    bindings.buffers.push_back({4, prevHistory_});
    bindings.buffers.push_back({5, currHistory_});
    bindings.graphStorageTextures.push_back({6, atrousInit_});
    bindings.graphRenderTextures.push_back({7, motionVectors_});
    builder.DispatchCompute(resources_.GiSvgfTemporalProgram(), bindings,
                            GroupCount(resources_.GiTraceWidth()),
                            GroupCount(resources_.GiTraceHeight()), 1);
}

void RayHybridGiSvgfTemporalPass::Execute(graphics::RenderGraphContext&) {
}

RayHybridGiSvgfAtrousPass::RayHybridGiSvgfAtrousPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::ComputeTextureHandle atrousIn, graphics::ComputeTextureHandle atrousOut,
    graphics::ComputeTextureHandle outputGi, bool isFinalPass)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      paramsBuf_(paramsBuf), atrousIn_(atrousIn), atrousOut_(atrousOut), outputGi_(outputGi),
      isFinalPass_(isFinalPass) {
}

void RayHybridGiSvgfAtrousPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferNormal_});
    bindings.graphRenderTextures.push_back({2, gbufferDepth_});
    bindings.graphSampledComputeTextures.push_back({3, atrousIn_});
    bindings.graphStorageTextures.push_back({4, atrousOut_});
    bindings.graphStorageTextures.push_back({5, outputGi_});
    const std::uint32_t dw = isFinalPass_ ? resources_.GiWidth() : resources_.GiTraceWidth();
    const std::uint32_t dh = isFinalPass_ ? resources_.GiHeight() : resources_.GiTraceHeight();
    builder.DispatchCompute(resources_.GiSvgfAtrousProgram(), bindings, GroupCount(dw),
                            GroupCount(dh), 1);
}

void RayHybridGiSvgfAtrousPass::Execute(graphics::RenderGraphContext&) {
}

bool AddRayHybridSurfelGiPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                                const RaySceneInputs& scene, RayGraphHandles& handles,
                                std::string* reason) {
    std::string localReason;
    if (!resources.EnsureSurfelGiResources(scene.width, scene.height, localReason,
                                           scene.config.hybridHalfRes,
                                           scene.config.hybridSurfelRayGuiding)) {
        if (reason)
            *reason = localReason;
        return false;
    }
    const bool hasMv = bool(handles.motionVectorMap);
    if (!resources.UpdateSurfelGiParams(scene, localReason, true, hasMv, bool(handles.glassMask))) {
        if (reason)
            *reason = localReason;
        return false;
    }

    const auto gGb2 = handles.gbufferOpaque[1];
    const auto gGb4 = handles.gbufferOpaque[3];
    const auto gMv = hasMv ? handles.motionVectorMap : gGb4;

    const auto gSampleParams = graph.ImportBuffer(resources.SurfelSampleParamsBuffer());
    const auto gGiTempParams = graph.ImportBuffer(resources.GiSvgfTemporalParamsBuffer());

    const auto gPoolOut = graph.ImportBuffer(resources.CurrentSurfelPool());
    const auto gStamp = graph.ImportBuffer(resources.SurfelStampBuffer());
    const auto gPrevHist = graph.ImportBuffer(resources.PrevGiHistoryBuffer());
    const auto gCurrHist = graph.ImportBuffer(resources.CurrGiHistoryBuffer());

    const auto gRawGi = graph.ImportComputeTexture(resources.RawSurfelGiTexture());
    const auto gPing0 = graph.ImportComputeTexture(resources.GiAtrousTexture(0));
    const auto gPing1 = graph.ImportComputeTexture(resources.GiAtrousTexture(1));
    const auto gOutGi = graph.ImportComputeTexture(resources.OutputGiTexture());

    if (!resources.SurfelsFrozen()) {
        const auto gAllocParams = graph.ImportBuffer(resources.SurfelAllocateParamsBuffer());
        const auto gResolveParams = graph.ImportBuffer(resources.SurfelResolveParamsBuffer());
        const auto gTraceParams = graph.ImportBuffer(resources.SurfelTraceParamsBuffer());
        const auto gPoolIn = graph.ImportBuffer(resources.SurfelPoolInBuffer());
        const auto gPositions = graph.ImportBuffer(resources.PositionsBuffer());
        const auto gNormals = graph.ImportBuffer(resources.NormalsBuffer());
        const auto gIndices = graph.ImportBuffer(resources.IndicesBuffer());
        const auto gTriMat = graph.ImportBuffer(resources.TriMaterialBuffer());
        const auto gMaterials = graph.ImportBuffer(resources.MaterialsBuffer());
        const auto gAtlas = graph.ImportTexture(resources.AlbedoAtlasTexture());
        const auto gSkybox = graph.ImportTexture(
            scene.skyboxTexture ? scene.skyboxTexture : resources.DummyWhiteTexture());

        graphics::RenderGraphAccelerationStructureHandle gTlas{};
        graphics::RenderGraphBufferHandle gBvh{};
        if (resources.UsesRayQuery())
            gTlas = graph.ImportAccelerationStructure(resources.Tlas());
        else
            gBvh = graph.ImportBuffer(resources.BvhBuffer());

        // 1. Select and resolve, then scan the per-group requests on the GPU.
        using Phase = RayHybridSurfelAllocatePass::Phase;
        const auto gScheduleParams = graph.ImportBuffer(resources.SurfelScheduleParamsBuffer());
        graph.AddPass<RayHybridSurfelAllocatePass>("RayHybridSurfelAllocatePass", resources, gGb2,
                                                   gGb4, gAllocParams, gPoolIn, gStamp,
                                                   Phase::Allocate, handles.glassMask);
        graph.AddPass<RayHybridSurfelAllocatePass>("RayHybridSurfelResolvePass", resources, gGb2,
                                                   gGb4, gResolveParams, gPoolIn, gStamp,
                                                   Phase::Resolve, handles.glassMask);
        graph.AddPass<RayHybridSurfelAllocatePass>("RayHybridSurfelSchedulePass", resources, gGb2,
                                                   gGb4, gScheduleParams, gPoolIn, gStamp,
                                                   Phase::Schedule, handles.glassMask);

        // 2. Trace budgeted hemisphere rays per active surfel (reading gPoolIn for recursive bounces,
        //    writing EMA-updated radiance into gPoolOut).
        graph.AddPass<RayHybridSurfelTracePass>(
            "RayHybridSurfelTracePass", resources, gTraceParams, gPoolOut, gPoolIn, gStamp, gTlas,
            gBvh, gPositions, gNormals, gIndices, gTriMat, gMaterials, gAtlas, gSkybox);
    }

    // 3. Smoothly gather world-space surfels from gPoolOut into screen-space HDR irradiance.
    graph.AddPass<RayHybridSurfelSamplePass>("RayHybridSurfelSamplePass", resources, gGb2, gGb4,
                                             gSampleParams, gPoolOut, gStamp, gRawGi, gCurrHist,
                                             handles.glassMask);

    // 4. GI SVGF Temporal reprojection + moments + variance bootstrap.
    graph.AddPass<RayHybridGiSvgfTemporalPass>("RayHybridGiSvgfTemporalPass", resources, gGb2, gGb4,
                                               gMv, gGiTempParams, gPrevHist, gCurrHist, gRawGi,
                                               gPing0);

    // 5. GI SVGF À-trous wavelet iterations -> gOutGi.
    const std::uint32_t iterations = resources.ActiveGiAtrousIterations();
    for (std::uint32_t iter = 0; iter < iterations; ++iter) {
        const auto gAtrousParams = graph.ImportBuffer(resources.GiSvgfAtrousParamsBuffer(iter));
        const auto inTex = (iter & 1u) == 0u ? gPing0 : gPing1;
        const auto outTex = (iter & 1u) == 0u ? gPing1 : gPing0;
        graph.AddPass<RayHybridGiSvgfAtrousPass>("RayHybridGiSvgfAtrousPass" + std::to_string(iter),
                                                 resources, gGb2, gGb4, gAtrousParams, inTex,
                                                 outTex, gOutGi, iter + 1u == iterations);
    }

    // Heatmaps can reuse the idle wavelet texture. Disks have a full-resolution
    // target. Both read the same traced pool without touching the GI history.
    if (scene.config.surfelDebug != SurfelDebugView::Off) {
        const auto debug = graph.ImportBuffer(resources.SurfelDebugParamsBuffer());
        const auto target =
            IsFullResolutionSurfelView(scene.config.surfelDebug)
                ? graph.ImportComputeTexture(resources.SurfelDebugTexture(scene.config.surfelDebug))
                : gPing1;
        graph.AddPass<RayHybridSurfelSamplePass>(
            "RayHybridSurfelDebugPass", resources, gGb2, gGb4, debug, gPoolOut, gStamp, target,
            gCurrHist, handles.glassMask,
            scene.config.surfelDebug == SurfelDebugView::GiOnly ? gOutGi
                                                                : graphics::ComputeTextureHandle{});
    }
    handles.hybridGiTex = resources.OutputGiTexture();
    return true;
}

// ============================================================================
// M3 RenderGraphPass Implementations: Selective SSR PT Fallback + Refl SVGF
// ============================================================================

RayHybridSsrPtFallbackPass::RayHybridSsrPtFallbackPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferAlbedo,
    graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphTextureHandle ssrRaw,
    graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphAccelerationStructureHandle tlas, graphics::RenderGraphBufferHandle bvhBuf,
    graphics::RenderGraphBufferHandle positionsBuf, graphics::RenderGraphBufferHandle normalsBuf,
    graphics::RenderGraphBufferHandle indicesBuf, graphics::RenderGraphBufferHandle triMaterialBuf,
    graphics::RenderGraphBufferHandle materialsBuf, graphics::RenderGraphBufferHandle surfelGridBuf,
    graphics::RenderGraphBufferHandle surfelStampBuf, graphics::TextureHandle albedoAtlasTex,
    graphics::TextureHandle skyboxTex, graphics::ComputeTextureHandle rawReflOut, bool glass,
    graphics::ComputeTextureHandle previousGlass)
    : resources_(resources), gbufferAlbedo_(gbufferAlbedo), gbufferNormal_(gbufferNormal),
      gbufferDepth_(gbufferDepth), ssrRaw_(ssrRaw), paramsBuf_(paramsBuf), tlas_(tlas),
      bvhBuf_(bvhBuf), positionsBuf_(positionsBuf), normalsBuf_(normalsBuf),
      indicesBuf_(indicesBuf), triMaterialBuf_(triMaterialBuf), materialsBuf_(materialsBuf),
      surfelGridBuf_(surfelGridBuf), surfelStampBuf_(surfelStampBuf),
      albedoAtlasTex_(albedoAtlasTex), skyboxTex_(skyboxTex), rawReflOut_(rawReflOut),
      glass_(glass), previousGlass_(previousGlass) {
}

void RayHybridSsrPtFallbackPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    builder.SetName(glass_ ? "RayHybridGlassPass" : "RayHybridSsrPtFallbackPass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphStorageTextures.push_back({1, rawReflOut_});
    bindings.graphRenderTextures.push_back({2, gbufferAlbedo_});
    bindings.graphRenderTextures.push_back({3, gbufferNormal_});
    bindings.graphRenderTextures.push_back({4, gbufferDepth_});
    bindings.graphRenderTextures.push_back({5, ssrRaw_});
    bindings.buffers.push_back({7, positionsBuf_});
    bindings.buffers.push_back({8, normalsBuf_});
    bindings.buffers.push_back({9, indicesBuf_});
    if (glass_)
        bindings.graphSampledComputeTextures.push_back({10, previousGlass_});
    else
        bindings.buffers.push_back({10, triMaterialBuf_});
    bindings.buffers.push_back({11, materialsBuf_});
    bindings.buffers.push_back({12, surfelGridBuf_});
    bindings.buffers.push_back({13, surfelStampBuf_});
    bindings.graphTextures.push_back({14, albedoAtlasTex_});
    bindings.graphTextures.push_back({15, skyboxTex_});
    const auto program = glass_ ? resources_.GlassProgram() : resources_.SsrPtProgram();
    const auto planes = !glass_ && resources_.ReflHalfRes() ? 4u : 1u;
    const auto tile = glass_ && resources_.ReusingGlass() ? 16u : 8u;
    const std::uint32_t gx =
        GroupCount(glass_ ? resources_.ReflWidth() : resources_.ReflTraceWidth(), tile);
    const std::uint32_t gy =
        GroupCount(glass_ ? resources_.ReflHeight() : resources_.ReflTraceHeight(), tile);
    if (resources_.UsesRayQuery()) {
        bindings.accelerationStructures.push_back({6, tlas_});
        builder.DispatchRayQuery(program, bindings, gx, gy, planes);
    } else {
        bindings.buffers.push_back({6, bvhBuf_});
        builder.DispatchCompute(program, bindings, gx, gy, planes);
    }
}

void RayHybridSsrPtFallbackPass::Execute(graphics::RenderGraphContext&) {
}

RayHybridReflSvgfTemporalPass::RayHybridReflSvgfTemporalPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferAlbedo,
    graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth,
    graphics::RenderGraphTextureHandle motionVectors, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphBufferHandle prevHistory, graphics::RenderGraphBufferHandle currHistory,
    graphics::ComputeTextureHandle rawReflIn, graphics::ComputeTextureHandle atrousInit)
    : resources_(resources), gbufferAlbedo_(gbufferAlbedo), gbufferNormal_(gbufferNormal),
      gbufferDepth_(gbufferDepth), motionVectors_(motionVectors), paramsBuf_(paramsBuf),
      prevHistory_(prevHistory), currHistory_(currHistory), rawReflIn_(rawReflIn),
      atrousInit_(atrousInit) {
}

void RayHybridReflSvgfTemporalPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    builder.SetName("RayHybridReflSvgfTemporalPass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferAlbedo_});
    bindings.graphRenderTextures.push_back({2, gbufferNormal_});
    bindings.graphRenderTextures.push_back({3, gbufferDepth_});
    bindings.graphSampledComputeTextures.push_back({4, rawReflIn_});
    bindings.buffers.push_back({5, prevHistory_});
    bindings.buffers.push_back({6, currHistory_});
    bindings.graphStorageTextures.push_back({7, atrousInit_});
    bindings.graphRenderTextures.push_back({8, motionVectors_});
    builder.DispatchCompute(resources_.ReflSvgfTemporalProgram(), bindings,
                            GroupCount(resources_.ReflTraceWidth()),
                            GroupCount(resources_.ReflTraceHeight()), 1);
}

void RayHybridReflSvgfTemporalPass::Execute(graphics::RenderGraphContext&) {
}

RayHybridReflSvgfAtrousPass::RayHybridReflSvgfAtrousPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferAlbedo,
    graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::ComputeTextureHandle atrousIn, graphics::ComputeTextureHandle atrousOut,
    graphics::ComputeTextureHandle outputRefl, graphics::ComputeTextureHandle nativeReflection,
    graphics::ComputeTextureHandle previousReflection, bool isFinalPass)
    : resources_(resources), gbufferAlbedo_(gbufferAlbedo), gbufferNormal_(gbufferNormal),
      gbufferDepth_(gbufferDepth), paramsBuf_(paramsBuf), atrousIn_(atrousIn),
      atrousOut_(atrousOut), outputRefl_(outputRefl), nativeReflection_(nativeReflection),
      previousReflection_(previousReflection), isFinalPass_(isFinalPass) {
}

void RayHybridReflSvgfAtrousPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferAlbedo_});
    bindings.graphRenderTextures.push_back({2, gbufferNormal_});
    bindings.graphRenderTextures.push_back({3, gbufferDepth_});
    bindings.graphSampledComputeTextures.push_back({4, atrousIn_});
    bindings.graphStorageTextures.push_back({5, atrousOut_});
    bindings.graphStorageTextures.push_back({6, outputRefl_});
    bindings.graphSampledComputeTextures.push_back({7, nativeReflection_});
    bindings.graphSampledComputeTextures.push_back({8, previousReflection_});
    const std::uint32_t dw = isFinalPass_ ? resources_.ReflWidth() : resources_.ReflTraceWidth();
    const std::uint32_t dh = isFinalPass_ ? resources_.ReflHeight() : resources_.ReflTraceHeight();
    builder.DispatchCompute(resources_.ReflSvgfAtrousProgram(), bindings, GroupCount(dw),
                            GroupCount(dh), 1);
}

void RayHybridReflSvgfAtrousPass::Execute(graphics::RenderGraphContext&) {
}

// Both specular paths share the current geometry, lights and irradiance grid.
// The glass variant receives the opaque radiance and visibility mask instead of SSR.
static void AddSpecularTrace(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                             const RaySceneInputs& scene, const RayGraphHandles& handles,
                             graphics::RenderGraphTextureHandle input, bool useSurfelGi,
                             bool glass) {
    const auto gSsrParams = graph.ImportBuffer(resources.SsrPtParamsBuffer());
    const auto gGb1 = glass ? handles.shadingTemp : handles.gbufferOpaque[0];
    const auto gGb2 = handles.gbufferOpaque[1];
    const auto gGb4 = handles.gbufferOpaque[3];
    const auto gPositions = graph.ImportBuffer(resources.PositionsBuffer());
    const auto gNormals = graph.ImportBuffer(resources.NormalsBuffer());
    const auto gIndices = graph.ImportBuffer(resources.IndicesBuffer());
    const auto gTriMat = graph.ImportBuffer(resources.TriMaterialBuffer());
    const auto gMaterials = graph.ImportBuffer(resources.MaterialsBuffer());
    const auto gAtlas = graph.ImportTexture(resources.AlbedoAtlasTexture());
    const auto gSkybox = graph.ImportTexture(scene.skyboxTexture ? scene.skyboxTexture
                                                                 : resources.DummyWhiteTexture());

    const bool surfelReady = useSurfelGi && resources.SurfelGiValid();
    const auto gSurfelGrid = graph.ImportBuffer(surfelReady ? resources.CurrentSurfelPool()
                                                            : resources.DummySurfelPoolBuffer());
    const auto gSurfelStamp = graph.ImportBuffer(surfelReady ? resources.SurfelStampBuffer()
                                                             : resources.DummySurfelStampBuffer());

    graphics::RenderGraphAccelerationStructureHandle gTlas{};
    graphics::RenderGraphBufferHandle gBvh{};
    if (resources.UsesRayQuery())
        gTlas = graph.ImportAccelerationStructure(resources.Tlas());
    else
        gBvh = graph.ImportBuffer(resources.BvhBuffer());

    const auto output = graph.ImportComputeTexture(glass ? resources.GlassTexture()
                                                         : resources.RawReflectionTexture());
    graph.AddPass<RayHybridSsrPtFallbackPass>(
        glass ? "RayHybridGlassPass" : "RayHybridSsrPtFallbackPass", resources, gGb1, gGb2, gGb4,
        input, gSsrParams, gTlas, gBvh, gPositions, gNormals, gIndices, gTriMat, gMaterials,
        gSurfelGrid, gSurfelStamp, gAtlas, gSkybox, output, glass,
        glass ? graph.ImportComputeTexture(resources.PreviousGlassTexture())
              : graphics::ComputeTextureHandle{});
}

bool AddRayHybridGlassPass(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                           const RaySceneInputs& scene, RayGraphHandles& handles,
                           bool useSurfelGi) {
    std::string reason;
    const bool reflections = scene.config.enableSSR && scene.config.hybridSsrPtFallback;
    if (reflections && !resources.EnsureSsrPtResources(scene.width, scene.height, reason,
                                                       scene.config.hybridHalfRes))
        return false;
    if (!resources.EnsureGlassResources(scene.width, scene.height, reason) ||
        !resources.UpdateSsrPtParams(scene, useSurfelGi, reason, true,
                                     bool(handles.motionVectorMap), !reflections, true))
        return false;
    AddSpecularTrace(graph, resources, scene, handles, handles.glassMask, useSurfelGi, true);
    handles.hybridGlassTex = resources.GlassTexture();
    return true;
}

bool AddRayHybridSsrPtPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                             const RaySceneInputs& scene, RayGraphHandles& handles,
                             graphics::RenderGraphTextureHandle ssrRaw, bool useSurfelGi,
                             std::string* reason) {
    std::string localReason;
    if (!handles.hybridGlassTex &&
        !resources.EnsureSsrPtResources(scene.width, scene.height, localReason,
                                        scene.config.hybridHalfRes)) {
        if (reason)
            *reason = localReason;
        return false;
    }
    const bool hasMv = bool(handles.motionVectorMap);
    if (!handles.hybridGlassTex &&
        !resources.UpdateSsrPtParams(scene, useSurfelGi, localReason, true, hasMv)) {
        if (reason)
            *reason = localReason;
        return false;
    }

    const auto gGb1 = handles.gbufferOpaque[0];
    const auto gGb2 = handles.gbufferOpaque[1];
    const auto gGb4 = handles.gbufferOpaque[3];
    const auto gMv = hasMv ? handles.motionVectorMap : gGb4;

    const auto gTempParams = graph.ImportBuffer(resources.ReflSvgfTemporalParamsBuffer());
    const auto gPrevHist = graph.ImportBuffer(resources.PrevReflHistoryBuffer());
    const auto gCurrHist = graph.ImportBuffer(resources.CurrReflHistoryBuffer());

    const auto gRawRefl = graph.ImportComputeTexture(resources.RawReflectionTexture());
    const auto gPing0 = graph.ImportComputeTexture(resources.ReflAtrousTexture(0));
    const auto gPing1 = graph.ImportComputeTexture(resources.ReflAtrousTexture(1));
    const auto gOutRefl = graph.ImportComputeTexture(resources.OutputReflectionTexture());
    const auto gPrevRefl = graph.ImportComputeTexture(resources.PreviousReflectionTexture());

    AddSpecularTrace(graph, resources, scene, handles, ssrRaw, useSurfelGi, false);

    graph.AddPass<RayHybridReflSvgfTemporalPass>("RayHybridReflSvgfTemporalPass", resources, gGb1,
                                                 gGb2, gGb4, gMv, gTempParams, gPrevHist, gCurrHist,
                                                 gRawRefl, gPing0);

    const std::uint32_t iterations = resources.ActiveReflAtrousIterations();
    for (std::uint32_t iter = 0; iter < iterations; ++iter) {
        const auto gAtrousParams = graph.ImportBuffer(resources.ReflSvgfAtrousParamsBuffer(iter));
        const auto inTex = (iter & 1u) == 0u ? gPing0 : gPing1;
        const auto outTex = (iter & 1u) == 0u ? gPing1 : gPing0;
        graph.AddPass<RayHybridReflSvgfAtrousPass>(
            "RayHybridReflSvgfAtrousPass" + std::to_string(iter), resources, gGb1, gGb2, gGb4,
            gAtrousParams, inTex, outTex, gOutRefl, gRawRefl, gPrevRefl, iter + 1u == iterations);
    }

    handles.hybridReflectionTex = resources.OutputReflectionTexture();
    return true;
}

} // namespace mikudancestudio::ray
