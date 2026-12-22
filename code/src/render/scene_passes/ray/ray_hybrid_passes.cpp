#include "mikudancestudio/ray_hybrid_passes.hpp"
#include "ray_pt_preview_hlsl.hpp"
#include "ray_scene_bvh.hpp"
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
typedef unsigned char BYTE;
#include "ray_hybrid_shadow_ao_bvh_dxil.hpp"
#include "ray_hybrid_shadow_ao_query_cs.hpp"
#include "ray_hybrid_svgf_atrous_dxil.hpp"
#include "ray_hybrid_svgf_temporal_dxil.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace mikudancestudio::ray {
namespace {

constexpr std::uint32_t kGroupSize = 8;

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
};
static_assert(sizeof(HybridShadowAoParamsGpu) == 192,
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
                            std::uint32_t height, std::vector<float>& outRgba,
                            std::string& reason) {
    if (!tex || !width || !height) {
        reason = "hybrid_rt_texture_unavailable";
        return false;
    }
    const std::size_t rowBytes = std::size_t(width) * 8u;
    std::vector<std::uint16_t> halfs(std::size_t(width) * height * 4u, 0u);
    if (!graphics::Graphics::ReadComputeTexture(tex, halfs.data(), rowBytes,
                                                halfs.size() * sizeof(std::uint16_t), reason))
        return false;
    outRgba.resize(halfs.size());
    for (std::size_t i = 0; i < halfs.size(); ++i)
        outRgba[i] = HalfToFloat(halfs[i]);
    return true;
}

std::uint32_t GroupCount(std::uint32_t dim) {
    return (dim + kGroupSize - 1u) / kGroupSize;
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
    if (useRayQuery) {
        AddBinding(desc, graphics::ShaderBindingKind::AccelerationStructure, 4);
    } else {
        AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
        AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 5, 0, true);
        AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 6, 0, true);
    }
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateSvgfTemporalProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_svgf_temporal";
    desc.entry = "RayHybridSvgfTemporalCS";
    desc.hlsl = "#define MDS_HYBRID_SVGF_TEMPORAL 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_rt),
                     rhi::hlsl::ray_hybrid_rt_size);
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
    AddBinding(desc, graphics::ShaderBindingKind::Texture, 3);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
    AddBinding(desc, graphics::ShaderBindingKind::StorageBuffer, 5, 0, false);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 6);
    AddBinding(desc, graphics::ShaderBindingKind::StorageTexture, 7);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

graphics::ComputeProgramHandle CreateSvgfAtrousProgram(std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_hybrid_svgf_atrous";
    desc.entry = "RayHybridSvgfAtrousCS";
    desc.hlsl = "#define MDS_HYBRID_SVGF_ATROUS 1\n";
    desc.hlsl.append(reinterpret_cast<const char*>(rhi::hlsl::ray_hybrid_rt),
                     rhi::hlsl::ray_hybrid_rt_size);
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
    return graphics::Graphics::CreateComputeProgram(desc, reason);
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
            RayPTMaterial mat;
            mat.albedo = {item.material.diffuse[0], item.material.diffuse[1],
                          item.material.diffuse[2]};
            mat.emission = item.material.emissive;
            mat.opacity = item.material.diffuse[3];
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

        for (std::size_t t = 0; t + 2u < item.indexCount; t += 3u) {
            const std::uint32_t i0 = fetchIndex(t + 0u);
            const std::uint32_t i1 = fetchIndex(t + 1u);
            const std::uint32_t i2 = fetchIndex(t + 2u);
            if (i0 >= vcount || i1 >= vcount || i2 >= vcount)
                continue;

            const std::uint32_t base = static_cast<std::uint32_t>(outMesh.positions.size() / 3u);
            bool finite = true;
            std::array<std::array<float, 3>, 3> triPos{};
            std::array<std::array<float, 3>, 3> triNorm{};
            std::array<std::array<float, 2>, 3> triUv{};
            const std::uint32_t triIdx[3] = {i0, i1, i2};
            for (int c = 0; c < 3; ++c) {
                const std::uint8_t* ptr = vbytes.data() + std::size_t(triIdx[c]) * stride;
                std::array<float, 3> p{}, n{};
                std::array<float, 2> uv{};
                std::memcpy(p.data(), ptr, 12u);
                std::memcpy(n.data(), ptr + 12u, 12u);
                std::memcpy(uv.data(), ptr + 24u, 8u);
                if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) {
                    finite = false;
                    break;
                }
                triPos[c] = RayTransformPoint(p, world);
                triNorm[c] = RayNormalize3(RayTransformDir(n, world));
                triUv[c] = uv;
            }
            if (!finite)
                continue;
            for (int c = 0; c < 3; ++c) {
                outMesh.positions.insert(outMesh.positions.end(), triPos[c].begin(),
                                         triPos[c].end());
                outMesh.normals.insert(outMesh.normals.end(), triNorm[c].begin(), triNorm[c].end());
                outMesh.uvs.insert(outMesh.uvs.end(), triUv[c].begin(), triUv[c].end());
            }
            outMesh.indices.push_back(base + 0u);
            outMesh.indices.push_back(base + 1u);
            outMesh.indices.push_back(base + 2u);
            outMesh.triangleMaterial.push_back(materialIdx);
        }
    }
    return !outMesh.indices.empty();
}

