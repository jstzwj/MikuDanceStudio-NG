#include "mikudancestudio/ray_pt_passes.hpp"
#include "ray_scene_bvh.hpp"
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
// dxc emits the blob as `const BYTE[]`.
typedef unsigned char BYTE;
#include "ray_photon_query_cs.hpp"
#include "ray_pt_guide_query_cs.hpp"
#include "ray_pt_path_cs.hpp"
#include "ray_pt_compute_dxil.hpp"
// The compute-BVH variant is shipped as HLSL text; the RHI compiles it to
// cs_5_0 for the D3D backends, which do not need a ray-query shader model.
#include "ray_pt_compute_hlsl.hpp"
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
typedef unsigned char BYTE;
#include "ray_pt_compute_dxbc.hpp"
#include "ray_photon_compute_dxbc.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mikudancestudio::ray {
namespace {

constexpr std::uint32_t kSharcCapacity = 1u << 18;
constexpr std::uint32_t kSharcResolveThreads = 64;

constexpr std::uint32_t DivRoundUp(std::uint32_t size, std::uint32_t divisor) {
    return size / divisor + (size % divisor != 0);
}

struct alignas(16) RayPTParamsGpu {
    float camEyeTan[4]{};          // xyz eye, w tan(fovY/2)
    float camRightAspect[4]{};     // xyz right, w aspect
    float camUpWidth[4]{};         // xyz up, w width
    float camForwardHeight[4]{};   // xyz forward, w height
    float skyZenith[4]{};          // rgb zenith, w intensity
    float skyHorizon[4]{};         // rgb horizon
    float skyGround[4]{};          // rgb ground
    float sunDir[4]{};             // xyz unit sun dir, w intensity
    float sunColor[4]{};           // rgb color, w exposure
    std::uint32_t counts[4]{};     // samples, maxOpaque, maxTransparent, seed
    std::uint32_t lightCount[4]{}; // x number of area lights
    float lightCorner[4][4]{};
    float lightU[4][4]{};
    float lightV[4][4]{};
    float lightEmission[4][4]{};
    float lightNormal[4][4]{};
    std::uint32_t bvhInfo[4]{};   // node count, has triangle albedo, tri id offset, samples
    std::uint32_t envInfo[4]{};   // x enabled, y width, z height, w reserved
    std::uint32_t atlasInfo[4]{}; // x width, y height, z enabled, w reserved
    float lightTri[4]{};          // x count, y total area, z/w reserved
    std::uint32_t spotCount[4]{};
    float spotPos[4][4]{};
    float spotDir[4][4]{};
    float spotColor[4][4]{};
    float spotCone[4][4]{};
    std::uint32_t photonInfo[4]{}; // x photons per pixel, y clear-only, z seed, w reserved
    float photonScale[4]{};        // x 1/photonCount, y splat scale
    float photonFocus[4]{};        // xyz glass-cluster centre, w radius
    float cameraMisc[4]{};         // x orthographic half height (0 = perspective)
#if defined(MDS_SHARC_SDK)
    float sharcAnchor[4]{};
    std::uint32_t sharcInfo[4]{}; // cache frame, update tile side, capacity, reserved
#endif
};
static_assert(offsetof(RayPTParamsGpu, cameraMisc) == 880);
#if defined(MDS_SHARC_SDK)
static_assert(offsetof(RayPTParamsGpu, sharcAnchor) == 896);
static_assert(offsetof(RayPTParamsGpu, sharcInfo) == 912 && sizeof(RayPTParamsGpu) == 928);
#endif

float HalfToFloat(std::uint16_t half) {
    const std::uint32_t sign = (half >> 15) & 0x1u;
    const std::uint32_t exponent = (half >> 10) & 0x1Fu;
    const std::uint32_t mantissa = half & 0x3FFu;
    std::uint32_t bits = sign << 31;
    if (exponent == 0) {
        if (mantissa == 0)
            return 0.0f;
        // Subnormal: renormalise into a float.
        float value = float(mantissa) / 1024.0f;
        value *= std::ldexp(1.0f, 1 - 15);
        return sign ? -value : value;
    }
    if (exponent == 31) {
        bits |= 0x7F800000u | (mantissa << 13);
    } else {
        bits |= ((exponent + (127 - 15)) << 23) | (mantissa << 13);
    }
    float result;
    std::memcpy(&result, &bits, sizeof(result));
    return result;
}

std::uint16_t FloatToHalf(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const std::int32_t exponent = std::int32_t((bits >> 23) & 0xFFu) - 127 + 15;
    const std::uint32_t mantissa = bits & 0x7FFFFFu;
    if (exponent <= 0) {
        if (exponent < -10)
            return std::uint16_t(sign);
        const std::uint32_t shifted = (mantissa | 0x800000u) >> (1 - exponent);
        return std::uint16_t(sign | ((shifted + 0x1000u) >> 13));
    }
    if (exponent >= 31)
        return std::uint16_t(sign | 0x7C00u);
    return std::uint16_t(sign | (std::uint32_t(exponent) << 10) | ((mantissa + 0x1000u) >> 13));
}

std::array<float, 3> Sub3(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

std::array<float, 3> Cross3(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

std::array<float, 3> Normalize3(const std::array<float, 3>& v,
                                const std::array<float, 3>& fallback = {0.0f, 1.0f, 0.0f}) {
    const float lenSq = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    if (lenSq < 1e-12f)
        return fallback;
    const float inv = 1.0f / std::sqrt(lenSq);
    return {v[0] * inv, v[1] * inv, v[2] * inv};
}

enum class RayPTModuleKind {
    DxilQuery,
    DxilBvh,
    DxbcBvh,
    SpirvQuery,
    SpirvBvh,
    HlslBvh
};

enum class RayPTProgramKind {
    PathTrace,
    Photon,
    Guide,
    SharcClear,
    SharcUpdate,
    SharcResolve,
    SharcRender,
};

graphics::ComputeProgramHandle
CreateRayPTComputeProgram(const unsigned char* moduleData, std::size_t moduleBytes,
                          RayPTModuleKind kind, std::string& reason,
                          RayPTProgramKind program = RayPTProgramKind::PathTrace) {
    graphics::ComputeProgramDesc desc;
    const bool photonPass = program == RayPTProgramKind::Photon;
    const bool guidePass = program == RayPTProgramKind::Guide;
    const bool sharcClear = program == RayPTProgramKind::SharcClear;
    const bool sharcUpdate = program == RayPTProgramKind::SharcUpdate;
    const bool sharcResolve = program == RayPTProgramKind::SharcResolve;
    const bool sharcRender = program == RayPTProgramKind::SharcRender;
    const auto deviceKind = graphics::SystemInfo::Current().deviceType;
    const bool d3dDevice = deviceKind == graphics::GraphicsDeviceType::Direct3D11 ||
                           deviceKind == graphics::GraphicsDeviceType::Direct3D12;
    const unsigned photonSlot = 13u;
    if (photonPass) {
        desc.name = "ray_photon_cs";
        desc.entry = "RayPhotonCS";
    } else if (guidePass) {
        desc.name = "ray_pt_guide_cs";
        desc.entry = "RayPTGuideCS";
    } else if (sharcClear) {
        desc.name = "ray_pt_sharc_clear_cs";
        desc.entry = "RayPTSharcClearCS";
    } else if (sharcResolve) {
        desc.name = "ray_pt_sharc_resolve_cs";
        desc.entry = "RayPTSharcResolveCS";
    } else if (sharcUpdate || sharcRender) {
        desc.name = sharcUpdate ? "ray_pt_sharc_update_cs" : "ray_pt_sharc_render_cs";
        desc.entry = "RayTracedPathTraceCS";
    } else {
        desc.name = kind == RayPTModuleKind::DxilQuery || kind == RayPTModuleKind::SpirvQuery
                        ? "ray_pt_path_cs"
                        : "ray_pt_path_cs_compute";
        desc.entry = "RayTracedPathTraceCS";
    }
    switch (kind) {
    case RayPTModuleKind::DxilQuery:
        desc.dxil.assign(moduleData, moduleData + moduleBytes);
        break;
    case RayPTModuleKind::DxilBvh:
        desc.dxil.assign(moduleData, moduleData + moduleBytes);
        break;
    case RayPTModuleKind::DxbcBvh:
        desc.dxbc.assign(moduleData, moduleData + moduleBytes);
        break;
    case RayPTModuleKind::SpirvQuery:
    case RayPTModuleKind::SpirvBvh:
        desc.spirv.assign(moduleData, moduleData + moduleBytes);
        break;
    case RayPTModuleKind::HlslBvh:
        desc.hlsl.assign(reinterpret_cast<const char*>(moduleData), moduleBytes);
        break;
    }
    const bool usesRayQuery =
        kind == RayPTModuleKind::DxilQuery || kind == RayPTModuleKind::SpirvQuery;
    const auto addBinding = [&](graphics::ShaderBindingKind bindingKind, unsigned slot,
                                std::size_t bytes = 0, bool readOnly = false,
                                const char* name = nullptr) {
        graphics::ShaderBinding binding;
        binding.kind = bindingKind;
        binding.slot = slot;
        binding.stages = 4;
        binding.bytes = bytes;
        binding.readOnly = readOnly;
        if (name)
            binding.name = name;
        desc.bindings.push_back(binding);
    };
    if (usesRayQuery)
        addBinding(graphics::ShaderBindingKind::AccelerationStructure, 11);
    if (sharcClear || sharcResolve) {
        addBinding(graphics::ShaderBindingKind::Constants, 2, sizeof(RayPTParamsGpu));
        for (unsigned slot : {16u, 17u, 18u})
            addBinding(graphics::ShaderBindingKind::StorageBuffer, slot);
        return graphics::Graphics::CreateComputeProgram(desc, reason);
    }
    if (guidePass) {
        addBinding(graphics::ShaderBindingKind::StorageTexture, 0);
        addBinding(graphics::ShaderBindingKind::StorageTexture, 1);
        addBinding(graphics::ShaderBindingKind::Constants, 2, sizeof(RayPTParamsGpu));
        for (unsigned slot : {3u, 4u, 5u, 6u, 7u, 8u, 10u})
            addBinding(graphics::ShaderBindingKind::StorageBuffer, slot, 0, true);
        if (!usesRayQuery)
            addBinding(graphics::ShaderBindingKind::StorageBuffer, 9, 0, true);
        addBinding(graphics::ShaderBindingKind::Texture, 15);
        return graphics::Graphics::CreateComputeProgram(desc, reason);
    }
    if (photonPass) {
        addBinding(graphics::ShaderBindingKind::Constants, 2, sizeof(RayPTParamsGpu));
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 3, 0, true);
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 5, 0, true);
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 6, 0, true);
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 7, 0, true, "gTriMaterial");
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 8, 0, true);
        if (!usesRayQuery)
            addBinding(graphics::ShaderBindingKind::StorageBuffer, 9, 0, true);
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 10, 0, true);
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 14, 0, true);
        addBinding(graphics::ShaderBindingKind::StorageBuffer, photonSlot, 0, false, "gPhotonOut");
        addBinding(graphics::ShaderBindingKind::Texture, 15);
        return graphics::Graphics::CreateComputeProgram(desc, reason);
    }
    if (!sharcUpdate) {
        addBinding(graphics::ShaderBindingKind::StorageTexture, 1);
        addBinding(graphics::ShaderBindingKind::StorageTexture, 0);
    }
    addBinding(graphics::ShaderBindingKind::Constants, 2, sizeof(RayPTParamsGpu));
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 3, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 5, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 6, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 7, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 8, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 10, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 12, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 14, 0, true);
    addBinding(graphics::ShaderBindingKind::Texture, 15);
    if (!sharcUpdate)
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 13, 0, true);
    if (sharcUpdate || sharcRender) {
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 16, 0, sharcRender);
        addBinding(graphics::ShaderBindingKind::StorageBuffer, sharcUpdate ? 17 : 18, 0,
                   sharcRender);
    }
    if (!usesRayQuery)
        addBinding(graphics::ShaderBindingKind::StorageBuffer, 9, 0, true);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

} // namespace

