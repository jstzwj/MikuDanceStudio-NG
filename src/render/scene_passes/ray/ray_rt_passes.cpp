#include "mikudancestudio/ray_rt_passes.hpp"
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
// dxc emits each blob as `const BYTE[]`.
typedef unsigned char BYTE;
#include "ray_rt_path_cs.hpp"
#include "ray_rt_shadow_mask_cs.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mikudancestudio::ray {
namespace {

struct alignas(16) RayRTParamsGpu {
    float camEye[4]{};        // xyz = eye, w = tan(fovY * 0.5)
    float camRight[4]{};      // xyz = right, w = aspect
    float camUp[4]{};         // xyz = up, w = width
    float camForward[4]{};    // xyz = forward, w = height
    float sunDirInt[4]{};     // xyz = unit sun dir, w = intensity
    float sunColor[4]{};      // rgb = color, w = exposure
    float skyZenith[4]{};     // rgb = zenith, w = ibl intensity
    float skyHorizon[4]{};    // rgb = horizon, w = ao radius
    float skyGround[4]{};     // rgb = ground, w = shadow bias
    std::uint32_t flags[4]{}; // x = shadows, y = reflections, z = aoSamples, w = seed
};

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

std::array<float, 3> TransformNormal(const std::array<float, 12>& m,
                                     const std::array<float, 3>& n) {
    return Normalize3({m[0] * n[0] + m[1] * n[1] + m[2] * n[2],
                       m[4] * n[0] + m[5] * n[1] + m[6] * n[2],
                       m[8] * n[0] + m[9] * n[1] + m[10] * n[2]});
}

graphics::ComputeProgramHandle CreateRayRTComputeProgram(const char* name, const char* entry,
                                                         const unsigned char* moduleData,
                                                         std::size_t moduleBytes, bool dxil,
                                                         std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = name;
    desc.entry = entry;
    if (dxil)
        desc.dxil.assign(moduleData, moduleData + moduleBytes);
    else
        desc.spirv.assign(moduleData, moduleData + moduleBytes);

    graphics::ShaderBinding tlasBinding;
    tlasBinding.kind = graphics::ShaderBindingKind::AccelerationStructure;
    tlasBinding.slot = 0;
    tlasBinding.stages = 4;
    desc.bindings.push_back(tlasBinding);

    graphics::ShaderBinding outBinding;
    outBinding.kind = graphics::ShaderBindingKind::StorageTexture;
    outBinding.slot = 1;
    outBinding.stages = 4;
    desc.bindings.push_back(outBinding);

    graphics::ShaderBinding paramsBinding;
    paramsBinding.kind = graphics::ShaderBindingKind::Constants;
    paramsBinding.slot = 2;
    paramsBinding.stages = 4;
    paramsBinding.bytes = sizeof(RayRTParamsGpu);
    desc.bindings.push_back(paramsBinding);

    graphics::ShaderBinding triBinding;
    triBinding.kind = graphics::ShaderBindingKind::StorageBuffer;
    triBinding.slot = 3;
    triBinding.stages = 4;
    triBinding.readOnly = true;
    desc.bindings.push_back(triBinding);

    graphics::ShaderBinding instBinding;
    instBinding.kind = graphics::ShaderBindingKind::StorageBuffer;
    instBinding.slot = 4;
    instBinding.stages = 4;
    instBinding.readOnly = true;
    desc.bindings.push_back(instBinding);

    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

} // namespace

RayRTSceneResources::~RayRTSceneResources() {
    Release();
}

void RayRTSceneResources::Release() {
    if (pathProgram_) {
        graphics::Graphics::Destroy(pathProgram_);
        pathProgram_ = {};
    }
    if (shadowMaskProgram_) {
        graphics::Graphics::Destroy(shadowMaskProgram_);
        shadowMaskProgram_ = {};
    }
    if (outputTexture_) {
        graphics::Graphics::Destroy(outputTexture_);
        outputTexture_ = {};
    }
    if (paramsBuffer_) {
        graphics::Graphics::Destroy(paramsBuffer_);
        paramsBuffer_ = {};
    }
    if (triAttribBuffer_) {
        graphics::Graphics::Destroy(triAttribBuffer_);
        triAttribBuffer_ = {};
    }
    if (instOffsetBuffer_) {
        graphics::Graphics::Destroy(instOffsetBuffer_);
        instOffsetBuffer_ = {};
    }
    if (tlas_) {
        graphics::Graphics::Destroy(tlas_);
        tlas_ = {};
    }
    for (auto blas : blasList_) {
        if (blas)
            graphics::Graphics::Destroy(blas);
    }
    blasList_.clear();
    width_ = 0;
    height_ = 0;
    totalTriangles_ = 0;
}

bool RayRTSceneResources::Build(const std::vector<RayRTMeshInput>& meshes, std::uint32_t width,
                                std::uint32_t height, std::string& reason) {
    Release();
    if (meshes.empty() || !width || !height) {
        reason = "invalid_ray_rt_scene_input";
        return false;
    }
    if (!graphics::SystemInfo::Current().features.rayQuery) {
        reason = "ray_query_not_supported";
        return false;
    }

    std::vector<graphics::AccelerationStructureInstance> instances;
    std::vector<float> triAttribs; // 8 floats (2 float4s) per triangle
    std::vector<std::uint32_t> instOffsets;

    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const auto& m = meshes[mi];
        const std::uint32_t vertCount = static_cast<std::uint32_t>(m.positions.size() / 3);
        if (vertCount < 3)
            continue;
        const bool indexed = !m.indices.empty();
        const std::uint32_t triCount =
            indexed ? static_cast<std::uint32_t>(m.indices.size() / 3) : (vertCount / 3);
        if (triCount == 0)
            continue;

        graphics::AccelerationStructureTriangleGeometry geom;
        geom.positions = m.positions.data();
        geom.vertexCount = vertCount;
        geom.vertexStride = 12;
        geom.indices = indexed ? m.indices.data() : nullptr;
        geom.indexCount = indexed ? triCount * 3 : 0;
        geom.opaque = true;

        const auto blas = graphics::Graphics::CreateBottomLevelAS(&geom, 1, reason);
        if (!blas) {
            Release();
            return false;
        }
        blasList_.push_back(blas);

        const std::uint32_t baseTri = totalTriangles_;
        const std::uint32_t customIndex = static_cast<std::uint32_t>(instOffsets.size());
        instOffsets.push_back(baseTri);

        graphics::AccelerationStructureInstance inst;
        inst.blas = blas;
        for (int k = 0; k < 12; ++k)
            inst.transform[k] = m.transform[k];
        inst.customIndex = customIndex;
        inst.mask = m.mask;
        inst.forceOpaque = true;
        instances.push_back(inst);

        const bool hasTriNormals = m.triangleNormals.size() >= std::size_t(triCount) * 3;
        const bool hasTriAlbedos = m.triangleAlbedos.size() >= std::size_t(triCount) * 3;
        triAttribs.reserve(triAttribs.size() + std::size_t(triCount) * 8);
        for (std::uint32_t t = 0; t < triCount; ++t) {
            std::array<float, 3> n{};
            if (hasTriNormals) {
                n = {m.triangleNormals[t * 3 + 0], m.triangleNormals[t * 3 + 1],
                     m.triangleNormals[t * 3 + 2]};
            } else {
                const std::uint32_t i0 = indexed ? m.indices[t * 3 + 0] : (t * 3 + 0);
                const std::uint32_t i1 = indexed ? m.indices[t * 3 + 1] : (t * 3 + 1);
                const std::uint32_t i2 = indexed ? m.indices[t * 3 + 2] : (t * 3 + 2);
                const std::array<float, 3> p0{m.positions[i0 * 3 + 0], m.positions[i0 * 3 + 1],
                                              m.positions[i0 * 3 + 2]};
                const std::array<float, 3> p1{m.positions[i1 * 3 + 0], m.positions[i1 * 3 + 1],
                                              m.positions[i1 * 3 + 2]};
                const std::array<float, 3> p2{m.positions[i2 * 3 + 0], m.positions[i2 * 3 + 1],
                                              m.positions[i2 * 3 + 2]};
                n = Cross3(Sub3(p1, p0), Sub3(p2, p0));
            }
            n = TransformNormal(m.transform, n);
            const std::array<float, 3> alb =
                hasTriAlbedos ? std::array<float, 3>{m.triangleAlbedos[t * 3 + 0],
                                                     m.triangleAlbedos[t * 3 + 1],
                                                     m.triangleAlbedos[t * 3 + 2]}
                              : m.albedo;
            triAttribs.push_back(n[0]);
            triAttribs.push_back(n[1]);
            triAttribs.push_back(n[2]);
            triAttribs.push_back(std::clamp(m.metallic, 0.0f, 1.0f));
            triAttribs.push_back(std::clamp(alb[0], 0.0f, 1.0f));
            triAttribs.push_back(std::clamp(alb[1], 0.0f, 1.0f));
            triAttribs.push_back(std::clamp(alb[2], 0.0f, 1.0f));
            triAttribs.push_back(std::clamp(m.roughness, 0.04f, 1.0f));
        }
        totalTriangles_ += triCount;
    }