RayHybridRtResources::~RayHybridRtResources() {
    Release();
}

void RayHybridRtResources::ReleaseGeometry() {
    if (tlas_) {
        graphics::Graphics::Destroy(tlas_);
        tlas_ = {};
    }
    if (blas_) {
        graphics::Graphics::Destroy(blas_);
        blas_ = {};
    }
    for (auto* buf : {&bvhBuffer_, &positionsBuffer_, &indicesBuffer_}) {
        if (*buf) {
            graphics::Graphics::Destroy(*buf);
            *buf = {};
        }
    }
    usesRayQuery_ = false;
    bvhNodeCount_ = 0;
    bvhTriangleOffset_ = 0;
    triangleCount_ = 0;
}

void RayHybridRtResources::ReleaseRenderTargets() {
    if (shadowAoProgram_) {
        graphics::Graphics::Destroy(shadowAoProgram_);
        shadowAoProgram_ = {};
    }
    if (svgfTemporalProgram_) {
        graphics::Graphics::Destroy(svgfTemporalProgram_);
        svgfTemporalProgram_ = {};
    }
    if (svgfAtrousProgram_) {
        graphics::Graphics::Destroy(svgfAtrousProgram_);
        svgfAtrousProgram_ = {};
    }
    shadowAoProgramIsRayQuery_ = false;

    for (auto* buf : {&shadowAoParams_, &svgfTemporalParams_}) {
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
    ResetHistory();
}

void RayHybridRtResources::Release() {
    ReleaseRenderTargets();
    ReleaseGeometry();
}

void RayHybridRtResources::ResetHistory() {
    hasHistory_ = false;
    paramsPrepared_ = false;
    frameIndex_ = 0;
    historyIndex_ = 0;
    prevView_ = RayIdentityMatrix();
    prevViewProj_ = RayIdentityMatrix();
}

bool RayHybridRtResources::BuildGeometry(const RayPTMesh& mesh, std::string& reason,
                                         RayPTTraversal traversal,
                                         const std::vector<RayPTMaterial>* materials) {
    (void)materials;
    ReleaseGeometry();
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

    if (usesRayQuery_) {
        graphics::AccelerationStructureTriangleGeometry geom;
        geom.positions = mesh.positions.data();
        geom.vertexCount = static_cast<std::uint32_t>(vertexCount);
        geom.vertexStride = 12u;
        geom.indices = mesh.indices.data();
        geom.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
        geom.opaque = true;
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
        const SceneBvh bvh = BuildSceneBvh(mesh.positions, mesh.indices);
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

        std::vector<float> pos4(vertexCount * 4u, 0.0f);
        for (std::size_t v = 0; v < vertexCount; ++v) {
            pos4[v * 4u + 0u] = mesh.positions[v * 3u + 0u];
            pos4[v * 4u + 1u] = mesh.positions[v * 3u + 1u];
            pos4[v * 4u + 2u] = mesh.positions[v * 3u + 2u];
            pos4[v * 4u + 3u] = 1.0f;
        }
        graphics::BufferDesc posDesc{graphics::BufferUsage::Structured, pos4.size() * sizeof(float),
                                     false};
        posDesc.stride = 16u;
        positionsBuffer_ = graphics::Graphics::CreateBuffer(
            posDesc, {pos4.data(), pos4.size() * sizeof(float)}, reason);
        if (!positionsBuffer_) {
            ReleaseGeometry();
            return false;
        }

        graphics::BufferDesc idxDesc{graphics::BufferUsage::Structured,
                                     mesh.indices.size() * sizeof(std::uint32_t), false};
        idxDesc.stride = sizeof(std::uint32_t);
        indicesBuffer_ = graphics::Graphics::CreateBuffer(
            idxDesc, {mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t)}, reason);
        if (!indicesBuffer_) {
            ReleaseGeometry();
            return false;
        }
    }

    // Recompile shadow/AO program if traversal mode changed.
    if (shadowAoProgram_ && shadowAoProgramIsRayQuery_ != usesRayQuery_) {
        graphics::Graphics::Destroy(shadowAoProgram_);
        shadowAoProgram_ = {};
    }
    if (width_ > 0 && height_ > 0) {
        if (!EnsurePrograms(reason))
            return false;
    }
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

bool RayHybridRtResources::EnsureRenderTargets(std::uint32_t width, std::uint32_t height,
                                               std::string& reason) {
    reason.clear();
    const std::uint64_t pixels = std::uint64_t(width) * height;
    constexpr std::uint64_t kMaxStorageBytes = 128ull * 1024ull * 1024ull;
    if (!pixels || pixels > kMaxStorageBytes / sizeof(HybridPixelHistoryGpu)) {
        reason = "hybrid_rt_invalid_extent";
        return false;
    }
    if (width_ == width && height_ == height && rawShadowAo_ && outputShadow_ && outputSsdo_ &&
        EnsurePrograms(reason)) {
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
        buf = graphics::Graphics::CreateBuffer(
            hd, {zeroHistory.data(), zeroHistory.size() * sizeof(HybridPixelHistoryGpu)}, reason);
        if (!buf) {
            ReleaseRenderTargets();
            return false;
        }
    }

    const graphics::ComputeTextureDesc hdrDesc{width, height,
                                               graphics::GraphicsFormat::Rgba16Float};
    for (auto* tex : {&rawShadowAo_, &bentNormalTex_, &atrousPing_[0], &atrousPing_[1],
                      &outputShadow_, &outputSsdo_}) {
        *tex = graphics::Graphics::CreateComputeTexture(hdrDesc, reason);
        if (!*tex) {
            ReleaseRenderTargets();
            return false;
        }
    }

    width_ = width;
    height_ = height;
    ResetHistory();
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
                                        bool traceAo, std::string& reason, bool allowHistory) {
    paramsPrepared_ = false;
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
    pShadow.aoScale[3] = 0.0f;
    pShadow.dimsFlags[0] = width_;
    pShadow.dimsFlags[1] = height_;
    pShadow.dimsFlags[2] = frameIndex_;
    pShadow.dimsFlags[3] = (traceShadows ? 1u : 0u) | (traceAo ? 2u : 0u);
    pShadow.bvhInfo[0] = bvhNodeCount_;
    pShadow.bvhInfo[1] = bvhTriangleOffset_;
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
    pTemp.dimsFlags[0] = width_;
    pTemp.dimsFlags[1] = height_;
    pTemp.dimsFlags[2] = reuseHistory ? 1u : 0u;
    pTemp.dimsFlags[3] = useSvgf ? 0u : 1u;
    if (!graphics::Graphics::WriteBuffer(svgfTemporalParams_, {&pTemp, sizeof(pTemp)}, reason))
        return false;

    const std::uint32_t iterations =
        useSvgf ? std::clamp(scene.config.hybridSvgfAtrousIterations, 1u, kMaxAtrousIterations)
                : 1u;
    activeAtrousIterations_ = iterations;
    for (std::uint32_t iter = 0; iter < iterations; ++iter) {
        HybridSvgfAtrousParamsGpu pAtrous{};
        pAtrous.dimsStep[0] = width_;
        pAtrous.dimsStep[1] = height_;
        pAtrous.dimsStep[2] = useSvgf ? (1u << iter) : 0u;
        pAtrous.dimsStep[3] = (iter + 1u == iterations) ? 1u : 0u;
        pAtrous.phiParams[0] = std::clamp(scene.config.hybridSvgfPhiColor, 0.1f, 64.0f);
        pAtrous.phiParams[1] = std::clamp(scene.config.hybridSvgfPhiNormal, 1.0f, 256.0f);
        pAtrous.phiParams[2] = std::clamp(scene.config.hybridSvgfPhiDepth, 0.05f, 32.0f);
        if (!graphics::Graphics::WriteBuffer(svgfAtrousParams_[iter], {&pAtrous, sizeof(pAtrous)},
                                             reason))
            return false;
    }

    pendingView_ = view;
    pendingViewProj_ = currViewProj;
    paramsPrepared_ = true;
    reason.clear();
    return true;
}

void RayHybridRtResources::CommitFrame() {
    if (!paramsPrepared_)
        return;
    historyIndex_ ^= 1u;
    prevView_ = pendingView_;
    prevViewProj_ = pendingViewProj_;
    hasHistory_ = true;
    paramsPrepared_ = false;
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

// ============================================================================
// User-Layer RenderGraphPass Implementations
// ============================================================================

RayHybridShadowAoPass::RayHybridShadowAoPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphAccelerationStructureHandle tlas, graphics::RenderGraphBufferHandle bvhBuf,
    graphics::RenderGraphBufferHandle positionsBuf, graphics::RenderGraphBufferHandle indicesBuf,
    graphics::ComputeTextureHandle rawOutput)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      paramsBuf_(paramsBuf), tlas_(tlas), bvhBuf_(bvhBuf), positionsBuf_(positionsBuf),
      indicesBuf_(indicesBuf), rawOutput_(rawOutput) {
}

void RayHybridShadowAoPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    builder.SetName("RayHybridShadowAoPass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferNormal_});
    bindings.graphRenderTextures.push_back({2, gbufferDepth_});
    bindings.graphStorageTextures.push_back({3, rawOutput_});
    const std::uint32_t gx = GroupCount(resources_.Width());
    const std::uint32_t gy = GroupCount(resources_.Height());
    if (resources_.UsesRayQuery()) {
        bindings.accelerationStructures.push_back({4, tlas_});
        builder.DispatchRayQuery(resources_.ShadowAoProgram(), bindings, gx, gy, 1);
    } else {
        bindings.buffers.push_back({4, bvhBuf_});
        bindings.buffers.push_back({5, positionsBuf_});
        bindings.buffers.push_back({6, indicesBuf_});
        builder.DispatchCompute(resources_.ShadowAoProgram(), bindings, gx, gy, 1);
    }
}

void RayHybridShadowAoPass::Execute(graphics::RenderGraphContext&) {
}

RayHybridSvgfTemporalPass::RayHybridSvgfTemporalPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::RenderGraphBufferHandle prevHistory, graphics::RenderGraphBufferHandle currHistory,
    graphics::ComputeTextureHandle rawShadowAo, graphics::ComputeTextureHandle atrousInit,
    graphics::ComputeTextureHandle bentNormalOut)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      paramsBuf_(paramsBuf), prevHistory_(prevHistory), currHistory_(currHistory),
      rawShadowAo_(rawShadowAo), atrousInit_(atrousInit), bentNormalOut_(bentNormalOut) {
}

void RayHybridSvgfTemporalPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    builder.SetName("RayHybridSvgfTemporalPass");
    graphics::RenderGraphComputeBindings bindings;
    bindings.buffers.push_back({0, paramsBuf_});
    bindings.graphRenderTextures.push_back({1, gbufferNormal_});
    bindings.graphRenderTextures.push_back({2, gbufferDepth_});
    bindings.graphSampledComputeTextures.push_back({3, rawShadowAo_});
    bindings.buffers.push_back({4, prevHistory_});
    bindings.buffers.push_back({5, currHistory_});
    bindings.graphStorageTextures.push_back({6, atrousInit_});
    bindings.graphStorageTextures.push_back({7, bentNormalOut_});
    builder.DispatchCompute(resources_.SvgfTemporalProgram(), bindings,
                            GroupCount(resources_.Width()), GroupCount(resources_.Height()), 1);
}

void RayHybridSvgfTemporalPass::Execute(graphics::RenderGraphContext&) {
}

RayHybridSvgfAtrousPass::RayHybridSvgfAtrousPass(
    const RayHybridRtResources& resources, graphics::RenderGraphTextureHandle gbufferNormal,
    graphics::RenderGraphTextureHandle gbufferDepth, graphics::RenderGraphBufferHandle paramsBuf,
    graphics::ComputeTextureHandle atrousIn, graphics::ComputeTextureHandle bentNormalIn,
    graphics::ComputeTextureHandle atrousOut, graphics::ComputeTextureHandle outputShadow,
    graphics::ComputeTextureHandle outputSsdo)
    : resources_(resources), gbufferNormal_(gbufferNormal), gbufferDepth_(gbufferDepth),
      paramsBuf_(paramsBuf), atrousIn_(atrousIn), bentNormalIn_(bentNormalIn),
      atrousOut_(atrousOut), outputShadow_(outputShadow), outputSsdo_(outputSsdo) {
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
    builder.DispatchCompute(resources_.SvgfAtrousProgram(), bindings,
                            GroupCount(resources_.Width()), GroupCount(resources_.Height()), 1);
}