RayPTSceneResources::~RayPTSceneResources() {
    Release();
}

void RayPTSceneResources::Release() {
    ReleasePreviewSharc();
    if (program_) {
        graphics::Graphics::Destroy(program_);
        program_ = {};
    }
    if (photonProgram_) {
        graphics::Graphics::Destroy(photonProgram_);
        photonProgram_ = {};
    }
    ReleasePreviewGuides();
    if (photonBuffer_) {
        graphics::Graphics::Destroy(photonBuffer_);
        photonBuffer_ = {};
    }
    if (outputTexture_) {
        graphics::Graphics::Destroy(outputTexture_);
        outputTexture_ = {};
    }
    if (linearTexture_) {
        graphics::Graphics::Destroy(linearTexture_);
        linearTexture_ = {};
    }
    if (environmentBuffer_) {
        graphics::Graphics::Destroy(environmentBuffer_);
        environmentBuffer_ = {};
    }
    if (atlasTexture_) {
        graphics::Graphics::Destroy(atlasTexture_);
        atlasTexture_ = {};
    }
    atlasEnabled_ = false;
    environmentEnabled_ = false;
    lightTriangleCount_ = 0;
    lightTriangleArea_ = 0.0f;
    for (auto* buffer : {&paramsBuffer_, &positionsBuffer_, &normalsBuffer_, &uvsBuffer_,
                         &indicesBuffer_, &triangleMaterialBuffer_, &materialBuffer_, &bvhBuffer_,
                         &triangleAlbedoBuffer_, &environmentBuffer_, &lightTriangleBuffer_}) {
        if (*buffer) {
            graphics::Graphics::Destroy(*buffer);
            *buffer = {};
        }
    }
    if (tlas_) {
        graphics::Graphics::Destroy(tlas_);
        tlas_ = {};
    }
    if (blas_) {
        graphics::Graphics::Destroy(blas_);
        blas_ = {};
    }
    width_ = height_ = triangleCount_ = materialCount_ = 0;
    bvhNodeCount_ = bvhTriangleOffset_ = 0;
    triangleAlbedoEnabled_ = false;
    hasGlass_ = false;
    usesRayQuery_ = false;
    previewSamples_ = 0;
}