    if (instances.empty()) {
        reason = "no_valid_ray_rt_geometry";
        Release();
        return false;
    }

    tlas_ = graphics::Graphics::CreateTopLevelAS(instances.data(), instances.size(), reason);
    if (!tlas_) {
        Release();
        return false;
    }

    outputTexture_ = graphics::Graphics::CreateComputeTexture(
        graphics::ComputeTextureDesc{width, height, graphics::GraphicsFormat::Rgba8Unorm}, reason);
    if (!outputTexture_) {
        Release();
        return false;
    }

    RayRTParamsGpu zeroParams{};
    paramsBuffer_ = graphics::Graphics::CreateBuffer(
        graphics::BufferDesc{graphics::BufferUsage::Constant, sizeof(RayRTParamsGpu), true},
        graphics::ByteView{&zeroParams, sizeof(zeroParams)}, reason);
    if (!paramsBuffer_) {
        Release();
        return false;
    }

    triAttribBuffer_ = graphics::Graphics::CreateBuffer(
        graphics::BufferDesc{graphics::BufferUsage::Structured, triAttribs.size() * sizeof(float),
                             false},
        graphics::ByteView{triAttribs.data(), triAttribs.size() * sizeof(float)}, reason);
    if (!triAttribBuffer_) {
        Release();
        return false;
    }