void RayHybridSvgfAtrousPass::Execute(graphics::RenderGraphContext&) {
}

bool AddRayHybridShadowAoPasses(graphics::RenderGraph& graph, RayHybridRtResources& resources,
                                const RaySceneInputs& scene, RayGraphHandles& handles,
                                bool traceShadows, bool traceAo, std::string* reason) {
    if (!traceShadows && !traceAo)
        return true;
    std::string localReason;
    if (!resources.EnsureRenderTargets(scene.width, scene.height, localReason)) {
        if (reason)
            *reason = localReason;
        return false;
    }
    if (!resources.UpdateParams(scene, traceShadows, traceAo, localReason)) {
        if (reason)
            *reason = localReason;
        return false;
    }

    const auto gGb2 = handles.gbufferOpaque[1];
    const auto gGb4 = handles.gbufferOpaque[3];
    const auto gRaw = graph.ImportComputeTexture(resources.RawShadowAoTexture());
    const auto gBent = graph.ImportComputeTexture(resources.BentNormalTexture());
    const auto gPing0 = graph.ImportComputeTexture(resources.AtrousTexture(0));
    const auto gPing1 = graph.ImportComputeTexture(resources.AtrousTexture(1));
    const auto gOutShadow = graph.ImportComputeTexture(resources.OutputShadowTexture());
    const auto gOutSsdo = graph.ImportComputeTexture(resources.OutputSsdoTexture());

    const auto gShadowParams = graph.ImportBuffer(resources.ShadowAoParamsBuffer());
    const auto gTemporalParams = graph.ImportBuffer(resources.SvgfTemporalParamsBuffer());
    const auto gPrevHist = graph.ImportBuffer(resources.PrevHistoryBuffer());
    const auto gCurrHist = graph.ImportBuffer(resources.CurrHistoryBuffer());

    graphics::RenderGraphAccelerationStructureHandle gTlas{};
    graphics::RenderGraphBufferHandle gBvh{}, gPos{}, gIdx{};
    if (resources.UsesRayQuery()) {
        gTlas = graph.ImportAccelerationStructure(resources.Tlas());
    } else {
        gBvh = graph.ImportBuffer(resources.BvhBuffer());
        gPos = graph.ImportBuffer(resources.PositionsBuffer());
        gIdx = graph.ImportBuffer(resources.IndicesBuffer());
    }

    graph.AddPass<RayHybridShadowAoPass>("RayHybridShadowAoPass", resources, gGb2, gGb4,
                                         gShadowParams, gTlas, gBvh, gPos, gIdx, gRaw);

    graph.AddPass<RayHybridSvgfTemporalPass>("RayHybridSvgfTemporalPass", resources, gGb2, gGb4,
                                             gTemporalParams, gPrevHist, gCurrHist, gRaw, gPing0,
                                             gBent);

    const std::uint32_t iterations = resources.ActiveAtrousIterations();
    for (std::uint32_t iter = 0; iter < iterations; ++iter) {
        const auto gAtrousParams = graph.ImportBuffer(resources.SvgfAtrousParamsBuffer(iter));
        const auto inTex = (iter & 1u) == 0u ? gPing0 : gPing1;
        const auto outTex = (iter & 1u) == 0u ? gPing1 : gPing0;
        graph.AddPass<RayHybridSvgfAtrousPass>("RayHybridSvgfAtrousPass" + std::to_string(iter),
                                               resources, gGb2, gGb4, gAtrousParams, inTex, gBent,
                                               outTex, gOutShadow, gOutSsdo);
    }

    if (traceShadows)
        handles.hybridShadowTex = resources.OutputShadowTexture();
    if (traceAo)
        handles.hybridSsdoTex = resources.OutputSsdoTexture();
    return true;
}

} // namespace mikudancestudio::ray