bool RayPTSceneResources::Build(const RayPTMesh& mesh, const std::vector<RayPTMaterial>& materials,
                                std::uint32_t width, std::uint32_t height, std::string& reason,
                                RayPTTraversal traversal) {
    Release();
    const std::size_t vertexCount = mesh.positions.size() / 3;
    const std::size_t triangleCount = mesh.indices.size() / 3;
    if (vertexCount < 3 || triangleCount == 0 || materials.empty() || !width || !height) {
        reason = "invalid_ray_pt_input";
        return false;
    }
    if (mesh.normals.size() != vertexCount * 3 || mesh.uvs.size() != vertexCount * 2 ||
        mesh.triangleMaterial.size() != triangleCount) {
        reason = "ray_pt_attribute_size_mismatch";
        return false;
    }
    const auto systemInfo = graphics::SystemInfo::Current();
    const bool deviceRayQuery = systemInfo.features.rayQuery;
    // Software adapters (llvmpipe, WARP) report inline ray query but return
    // empty traversals, which renders the background only. Auto therefore keeps
    // them on the compute BVH; an explicit RayQuery request still gets the
    // driver's answer.
    const bool softwareDevice = systemInfo.features.softwareDevice;
    if (traversal == RayPTTraversal::Auto) {
        const bool disabled = std::getenv("MDS_RT_DISABLE_RAY_QUERY") != nullptr;
        traversal = (deviceRayQuery && !softwareDevice && !disabled) ? RayPTTraversal::RayQuery
                                                                     : RayPTTraversal::ComputeBvh;
    }
    if (traversal == RayPTTraversal::RayQuery && !deviceRayQuery) {
        reason = "ray_query_not_supported";
        return false;
    }
    usesRayQuery_ = traversal == RayPTTraversal::RayQuery;
    for (std::uint32_t index : mesh.indices) {
        if (index >= vertexCount) {
            reason = "ray_pt_index_out_of_range";
            return false;
        }
    }
    for (std::uint32_t material : mesh.triangleMaterial) {
        if (material >= materials.size()) {
            reason = "ray_pt_material_out_of_range";
            return false;
        }
    }

    if (usesRayQuery_) {
        graphics::AccelerationStructureTriangleGeometry geometry;
        geometry.positions = mesh.positions.data();
        geometry.vertexCount = std::uint32_t(vertexCount);
        geometry.vertexStride = 12;
        geometry.indices = mesh.indices.data();
        geometry.indexCount = std::uint32_t(mesh.indices.size());
        geometry.opaque = true;
        blas_ = graphics::Graphics::CreateBottomLevelAS(&geometry, 1, reason);
        if (!blas_)
            return false;

        // BLAS positions are already in world space; keep the identity transform.
        graphics::AccelerationStructureInstance instance;
        instance.blas = blas_;
        instance.customIndex = 0;
        instance.mask = 0xFF;
        instance.forceOpaque = true;
        tlas_ = graphics::Graphics::CreateTopLevelAS(&instance, 1, reason);
        if (!tlas_) {
            Release();
            return false;
        }
    } else {
        const SceneBvh bvh = BuildSceneBvh(mesh.positions, mesh.indices);
        if (bvh.nodeCount == 0 || bvh.data.empty()) {
            reason = "ray_pt_bvh_build_failed";
            return false;
        }
        bvhNodeCount_ = bvh.nodeCount;
        bvhTriangleOffset_ = bvh.triangleIdOffset;
        graphics::BufferDesc bvhDesc{graphics::BufferUsage::Structured,
                                     bvh.data.size() * sizeof(float), false};
        bvhDesc.stride = 16;
        bvhBuffer_ = graphics::Graphics::CreateBuffer(
            bvhDesc, graphics::ByteView{bvh.data.data(), bvh.data.size() * sizeof(float)}, reason);
        if (!bvhBuffer_) {
            Release();
            return false;
        }
    }

    std::vector<float> positions(vertexCount * 4);
    std::vector<float> normals(vertexCount * 4);
    std::vector<float> uvs(vertexCount * 4);
    for (std::size_t i = 0; i < vertexCount; ++i) {
        positions[i * 4 + 0] = mesh.positions[i * 3 + 0];
        positions[i * 4 + 1] = mesh.positions[i * 3 + 1];
        positions[i * 4 + 2] = mesh.positions[i * 3 + 2];
        positions[i * 4 + 3] = 1.0f;
        normals[i * 4 + 0] = mesh.normals[i * 3 + 0];
        normals[i * 4 + 1] = mesh.normals[i * 3 + 1];
        normals[i * 4 + 2] = mesh.normals[i * 3 + 2];
        uvs[i * 4 + 0] = mesh.uvs[i * 2 + 0];
        uvs[i * 4 + 1] = mesh.uvs[i * 2 + 1];
    }
    constexpr std::size_t materialFloats = 7 * 4; // kMaterialStride in ray_pt_passes.hlsl
    std::vector<float> materialData(materials.size() * materialFloats, 0.0f);
    for (std::size_t i = 0; i < materials.size(); ++i) {
        const auto& m = materials[i];
        float* row = materialData.data() + i * materialFloats;
        row[0] = m.albedo[0];
        row[1] = m.albedo[1];
        row[2] = m.albedo[2];
        row[3] = std::clamp(m.smoothness, 0.0f, 1.0f);
        row[4] = m.emission[0];
        row[5] = m.emission[1];
        row[6] = m.emission[2];
        row[7] = m.emissionScale;
        row[8] = std::clamp(m.metallic, 0.0f, 1.0f);
        row[9] = std::clamp(m.ior, 1.0f, 3.0f);
        row[10] = m.transmission > 0.5f ? 1.0f : 0.0f;
        row[11] = std::clamp(m.roughness, 0.0f, 1.0f);
        row[12] = (std::max)(0.0f, m.extinction[0]);
        row[13] = (std::max)(0.0f, m.extinction[1]);
        row[14] = (std::max)(0.0f, m.extinction[2]);
        row[15] = m.checker ? 1.0f : 0.0f;
        row[16] = std::clamp(m.opacity, 0.0f, 1.0f);
        row[17] = m.atlas ? 1.0f : 0.0f;
        row[18] = m.oneSidedEmission ? 1.0f : 0.0f;
        row[19] = (std::max)(0.0f, m.abbeNumber);
        row[20] = m.checkerColor[0];
        row[21] = m.checkerColor[1];
        row[22] = m.checkerColor[2];
        row[23] = m.checkerScale;
        std::copy(m.atlasRect.begin(), m.atlasRect.end(), row + 24);
    }

    const auto createStorage = [&](const void* data, std::size_t bytes, std::uint32_t stride,
                                   graphics::GraphicsBufferHandle& out) {
        graphics::BufferDesc desc{graphics::BufferUsage::Structured, bytes, false};
        desc.stride = stride;
        out = graphics::Graphics::CreateBuffer(desc, graphics::ByteView{data, bytes}, reason);
        return bool(out);
    };
    if (!createStorage(positions.data(), positions.size() * sizeof(float), 16, positionsBuffer_) ||
        !createStorage(normals.data(), normals.size() * sizeof(float), 16, normalsBuffer_) ||
        !createStorage(uvs.data(), uvs.size() * sizeof(float), 16, uvsBuffer_) ||
        !createStorage(mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t), 4,
                       indicesBuffer_) ||
        !createStorage(mesh.triangleMaterial.data(),
                       mesh.triangleMaterial.size() * sizeof(std::uint32_t), 4,
                       triangleMaterialBuffer_) ||
        !createStorage(materialData.data(), materialData.size() * sizeof(float), 16,
                       materialBuffer_)) {
        Release();
        return false;
    }

    std::vector<float> triangleAlbedos(triangleCount * 4, 0.0f);
    bool hasTriangleAlbedos = false;
    if (!mesh.triangleAlbedos.empty()) {
        if (mesh.triangleAlbedos.size() != triangleCount * 3) {
            reason = "ray_pt_triangle_albedo_size_mismatch";
            Release();
            return false;
        }
        hasTriangleAlbedos = true;
        for (std::size_t i = 0; i < triangleCount; ++i) {
            triangleAlbedos[i * 4 + 0] = mesh.triangleAlbedos[i * 3 + 0];
            triangleAlbedos[i * 4 + 1] = mesh.triangleAlbedos[i * 3 + 1];
            triangleAlbedos[i * 4 + 2] = mesh.triangleAlbedos[i * 3 + 2];
        }
    }
    {
        graphics::BufferDesc desc{graphics::BufferUsage::Structured,
                                  triangleAlbedos.size() * sizeof(float), false};
        desc.stride = 16;
        triangleAlbedoBuffer_ = graphics::Graphics::CreateBuffer(
            desc,
            graphics::ByteView{triangleAlbedos.data(), triangleAlbedos.size() * sizeof(float)},
            reason);
        if (!triangleAlbedoBuffer_) {
            Release();
            return false;
        }
    }
    triangleAlbedoEnabled_ = hasTriangleAlbedos;

    if (!atlasRgba_.empty() && atlasWidth_ && atlasHeight_) {
        atlasTexture_ = graphics::Graphics::CreateTexture(
            graphics::TextureDesc{atlasWidth_, atlasHeight_, graphics::GraphicsFormat::Rgba8Unorm},
            graphics::ByteView{atlasRgba_.data(), atlasRgba_.size()}, reason);
        if (!atlasTexture_) {
            Release();
            return false;
        }
        atlasEnabled_ = true;
    } else {
        std::vector<std::uint8_t> dummy(4, 0);
        atlasWidth_ = atlasHeight_ = 1;
        atlasTexture_ = graphics::Graphics::CreateTexture(
            graphics::TextureDesc{1, 1, graphics::GraphicsFormat::Rgba8Unorm},
            graphics::ByteView{dummy.data(), dummy.size()}, reason);
        if (!atlasTexture_) {
            Release();
            return false;
        }
        atlasEnabled_ = false;
    }

    RayPTParamsGpu zeroParams{};
    paramsBuffer_ = graphics::Graphics::CreateBuffer(
        graphics::BufferDesc{graphics::BufferUsage::Constant, sizeof(RayPTParamsGpu), true},
        graphics::ByteView{&zeroParams, sizeof(zeroParams)}, reason);
    if (!paramsBuffer_) {
        Release();
        return false;
    }

    outputTexture_ = graphics::Graphics::CreateComputeTexture(
        graphics::ComputeTextureDesc{width, height, graphics::GraphicsFormat::Rgba8Unorm}, reason);
    if (!outputTexture_) {
        Release();
        return false;
    }

    std::vector<float> lightTriangleData;
    lightTriangleCount_ = 0;
    lightTriangleArea_ = 0.0f;
    {
        float cumulative = 0.0f;
        lightTriangleData.reserve(lightTriangles_.size() * 16);
        for (const auto& light : lightTriangles_) {
            const float ax = light.p1[0] - light.p0[0];
            const float ay = light.p1[1] - light.p0[1];
            const float az = light.p1[2] - light.p0[2];
            const float bx = light.p2[0] - light.p0[0];
            const float by = light.p2[1] - light.p0[1];
            const float bz = light.p2[2] - light.p0[2];
            const float cx = ay * bz - az * by;
            const float cy = az * bx - ax * bz;
            const float cz = ax * by - ay * bx;
            const float area = 0.5f * std::sqrt(cx * cx + cy * cy + cz * cz);
            if (!(area > 1e-9f))
                continue;
            cumulative += area;
            const float row[16] = {light.p0[0],       light.p0[1],
                                   light.p0[2],       cumulative,
                                   light.p1[0],       light.p1[1],
                                   light.p1[2],       light.doubleSided ? 1.0f : 0.0f,
                                   light.p2[0],       light.p2[1],
                                   light.p2[2],       area,
                                   light.emission[0], light.emission[1],
                                   light.emission[2], 0.0f};
            lightTriangleData.insert(lightTriangleData.end(), row, row + 16);
        }
        lightTriangleCount_ = std::uint32_t(lightTriangleData.size() / 16);
        lightTriangleArea_ = cumulative;
        if (lightTriangleData.empty())
            lightTriangleData.assign(16, 0.0f);
    }
    if (std::getenv("MDS_RAY_PT_DEBUG"))
        std::fprintf(stderr, "ray_pt: triangles=%zu materials=%zu lightTris=%u lightArea=%g\n",
                     triangleCount, materials.size(), lightTriangleCount_,
                     double(lightTriangleArea_));
    {
        graphics::BufferDesc desc{graphics::BufferUsage::Structured,
                                  lightTriangleData.size() * sizeof(float), false};
        desc.stride = 16;
        lightTriangleBuffer_ = graphics::Graphics::CreateBuffer(
            desc,
            graphics::ByteView{lightTriangleData.data(), lightTriangleData.size() * sizeof(float)},
            reason);
        if (!lightTriangleBuffer_) {
            Release();
            return false;
        }
    }

    std::vector<float> environmentPixels;
    std::uint32_t environmentWidth = environmentWidth_;
    std::uint32_t environmentHeight = environmentHeight_;
    if (environmentWidth_ && environmentHeight_ &&
        environmentRgb_.size() == std::size_t(environmentWidth_) * environmentHeight_ * 3) {
        environmentPixels.resize(std::size_t(environmentWidth_) * environmentHeight_ * 4, 1.0f);
        for (std::size_t i = 0; i < std::size_t(environmentWidth_) * environmentHeight_; ++i) {
            environmentPixels[i * 4 + 0] = environmentRgb_[i * 3 + 0];
            environmentPixels[i * 4 + 1] = environmentRgb_[i * 3 + 1];
            environmentPixels[i * 4 + 2] = environmentRgb_[i * 3 + 2];
        }
        environmentEnabled_ = true;
    } else {
        environmentPixels.assign(4, 0.0f);
        environmentWidth = environmentHeight = 1;
        environmentEnabled_ = false;
    }
    {
        graphics::BufferDesc envDesc{graphics::BufferUsage::Structured,
                                     environmentPixels.size() * sizeof(float), false};
        envDesc.stride = 16;
        environmentBuffer_ = graphics::Graphics::CreateBuffer(
            envDesc,
            graphics::ByteView{environmentPixels.data(), environmentPixels.size() * sizeof(float)},
            reason);
        if (!environmentBuffer_) {
            Release();
            return false;
        }
    }

    linearTexture_ = graphics::Graphics::CreateComputeTexture(
        graphics::ComputeTextureDesc{width, height, graphics::GraphicsFormat::Rgba16Float}, reason);
    if (!linearTexture_) {
        Release();
        return false;
    }

    // Screen-space caustic splat buffer (legacy worker's particle buffer).
    {
        const std::size_t bytes = std::size_t(width) * height * 4u * sizeof(float);
        std::vector<float> zeros(bytes / sizeof(float), 0.0f);
        graphics::BufferDesc desc{graphics::BufferUsage::Structured, bytes, false};
        desc.stride = 16;
        photonBuffer_ =
            graphics::Graphics::CreateBuffer(desc, graphics::ByteView{zeros.data(), bytes}, reason);
        if (!photonBuffer_) {
            Release();
            return false;
        }
    }

    const auto deviceType = graphics::SystemInfo::Current().deviceType;
    const bool d3d = deviceType == graphics::GraphicsDeviceType::Direct3D12 ||
                     deviceType == graphics::GraphicsDeviceType::Direct3D11;
    if (usesRayQuery_) {
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
        if (d3d)
            program_ = CreateRayPTComputeProgram(ray_pt_path_cs, sizeof(ray_pt_path_cs),
                                                 RayPTModuleKind::DxilQuery, reason);
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        if (!d3d)
            program_ = CreateRayPTComputeProgram(
                reinterpret_cast<const unsigned char*>(rhi::spirv::ray_pt_path_cs),
                sizeof(rhi::spirv::ray_pt_path_cs), RayPTModuleKind::SpirvQuery, reason);
#endif
    } else {
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
        if (deviceType == graphics::GraphicsDeviceType::Direct3D12)
            program_ = CreateRayPTComputeProgram(ray_pt_compute_dxil, sizeof(ray_pt_compute_dxil),
                                                 RayPTModuleKind::DxilBvh, reason);
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
        if (deviceType == graphics::GraphicsDeviceType::Direct3D11)
            program_ = CreateRayPTComputeProgram(ray_pt_compute_dxbc, sizeof(ray_pt_compute_dxbc),
                                                 RayPTModuleKind::DxbcBvh, reason);
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
        if (!program_ && d3d)
            program_ = CreateRayPTComputeProgram(rhi::hlsl::ray_pt_compute_cs,
                                                 rhi::hlsl::ray_pt_compute_cs_size,
                                                 RayPTModuleKind::HlslBvh, reason);
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        if (!d3d)
            program_ = CreateRayPTComputeProgram(
                reinterpret_cast<const unsigned char*>(rhi::spirv::ray_pt_path_cs_compute),
                sizeof(rhi::spirv::ray_pt_path_cs_compute), RayPTModuleKind::SpirvBvh, reason);
#endif
    }
    if (!program_) {
        // Query mode needs DXIL (D3D12) or SPIR-V (Vulkan); BVH mode needs the
        // embedded HLSL (D3D) or the SPIR-V compute variant (Vulkan).
        if (reason.empty())
            reason = usesRayQuery_ ? "ray_pt_requires_ray_query_backend"
                                   : "ray_pt_requires_compute_backend";
        Release();
        return false;
    }
    // Caustic photon kernel: same traversal family, RayPhotonCS entry. D3D11
    // consumes the build-time FXC DXBC variant; its reflection names keep the
    // portable photon slot 13 while the native splat UAV is u7 (and the
    // read-only gTriMaterial buffer stays on t7). D3D12 remains disabled
    // until its DXIL path can resolve those names without DXBC reflection.
    if (deviceType == graphics::GraphicsDeviceType::Direct3D11) {
#if defined(MIKUDANCESTUDIO_RAY_DXBC)
        photonProgram_ =
            CreateRayPTComputeProgram(ray_photon_compute_dxbc, sizeof(ray_photon_compute_dxbc),
                                      RayPTModuleKind::DxbcBvh, reason, RayPTProgramKind::Photon);
#endif
    } else if (deviceType == graphics::GraphicsDeviceType::Direct3D12) {
        photonProgram_ = {};
    } else if (usesRayQuery_) {
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
        if (d3d)
            photonProgram_ = CreateRayPTComputeProgram(
                ray_photon_query_cs, sizeof(ray_photon_query_cs), RayPTModuleKind::DxilQuery,
                reason, RayPTProgramKind::Photon);
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        if (!d3d)
            photonProgram_ = CreateRayPTComputeProgram(
                reinterpret_cast<const unsigned char*>(rhi::spirv::ray_photon_cs),
                sizeof(rhi::spirv::ray_photon_cs), RayPTModuleKind::SpirvQuery, reason,
                RayPTProgramKind::Photon);
#endif
    } else {
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
        if (d3d)
            photonProgram_ = CreateRayPTComputeProgram(
                rhi::hlsl::ray_photon_compute_cs, rhi::hlsl::ray_photon_compute_cs_size,
                RayPTModuleKind::HlslBvh, reason, RayPTProgramKind::Photon);
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        if (!d3d)
            photonProgram_ = CreateRayPTComputeProgram(
                reinterpret_cast<const unsigned char*>(rhi::spirv::ray_photon_cs_compute),
                sizeof(rhi::spirv::ray_photon_cs_compute), RayPTModuleKind::SpirvBvh, reason,
                RayPTProgramKind::Photon);
#endif
    }
    // A missing photon program only disables caustics; the path tracer is still
    // complete without it.
    if (std::getenv("MDS_RAY_PT_DEBUG")) {
        if (photonProgram_)
            std::fprintf(stderr, "ray_pt: photon program enabled\n");
        else
            std::fprintf(stderr, "ray_pt: photon program unavailable: %s\n",
                         reason.empty() ? "unspecified" : reason.c_str());
    }
    if (!photonProgram_)
        reason.clear();

    // Bounding sphere of the transmission geometry: the photon pass aims its
    // particles there, mirroring the legacy optical-chain launch.
    {
        double lo[3] = {1e30, 1e30, 1e30};
        double hi[3] = {-1e30, -1e30, -1e30};
        bool any = false;
        for (std::size_t i = 0; i < mesh.indices.size() / 3; ++i) {
            const std::uint32_t material = mesh.triangleMaterial[i];
            if (material >= materials.size() || materials[material].transmission <= 0.5f)
                continue;
            for (int corner = 0; corner < 3; ++corner) {
                const std::uint32_t vertex = mesh.indices[i * 3 + corner];
                for (int axis = 0; axis < 3; ++axis) {
                    const double value = mesh.positions[vertex * 3 + axis];
                    lo[axis] = (std::min)(lo[axis], value);
                    hi[axis] = (std::max)(hi[axis], value);
                }
            }
            any = true;
        }
        if (any) {
            double centre[3];
            double radiusSq = 0.0;
            for (int axis = 0; axis < 3; ++axis)
                centre[axis] = (lo[axis] + hi[axis]) * 0.5;
            for (int axis = 0; axis < 3; ++axis)
                radiusSq += (hi[axis] - centre[axis]) * (hi[axis] - centre[axis]);
            photonFocus_ = {float(centre[0]), float(centre[1]), float(centre[2]),
                            float(std::sqrt(radiusSq))};
        } else {
            photonFocus_ = {0.0f, 0.0f, 0.0f, 0.0f};
        }
    }
    width_ = width;
    height_ = height;
    triangleCount_ = std::uint32_t(triangleCount);
    materialCount_ = std::uint32_t(materials.size());
    hasGlass_ = false;
    for (const auto& material : materials) {
        if (material.transmission > 0.5f) {
            hasGlass_ = true;
            break;
        }
    }
    reason.clear();
    return true;
}