    instOffsetBuffer_ = graphics::Graphics::CreateBuffer(
        graphics::BufferDesc{graphics::BufferUsage::Structured,
                             instOffsets.size() * sizeof(std::uint32_t), false},
        graphics::ByteView{instOffsets.data(), instOffsets.size() * sizeof(std::uint32_t)}, reason);
    if (!instOffsetBuffer_) {
        Release();
        return false;
    }

    const bool d3d12 =
        graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12;
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (d3d12) {
        pathProgram_ =
            CreateRayRTComputeProgram("ray_rt_path_cs", "RayTracedPathCS", ray_rt_path_cs,
                                      sizeof(ray_rt_path_cs), true, reason);
        if (!pathProgram_) {
            Release();
            return false;
        }
        shadowMaskProgram_ = CreateRayRTComputeProgram(
            "ray_rt_shadow_mask_cs", "RayTracedShadowMaskCS", ray_rt_shadow_mask_cs,
            sizeof(ray_rt_shadow_mask_cs), true, reason);
        if (!shadowMaskProgram_) {
            Release();
            return false;
        }
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    if (!d3d12) {
        pathProgram_ = CreateRayRTComputeProgram(
            "ray_rt_path_cs", "RayTracedPathCS",
            reinterpret_cast<const unsigned char*>(rhi::spirv::ray_rt_path_cs),
            sizeof(rhi::spirv::ray_rt_path_cs), false, reason);
        if (!pathProgram_) {
            Release();
            return false;
        }
        shadowMaskProgram_ = CreateRayRTComputeProgram(
            "ray_rt_shadow_mask_cs", "RayTracedShadowMaskCS",
            reinterpret_cast<const unsigned char*>(rhi::spirv::ray_rt_shadow_mask_cs),
            sizeof(rhi::spirv::ray_rt_shadow_mask_cs), false, reason);
        if (!shadowMaskProgram_) {
            Release();
            return false;
        }
    }
#endif
    if (!pathProgram_ || !shadowMaskProgram_) {
        // A ray-query pass needs either DXIL (D3D12) or SPIR-V (Vulkan).
        reason = "ray_rt_requires_ray_query_backend";
        Release();
        return false;
    }

    width_ = width;
    height_ = height;
    reason.clear();
    return true;
}

bool RayRTSceneResources::UpdateParams(const RayRTCamera& camera, const RayConfig& config,
                                       std::uint32_t frameSeed, std::string& reason) {
    if (!paramsBuffer_ || !width_ || !height_) {
        reason = "ray_rt_resources_not_built";
        return false;
    }
    // Left-handed MMD camera basis: forward = normalize(target - eye),
    // right = normalize(cross(up, forward)), camUp = cross(forward, right).
    const auto fwd = Normalize3(Sub3(camera.target, camera.eye), {0.0f, 0.0f, 1.0f});
    const auto right = Normalize3(Cross3(camera.up, fwd), {1.0f, 0.0f, 0.0f});
    const auto camUp = Normalize3(Cross3(fwd, right), {0.0f, 1.0f, 0.0f});
    const auto sunDir = Normalize3(config.sunDirection, {0.5f, 1.0f, -0.5f});

    RayRTParamsGpu p{};
    p.camEye[0] = camera.eye[0];
    p.camEye[1] = camera.eye[1];
    p.camEye[2] = camera.eye[2];
    p.camEye[3] = std::tan(camera.fovYRadians * 0.5f);

    p.camRight[0] = right[0];
    p.camRight[1] = right[1];
    p.camRight[2] = right[2];
    p.camRight[3] = static_cast<float>(width_) / static_cast<float>(height_);

    p.camUp[0] = camUp[0];
    p.camUp[1] = camUp[1];
    p.camUp[2] = camUp[2];
    p.camUp[3] = static_cast<float>(width_);

    p.camForward[0] = fwd[0];
    p.camForward[1] = fwd[1];
    p.camForward[2] = fwd[2];
    p.camForward[3] = static_cast<float>(height_);

    p.sunDirInt[0] = sunDir[0];
    p.sunDirInt[1] = sunDir[1];
    p.sunDirInt[2] = sunDir[2];
    p.sunDirInt[3] = config.sunIntensity;

    p.sunColor[0] = config.sunColor[0];
    p.sunColor[1] = config.sunColor[1];
    p.sunColor[2] = config.sunColor[2];
    p.sunColor[3] = config.exposure;

    p.skyZenith[0] = config.skyZenithColor[0];
    p.skyZenith[1] = config.skyZenithColor[1];
    p.skyZenith[2] = config.skyZenithColor[2];
    p.skyZenith[3] = config.iblIntensity * 0.55f;

    p.skyHorizon[0] = config.skyHorizonColor[0];
    p.skyHorizon[1] = config.skyHorizonColor[1];
    p.skyHorizon[2] = config.skyHorizonColor[2];
    p.skyHorizon[3] = std::max(0.5f, config.ssdoRadius * 2.5f);

    p.skyGround[0] = config.skyGroundColor[0];
    p.skyGround[1] = config.skyGroundColor[1];
    p.skyGround[2] = config.skyGroundColor[2];
    p.skyGround[3] = 0.02f;

    p.flags[0] = config.rtShadows ? 1u : 0u;
    p.flags[1] = config.rtReflections ? 1u : 0u;
    p.flags[2] = config.rtAoSamples;
    p.flags[3] = frameSeed;

    return graphics::Graphics::WriteBuffer(paramsBuffer_, graphics::ByteView{&p, sizeof(p)},
                                           reason);
}

bool RayRTSceneResources::ReadOutputRgba(std::vector<std::uint8_t>& outRgba,
                                         std::string& reason) const {
    if (!outputTexture_ || !width_ || !height_) {
        reason = "ray_rt_output_unavailable";
        return false;
    }
    const std::size_t rowPitch = std::size_t(width_) * 4;
    outRgba.resize(rowPitch * height_);
    return graphics::Graphics::ReadComputeTexture(outputTexture_, outRgba.data(), rowPitch,
                                                  outRgba.size(), reason);
}

RayRTGraphHandles ImportRayRTResources(graphics::RenderGraph& graph,
                                       const RayRTSceneResources& resources) {
    RayRTGraphHandles h;
    h.tlas = graph.ImportAccelerationStructure(resources.Tlas());
    h.outputTexture = graph.ImportComputeTexture(resources.OutputTexture());
    h.paramsBuffer = graph.ImportBuffer(resources.ParamsBuffer());
    h.triAttribBuffer = graph.ImportBuffer(resources.TriAttribBuffer());
    h.instOffsetBuffer = graph.ImportBuffer(resources.InstanceOffsetBuffer());
    return h;
}

RayTracedScenePass::RayTracedScenePass(const RayRTSceneResources& resources,
                                       RayRTGraphHandles handles)
    : resources_(resources), handles_(handles) {
}

void RayTracedScenePass::Setup(graphics::RenderGraphPassBuilder& builder) {
    graphics::RenderGraphComputeBindings bindings;
    bindings.accelerationStructures.push_back({0, handles_.tlas});
    bindings.graphStorageTextures.push_back({1, handles_.outputTexture});
    bindings.buffers.push_back({2, handles_.paramsBuffer});
    bindings.buffers.push_back({3, handles_.triAttribBuffer});
    bindings.buffers.push_back({4, handles_.instOffsetBuffer});
    const std::uint32_t gx = (resources_.Width() + 7u) / 8u;
    const std::uint32_t gy = (resources_.Height() + 7u) / 8u;
    builder.DispatchRayQuery(resources_.PathProgram(), bindings, gx, gy, 1u);
}

void RayTracedScenePass::Execute(graphics::RenderGraphContext&) {
}

RayTracedShadowMaskPass::RayTracedShadowMaskPass(const RayRTSceneResources& resources,
                                                 RayRTGraphHandles handles)
    : resources_(resources), handles_(handles) {
}

void RayTracedShadowMaskPass::Setup(graphics::RenderGraphPassBuilder& builder) {
    graphics::RenderGraphComputeBindings bindings;
    bindings.accelerationStructures.push_back({0, handles_.tlas});
    bindings.graphStorageTextures.push_back({1, handles_.outputTexture});
    bindings.buffers.push_back({2, handles_.paramsBuffer});
    bindings.buffers.push_back({3, handles_.triAttribBuffer});
    bindings.buffers.push_back({4, handles_.instOffsetBuffer});
    const std::uint32_t gx = (resources_.Width() + 7u) / 8u;
    const std::uint32_t gy = (resources_.Height() + 7u) / 8u;
    builder.DispatchRayQuery(resources_.ShadowMaskProgram(), bindings, gx, gy, 1u);
}

void RayTracedShadowMaskPass::Execute(graphics::RenderGraphContext&) {
}

} // namespace mikudancestudio::ray