bool RayPTSceneResources::UpdateParams(const RayPTCamera& camera, const RayPTSky& sky,
                                       const std::vector<RayPTAreaLight>& lights,
                                       const RayPTOptions& options, std::string& reason) {
    return UpdateParamsInternal(camera, sky, lights, options, 0, reason);
}

bool RayPTSceneResources::UpdateParamsInternal(const RayPTCamera& camera, const RayPTSky& sky,
                                               const std::vector<RayPTAreaLight>& lights,
                                               const RayPTOptions& options,
                                               std::uint32_t accumulatedSamples,
                                               std::string& reason) {
    if (!paramsBuffer_ || !width_ || !height_) {
        reason = "ray_pt_resources_not_built";
        return false;
    }
    const auto forward = Normalize3(Sub3(camera.target, camera.eye), {0.0f, 0.0f, 1.0f});
    const auto right = Normalize3(Cross3(camera.up, forward), {1.0f, 0.0f, 0.0f});
    const auto up = Normalize3(Cross3(forward, right), {0.0f, 1.0f, 0.0f});
    const auto sun = Normalize3(sky.sunDirection, {0.5f, 1.0f, -0.5f});

    RayPTParamsGpu params{};
    params.camEyeTan[0] = camera.eye[0];
    params.camEyeTan[1] = camera.eye[1];
    params.camEyeTan[2] = camera.eye[2];
    params.camEyeTan[3] = std::tan(camera.fovYRadians * 0.5f);
    params.camRightAspect[0] = right[0];
    params.camRightAspect[1] = right[1];
    params.camRightAspect[2] = right[2];
    params.camRightAspect[3] = float(width_) / float(height_);
    params.camUpWidth[0] = up[0];
    params.camUpWidth[1] = up[1];
    params.camUpWidth[2] = up[2];
    params.camUpWidth[3] = float(width_);
    params.camForwardHeight[0] = forward[0];
    params.camForwardHeight[1] = forward[1];
    params.camForwardHeight[2] = forward[2];
    params.camForwardHeight[3] = float(height_);
    params.skyZenith[0] = sky.zenith[0];
    params.skyZenith[1] = sky.zenith[1];
    params.skyZenith[2] = sky.zenith[2];
    params.skyZenith[3] = sky.intensity;
    params.skyHorizon[0] = sky.horizon[0];
    params.skyHorizon[1] = sky.horizon[1];
    params.skyHorizon[2] = sky.horizon[2];
    params.skyGround[0] = sky.ground[0];
    params.skyGround[1] = sky.ground[1];
    params.skyGround[2] = sky.ground[2];
    params.sunDir[0] = sun[0];
    params.sunDir[1] = sun[1];
    params.sunDir[2] = sun[2];
    params.sunDir[3] = (std::max)(0.0f, sky.sunIntensity);
    params.sunColor[0] = sky.sunColor[0];
    params.sunColor[1] = sky.sunColor[1];
    params.sunColor[2] = sky.sunColor[2];
    params.sunColor[3] = options.exposure;
    transparentBackground_ = options.transparentBackground;
    maxRadiance_ = options.maxSampleRadiance;
    params.counts[0] = (std::max)(1u, options.samplesPerPixel);
    params.counts[1] = options.maxOpaqueBounces;
    params.counts[2] = options.maxTransparentBounces;
    params.counts[3] = options.seed + accumulatedSamples;
    const std::uint32_t lightCount = std::min<std::uint32_t>(4, std::uint32_t(lights.size()));
    params.lightCount[0] = lightCount;
    for (std::uint32_t i = 0; i < lightCount; ++i) {
        const auto& light = lights[i];
        for (int c = 0; c < 3; ++c) {
            params.lightCorner[i][c] = light.corner[c];
            params.lightU[i][c] = light.edgeU[c];
            params.lightV[i][c] = light.edgeV[c];
            params.lightEmission[i][c] = light.emission[c];
            params.lightNormal[i][c] = light.normal[c];
        }
    }
    params.bvhInfo[0] = bvhNodeCount_;
    params.bvhInfo[1] = triangleAlbedoEnabled_ ? 1u : 0u;
    params.bvhInfo[2] = bvhTriangleOffset_;
    params.bvhInfo[3] = accumulatedSamples;
    params.lightTri[0] = float(lightTriangleCount_);
    params.lightTri[1] = lightTriangleArea_;
    params.atlasInfo[0] = atlasEnabled_ ? atlasWidth_ : 0u;
    params.atlasInfo[1] = atlasEnabled_ ? atlasHeight_ : 0u;
    params.atlasInfo[2] = atlasEnabled_ ? 1u : 0u;
    params.atlasInfo[3] = transparentBackground_ ? 1u : 0u;
    params.envInfo[0] = environmentEnabled_ ? 1u : 0u;
    std::memcpy(&params.envInfo[3], &maxRadiance_, sizeof(maxRadiance_));
    params.envInfo[1] = environmentWidth_;
    params.envInfo[2] = environmentHeight_;
    const std::uint32_t spotCount = std::min<std::uint32_t>(4, std::uint32_t(spotLights_.size()));
    params.spotCount[0] = spotCount;
    for (std::uint32_t i = 0; i < spotCount; ++i) {
        const auto& light = spotLights_[i];
        params.spotPos[i][0] = light.position[0];
        params.spotPos[i][1] = light.position[1];
        params.spotPos[i][2] = light.position[2];
        params.spotPos[i][3] = light.range;
        params.spotDir[i][0] = light.direction[0];
        params.spotDir[i][1] = light.direction[1];
        params.spotDir[i][2] = light.direction[2];
        params.spotDir[i][3] = light.castShadow ? 1.0f : 0.0f;
        params.spotColor[i][0] = light.color[0] * light.intensity;
        params.spotColor[i][1] = light.color[1] * light.intensity;
        params.spotColor[i][2] = light.color[2] * light.intensity;
        params.spotCone[i][0] = light.innerConeCos;
        params.spotCone[i][1] = light.outerConeCos;
    }
    // Caustic photon dispatch: the camera pass adds the splats when x > 0.
    params.photonInfo[0] = photonSamples_;
    params.photonInfo[1] = photonClear_ ? 1u : 0u;
    params.photonInfo[2] = photonSeed_;
    const std::uint32_t photonCount =
        (std::max)(1u, photonSamples_ * (std::max)(1u, width_) * (std::max)(1u, height_));
    params.photonScale[0] = photonSamples_ ? 1.0f / float(photonCount) : 0.0f;
    // The particle transport deposits with its own jacobian in the legacy worker,
    // so the kernel-density normalisation here needs one empirical gain.
    static const float photonSplatScale = [] {
        const char* value = std::getenv("MDS_SCHEME3_PHOTON_SPLAT");
        return value ? float(std::atof(value)) : 10.0f;
    }();
    params.photonScale[1] = photonSamples_ ? photonSplatScale : 0.0f;
    static const float photonRadius = [] {
        const char* value = std::getenv("MDS_SCHEME3_PHOTON_RADIUS");
        return value ? float(std::atof(value)) : 1.0f;
    }();
    params.photonScale[2] = photonRadius;
    params.photonFocus[0] = photonFocus_[0];
    params.photonFocus[1] = photonFocus_[1];
    params.photonFocus[2] = photonFocus_[2];
    params.photonFocus[3] = photonFocus_[3];
    if (std::getenv("MDS_RAY_PT_DEBUG"))
        std::fprintf(stderr,
                     "ray_pt: params photonSamples=%u clear=%u seed=%u focus=%g lightTris=%u\n",
                     photonSamples_, photonClear_ ? 1u : 0u, photonSeed_, photonFocus_[3],
                     lightTriangleCount_);
    params.cameraMisc[0] = (std::max)(0.0f, camera.orthographicHalfHeight);
    // y: solar angular radius in radians (0 = delta sun).
    params.cameraMisc[1] = (std::max)(0.0f, sky.sunAngularRadius);
    // w: glass scenes use the reference camera sequence and glint pilot.
    params.cameraMisc[3] = hasGlass_ ? 1.0f : 0.0f;
#if defined(MDS_SHARC_SDK)
    if (HasPreviewSharc()) {
        if (!sharcFrames_)
            sharcAnchor_ = camera.eye;
        std::copy(sharcAnchor_.begin(), sharcAnchor_.end(), params.sharcAnchor);
        params.sharcInfo[0] = sharcFrames_;
        params.sharcInfo[1] = sharcTileSide_;
        params.sharcInfo[2] = kSharcCapacity;
    }
#endif
    return graphics::Graphics::WriteBuffer(paramsBuffer_,
                                           graphics::ByteView{&params, sizeof(params)}, reason);
}

bool RayPTSceneResources::AdvancePreview(const RayPTCamera& camera, const RayPTSky& sky,
                                         const std::vector<RayPTAreaLight>& lights,
                                         const RayPTOptions& options, std::string& reason) {
    if (!UpdateParamsInternal(camera, sky, lights, options, previewSamples_, reason))
        return false;
    previewSamples_ += (std::max)(1u, options.samplesPerPixel);
    return true;
}

void RayPTSceneResources::ResetPreview() {
    previewSamples_ = 0;
}

bool RayPTSceneResources::EnablePreviewSharc(std::string& reason) {
    reason.clear();
#if defined(MDS_SHARC_SDK) && defined(MIKUDANCESTUDIO_RAY_SPIRV)
    if (HasPreviewSharc())
        return true;
    if (!Valid()) {
        reason = "sharc_preview_scene_unavailable";
        return false;
    }
    const auto& info = graphics::SystemInfo::Current();
    if (info.deviceType != graphics::GraphicsDeviceType::Vulkan ||
        !info.features.shaderInt64Atomics || !info.features.shaderFloat16Storage) {
        reason = "sharc_requires_vulkan_int64_atomics_and_float16_storage";
        return false;
    }

    // Limit update traffic and the SDK's integer per-slot radiance sum, even at
    // very high resolutions. Each tile emits at most one cache sample.
    while (std::uint64_t(DivRoundUp(width_, sharcTileSide_)) * DivRoundUp(height_, sharcTileSide_) >
           131072u)
        sharcTileSide_ *= 2;

    const auto createBuffer = [&](std::size_t stride) {
        graphics::BufferDesc desc{graphics::BufferUsage::Structured, kSharcCapacity * stride,
                                  false};
        desc.stride = stride;
        return graphics::Graphics::CreateBuffer(desc, {}, reason);
    };
    const auto createProgram = [&](const auto& module, RayPTProgramKind kind, bool rayQuery) {
        return CreateRayPTComputeProgram(
            reinterpret_cast<const unsigned char*>(module), sizeof(module),
            rayQuery ? RayPTModuleKind::SpirvQuery : RayPTModuleKind::SpirvBvh, reason, kind);
    };
    const auto createPathVariant = [&](const auto& query, const auto& bvh, RayPTProgramKind kind) {
        return usesRayQuery_ ? createProgram(query, kind, true) : createProgram(bvh, kind, false);
    };
    using namespace rhi::spirv;
    if (!(sharcKeys_ = createBuffer(8)) || !(sharcAccumulation_ = createBuffer(16)) ||
        !(sharcResolved_ = createBuffer(16)) ||
        !(sharcClearProgram_ =
              createProgram(ray_pt_sharc_clear_cs, RayPTProgramKind::SharcClear, false)) ||
        !(sharcResolveProgram_ =
              createProgram(ray_pt_sharc_resolve_cs, RayPTProgramKind::SharcResolve, false)) ||
        !(sharcUpdateProgram_ =
              createPathVariant(ray_pt_sharc_update_cs, ray_pt_sharc_update_cs_compute,
                                RayPTProgramKind::SharcUpdate)) ||
        !(sharcRenderProgram_ =
              createPathVariant(ray_pt_sharc_render_cs, ray_pt_sharc_render_cs_compute,
                                RayPTProgramKind::SharcRender))) {
        ReleasePreviewSharc();
        return false;
    }
    return true;
#else
    reason = "sharc_sdk_not_configured";
    return false;
#endif
}

void RayPTSceneResources::ReleasePreviewSharc() {
    for (auto* program :
         {&sharcClearProgram_, &sharcUpdateProgram_, &sharcResolveProgram_, &sharcRenderProgram_}) {
        if (*program)
            graphics::Graphics::Destroy(*program);
        *program = {};
    }
    for (auto* buffer : {&sharcKeys_, &sharcAccumulation_, &sharcResolved_}) {
        if (*buffer)
            graphics::Graphics::Destroy(*buffer);
        *buffer = {};
    }
    ResetPreviewSharc();
    sharcTileSide_ = 4;
}

bool RayPTSceneResources::EnablePreviewGuides(std::string& reason) {
    reason.clear();
    if (!Valid()) {
        reason = "ray_pt_guide_scene_unavailable";
        return false;
    }
    if (guideProgram_)
        return true;

    const auto deviceType = graphics::SystemInfo::Current().deviceType;
    const bool d3d = deviceType == graphics::GraphicsDeviceType::Direct3D12 ||
                     deviceType == graphics::GraphicsDeviceType::Direct3D11;
    constexpr auto kind = RayPTProgramKind::Guide;
    graphics::ComputeProgramHandle program;
    if (d3d) {
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
        if (usesRayQuery_)
            program =
                CreateRayPTComputeProgram(ray_pt_guide_query_cs, sizeof(ray_pt_guide_query_cs),
                                          RayPTModuleKind::DxilQuery, reason, kind);
        else
            program = CreateRayPTComputeProgram(rhi::hlsl::ray_pt_compute_cs,
                                                rhi::hlsl::ray_pt_compute_cs_size,
                                                RayPTModuleKind::HlslBvh, reason, kind);
#endif
    } else {
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
        if (usesRayQuery_)
            program = CreateRayPTComputeProgram(
                reinterpret_cast<const unsigned char*>(rhi::spirv::ray_pt_guide_cs),
                sizeof(rhi::spirv::ray_pt_guide_cs), RayPTModuleKind::SpirvQuery, reason, kind);
        else
            program = CreateRayPTComputeProgram(
                reinterpret_cast<const unsigned char*>(rhi::spirv::ray_pt_guide_cs_compute),
                sizeof(rhi::spirv::ray_pt_guide_cs_compute), RayPTModuleKind::SpirvBvh, reason,
                kind);
#endif
    }
    if (!program) {
        if (reason.empty())
            reason = "ray_pt_guide_program_unavailable";
        return false;
    }

    using graphics::Graphics;
    const graphics::ComputeTextureDesc desc{width_, height_, graphics::GraphicsFormat::Rgba16Float};
    const auto position = Graphics::CreateComputeTexture(desc, reason);
    const auto normal =
        position ? Graphics::CreateComputeTexture(desc, reason) : graphics::ComputeTextureHandle{};
    if (!normal) {
        if (position)
            Graphics::Destroy(position);
        Graphics::Destroy(program);
        if (reason.empty())
            reason = "ray_pt_guide_texture_unavailable";
        return false;
    }
    guidePosition_ = position;
    guideNormal_ = normal;
    guideProgram_ = program;
    return true;
}

void RayPTSceneResources::ReleasePreviewGuides() {
    if (guideProgram_) {
        graphics::Graphics::Destroy(guideProgram_);
        guideProgram_ = {};
    }
    for (auto* texture : {&guidePosition_, &guideNormal_}) {
        if (*texture) {
            graphics::Graphics::Destroy(*texture);
            *texture = {};
        }
    }
}

bool RayPTSceneResources::ReadOutputRgba(std::vector<std::uint8_t>& outRgba,
                                         std::string& reason) const {
    if (!outputTexture_ || !width_ || !height_) {
        reason = "ray_pt_output_unavailable";
        return false;
    }
    const std::size_t rowPitch = std::size_t(width_) * 4;
    outRgba.resize(rowPitch * height_);
    return graphics::Graphics::ReadComputeTexture(outputTexture_, outRgba.data(), rowPitch,
                                                  outRgba.size(), reason);
}

bool RayPTSceneResources::ReadOutputLinear(std::vector<float>& outRgb, std::string& reason) const {
    if (!linearTexture_ || !width_ || !height_) {
        reason = "ray_pt_linear_output_unavailable";
        return false;
    }
    const std::size_t rowPitch = std::size_t(width_) * 4 * sizeof(std::uint16_t);
    std::vector<std::uint8_t> raw(rowPitch * height_);
    if (!graphics::Graphics::ReadComputeTexture(linearTexture_, raw.data(), rowPitch, raw.size(),
                                                reason))
        return false;
    outRgb.resize(std::size_t(width_) * height_ * 3);
    // Convert row by row: half RGBA -> float RGB.
    for (std::uint32_t y = 0; y < height_; ++y) {
        const auto* row =
            reinterpret_cast<const std::uint16_t*>(raw.data() + std::size_t(y) * rowPitch);
        for (std::uint32_t x = 0; x < width_; ++x) {
            const std::size_t dst = (std::size_t(y) * width_ + x) * 3;
            outRgb[dst + 0] = HalfToFloat(row[x * 4 + 0]);
            outRgb[dst + 1] = HalfToFloat(row[x * 4 + 1]);
            outRgb[dst + 2] = HalfToFloat(row[x * 4 + 2]);
        }
    }
    reason.clear();
    return true;
}

struct RayPTSharcGraphAccess {
    static void Import(graphics::RenderGraph& graph, const RayPTSceneResources& resources,
                       RayPTGraphHandles& handles) {
        handles.sharcKeys = graph.ImportBuffer(resources.sharcKeys_);
        handles.sharcAccumulation = graph.ImportBuffer(resources.sharcAccumulation_);
        handles.sharcResolved = graph.ImportBuffer(resources.sharcResolved_);
    }

    static graphics::ComputeProgramHandle Program(const RayPTSceneResources& resources,
                                                  RayPTSharcStage stage) {
        switch (stage) {
        case RayPTSharcStage::Clear:
            return resources.sharcClearProgram_;
        case RayPTSharcStage::Update:
            return resources.sharcUpdateProgram_;
        case RayPTSharcStage::Resolve:
            return resources.sharcResolveProgram_;
        }
        return {};
    }

    static graphics::ComputeProgramHandle RenderProgram(const RayPTSceneResources& resources) {
        return resources.sharcRenderProgram_;
    }

    static std::uint32_t TileSide(const RayPTSceneResources& resources) {
        return resources.sharcTileSide_;
    }
};

RayPTGraphHandles ImportRayPTResources(graphics::RenderGraph& graph,
                                       const RayPTSceneResources& resources, bool importGuides,
                                       bool importSharc) {
    RayPTGraphHandles handles;
    if (resources.UsesRayQuery())
        handles.tlas = graph.ImportAccelerationStructure(resources.Tlas());
    handles.outputTexture = graph.ImportComputeTexture(resources.OutputTexture());
    handles.linearTexture = graph.ImportComputeTexture(resources.LinearTexture());
    handles.paramsBuffer = graph.ImportBuffer(resources.ParamsBuffer());
    handles.positionsBuffer = graph.ImportBuffer(resources.PositionsBuffer());
    handles.normalsBuffer = graph.ImportBuffer(resources.NormalsBuffer());
    handles.uvsBuffer = graph.ImportBuffer(resources.UvsBuffer());
    handles.indicesBuffer = graph.ImportBuffer(resources.IndicesBuffer());
    handles.triangleMaterialBuffer = graph.ImportBuffer(resources.TriangleMaterialBuffer());
    handles.materialBuffer = graph.ImportBuffer(resources.MaterialBuffer());
    if (resources.BvhBuffer())
        handles.bvhBuffer = graph.ImportBuffer(resources.BvhBuffer());
    handles.triangleAlbedoBuffer = graph.ImportBuffer(resources.TriangleAlbedoBuffer());
    handles.environmentBuffer = graph.ImportBuffer(resources.EnvironmentBuffer());
    handles.lightTriangleBuffer = graph.ImportBuffer(resources.LightTriangleBuffer());
    handles.photonBuffer = graph.ImportBuffer(resources.PhotonBuffer());
    handles.atlasTexture = graph.ImportTexture(resources.AtlasTexture());
    if (importGuides && resources.GuideProgram()) {
        handles.guidePosition = graph.ImportComputeTexture(resources.GuidePosition());
        handles.guideNormal = graph.ImportComputeTexture(resources.GuideNormal());
    }
    if (importSharc && resources.HasPreviewSharc())
        RayPTSharcGraphAccess::Import(graph, resources, handles);
    return handles;
}

RayTracedPhotonPass::RayTracedPhotonPass(const RayPTSceneResources& resources,
                                         RayPTGraphHandles handles)
    : resources_(resources), handles_(handles) {
}

void RayTracedPhotonPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    graphics::RenderGraphComputeBindings bindings;
    if (resources_.UsesRayQuery())
        bindings.accelerationStructures.push_back({11, handles_.tlas});
    bindings.buffers.push_back({2, handles_.paramsBuffer});
    bindings.buffers.push_back({3, handles_.positionsBuffer});
    bindings.buffers.push_back({4, handles_.normalsBuffer});
    bindings.buffers.push_back({5, handles_.uvsBuffer});
    bindings.buffers.push_back({6, handles_.indicesBuffer});
    bindings.buffers.push_back({7, handles_.triangleMaterialBuffer});
    bindings.buffers.push_back({8, handles_.materialBuffer});
    bindings.buffers.push_back({10, handles_.triangleAlbedoBuffer});
    bindings.buffers.push_back({14, handles_.lightTriangleBuffer});
    bindings.buffers.push_back({resources_.PhotonSlot(), handles_.photonBuffer});
    bindings.graphTextures.push_back({15, handles_.atlasTexture});
    if (!resources_.UsesRayQuery())
        bindings.buffers.push_back({9, handles_.bvhBuffer});
    const std::uint32_t groupsX = (resources_.Width() + 7u) / 8u;
    const std::uint32_t groupsY = (resources_.Height() + 7u) / 8u;
    if (std::getenv("MDS_RAY_PT_DEBUG"))
        std::fprintf(stderr, "ray_pt: photon dispatch program=%d groups=%ux%u\n",
                     resources_.PhotonProgram() ? 1 : 0, groupsX, groupsY);
    if (resources_.UsesRayQuery())
        builder.DispatchRayQuery(resources_.PhotonProgram(), bindings, groupsX, groupsY, 1u);
    else
        builder.DispatchCompute(resources_.PhotonProgram(), bindings, groupsX, groupsY, 1u);
}

void RayTracedPhotonPass::Execute(graphics::RenderGraphContext&) {
}

RayTracedPathTracePass::RayTracedPathTracePass(const RayPTSceneResources& resources,
                                               RayPTGraphHandles handles)
    : resources_(resources), handles_(handles) {
}

namespace {

graphics::RenderGraphComputeBindings PathSceneBindings(const RayPTGraphHandles& handles,
                                                       bool rayQuery) {
    graphics::RenderGraphComputeBindings bindings;
    if (rayQuery)
        bindings.accelerationStructures.push_back({11, handles.tlas});
    bindings.buffers = {{2, handles.paramsBuffer},       {3, handles.positionsBuffer},
                        {4, handles.normalsBuffer},      {5, handles.uvsBuffer},
                        {6, handles.indicesBuffer},      {7, handles.triangleMaterialBuffer},
                        {8, handles.materialBuffer},     {10, handles.triangleAlbedoBuffer},
                        {12, handles.environmentBuffer}, {14, handles.lightTriangleBuffer}};
    bindings.graphTextures.push_back({15, handles.atlasTexture});
    if (!rayQuery)
        bindings.buffers.push_back({9, handles.bvhBuffer});
    return bindings;
}

} // namespace

RayPTSharcPass::RayPTSharcPass(const RayPTSceneResources& resources, RayPTGraphHandles handles,
                               RayPTSharcStage stage)
    : resources_(resources), handles_(handles), stage_(stage) {
}

void RayPTSharcPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    const auto program = RayPTSharcGraphAccess::Program(resources_, stage_);
    graphics::RenderGraphComputeBindings bindings;
    if (stage_ == RayPTSharcStage::Update) {
        const bool rayQuery = resources_.UsesRayQuery();
        bindings = PathSceneBindings(handles_, rayQuery);
        bindings.buffers.push_back({16, handles_.sharcKeys});
        bindings.buffers.push_back({17, handles_.sharcAccumulation});
        const auto groupSize = 8u * RayPTSharcGraphAccess::TileSide(resources_);
        const auto groupsX = DivRoundUp(resources_.Width(), groupSize);
        const auto groupsY = DivRoundUp(resources_.Height(), groupSize);
        if (rayQuery)
            builder.DispatchRayQuery(program, bindings, groupsX, groupsY, 1u);
        else
            builder.DispatchCompute(program, bindings, groupsX, groupsY, 1u);
    } else {
        bindings.buffers = {{2, handles_.paramsBuffer},
                            {16, handles_.sharcKeys},
                            {17, handles_.sharcAccumulation},
                            {18, handles_.sharcResolved}};
        builder.DispatchCompute(program, bindings, kSharcCapacity / kSharcResolveThreads, 1u, 1u);
    }
}

void RayPTSharcPass::Execute(graphics::RenderGraphContext&) {
}

void RayTracedPathTracePass::Setup(graphics::RenderGraphPassBuilder& builder) {
    auto bindings = PathSceneBindings(handles_, resources_.UsesRayQuery());
    bindings.graphStorageTextures.push_back({1, handles_.outputTexture});
    bindings.graphStorageTextures.push_back({0, handles_.linearTexture});
    bindings.buffers.push_back({13, handles_.photonBuffer});
    auto program = resources_.Program();
    if (handles_.sharcResolved && resources_.PreviewSharcReady()) {
        bindings.buffers.push_back({16, handles_.sharcKeys});
        bindings.buffers.push_back({18, handles_.sharcResolved});
        program = RayPTSharcGraphAccess::RenderProgram(resources_);
    }
    const std::uint32_t groupsX = (resources_.Width() + 7u) / 8u;
    const std::uint32_t groupsY = (resources_.Height() + 7u) / 8u;
    if (resources_.UsesRayQuery())
        builder.DispatchRayQuery(program, bindings, groupsX, groupsY, 1u);
    else
        builder.DispatchCompute(program, bindings, groupsX, groupsY, 1u);
}

void RayTracedPathTracePass::Execute(graphics::RenderGraphContext&) {
}

RayPTGuidePass::RayPTGuidePass(const RayPTSceneResources& resources, RayPTGraphHandles handles)
    : resources_(resources), handles_(handles) {
}

void RayPTGuidePass::Setup(graphics::RenderGraphPassBuilder& builder) {
    graphics::RenderGraphComputeBindings bindings;
    bindings.graphStorageTextures = {{0, handles_.guidePosition}, {1, handles_.guideNormal}};
    bindings.buffers = {{2, handles_.paramsBuffer},   {3, handles_.positionsBuffer},
                        {4, handles_.normalsBuffer},  {5, handles_.uvsBuffer},
                        {6, handles_.indicesBuffer},  {7, handles_.triangleMaterialBuffer},
                        {8, handles_.materialBuffer}, {10, handles_.triangleAlbedoBuffer}};
    bindings.graphTextures.push_back({15, handles_.atlasTexture});
    const std::uint32_t groupsX = (resources_.Width() + 7u) / 8u;
    const std::uint32_t groupsY = (resources_.Height() + 7u) / 8u;
    if (resources_.UsesRayQuery()) {
        bindings.accelerationStructures.push_back({11, handles_.tlas});
        builder.DispatchRayQuery(resources_.GuideProgram(), bindings, groupsX, groupsY, 1u);
    } else {
        bindings.buffers.push_back({9, handles_.bvhBuffer});
        builder.DispatchCompute(resources_.GuideProgram(), bindings, groupsX, groupsY, 1u);
    }
}

void RayPTGuidePass::Execute(graphics::RenderGraphContext&) {
}

} // namespace mikudancestudio::ray
