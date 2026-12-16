#include "mikudancestudio/ray_pt_passes.hpp"
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
#include "ray_builtin_spirv.hpp"
#endif
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
// dxc emits the blob as `const BYTE[]`.
typedef unsigned char BYTE;
#include "ray_pt_path_cs.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mikudancestudio::ray {
namespace {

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

graphics::ComputeProgramHandle CreateRayPTComputeProgram(const unsigned char* moduleData,
                                                         std::size_t moduleBytes, bool dxil,
                                                         std::string& reason) {
    graphics::ComputeProgramDesc desc;
    desc.name = "ray_pt_path_cs";
    desc.entry = "RayTracedPathTraceCS";
    if (dxil)
        desc.dxil.assign(moduleData, moduleData + moduleBytes);
    else
        desc.spirv.assign(moduleData, moduleData + moduleBytes);
    const auto addBinding = [&](graphics::ShaderBindingKind kind, unsigned slot,
                                std::size_t bytes = 0, bool readOnly = false) {
        graphics::ShaderBinding binding;
        binding.kind = kind;
        binding.slot = slot;
        binding.stages = 4;
        binding.bytes = bytes;
        binding.readOnly = readOnly;
        desc.bindings.push_back(binding);
    };
    addBinding(graphics::ShaderBindingKind::AccelerationStructure, 0);
    addBinding(graphics::ShaderBindingKind::StorageTexture, 1);
    addBinding(graphics::ShaderBindingKind::Constants, 2, sizeof(RayPTParamsGpu));
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 3, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 4, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 5, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 6, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 7, 0, true);
    addBinding(graphics::ShaderBindingKind::StorageBuffer, 8, 0, true);
    return graphics::Graphics::CreateComputeProgram(desc, reason);
}

} // namespace

RayPTSceneResources::~RayPTSceneResources() {
    Release();
}

void RayPTSceneResources::Release() {
    if (program_) {
        graphics::Graphics::Destroy(program_);
        program_ = {};
    }
    if (outputTexture_) {
        graphics::Graphics::Destroy(outputTexture_);
        outputTexture_ = {};
    }
    for (auto* buffer : {&paramsBuffer_, &positionsBuffer_, &normalsBuffer_, &uvsBuffer_,
                         &indicesBuffer_, &triangleMaterialBuffer_, &materialBuffer_}) {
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
}

bool RayPTSceneResources::Build(const RayPTMesh& mesh, const std::vector<RayPTMaterial>& materials,
                                std::uint32_t width, std::uint32_t height, std::string& reason) {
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
    if (!graphics::SystemInfo::Current().features.rayQuery) {
        reason = "ray_query_not_supported";
        return false;
    }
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

    graphics::AccelerationStructureInstance instance;
    instance.blas = blas_;
    const float identity[12] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
                                0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f};
    std::memcpy(instance.transform, identity, sizeof(identity));
    instance.customIndex = 0;
    instance.mask = 0xFF;
    instance.forceOpaque = true;
    tlas_ = graphics::Graphics::CreateTopLevelAS(&instance, 1, reason);
    if (!tlas_) {
        Release();
        return false;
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
    std::vector<float> materialData(materials.size() * 16, 0.0f);
    for (std::size_t i = 0; i < materials.size(); ++i) {
        const auto& m = materials[i];
        float* row = materialData.data() + i * 16;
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
    }

    const auto createStorage = [&](const void* data, std::size_t bytes,
                                   graphics::GraphicsBufferHandle& out) {
        out = graphics::Graphics::CreateBuffer(
            graphics::BufferDesc{graphics::BufferUsage::Structured, bytes, false},
            graphics::ByteView{data, bytes}, reason);
        return bool(out);
    };
    if (!createStorage(positions.data(), positions.size() * sizeof(float), positionsBuffer_) ||
        !createStorage(normals.data(), normals.size() * sizeof(float), normalsBuffer_) ||
        !createStorage(uvs.data(), uvs.size() * sizeof(float), uvsBuffer_) ||
        !createStorage(mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t),
                       indicesBuffer_) ||
        !createStorage(mesh.triangleMaterial.data(),
                       mesh.triangleMaterial.size() * sizeof(std::uint32_t),
                       triangleMaterialBuffer_) ||
        !createStorage(materialData.data(), materialData.size() * sizeof(float), materialBuffer_)) {
        Release();
        return false;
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

    const bool d3d12 =
        graphics::SystemInfo::Current().deviceType == graphics::GraphicsDeviceType::Direct3D12;
#if defined(MIKUDANCESTUDIO_RAY_DXIL)
    if (d3d12) {
        program_ = CreateRayPTComputeProgram(ray_pt_path_cs, sizeof(ray_pt_path_cs), true, reason);
        if (!program_) {
            Release();
            return false;
        }
    }
#endif
#if defined(MIKUDANCESTUDIO_RAY_SPIRV)
    if (!d3d12) {
        program_ = CreateRayPTComputeProgram(
            reinterpret_cast<const unsigned char*>(rhi::spirv::ray_pt_path_cs),
            sizeof(rhi::spirv::ray_pt_path_cs), false, reason);
        if (!program_) {
            Release();
            return false;
        }
    }
#endif
    if (!program_) {
        // The multi-bounce path tracer needs a ray-query backend: DXIL on D3D12,
        // SPIR-V on Vulkan.
        reason = "ray_pt_requires_ray_query_backend";
        Release();
        return false;
    }

    width_ = width;
    height_ = height;
    triangleCount_ = std::uint32_t(triangleCount);
    materialCount_ = std::uint32_t(materials.size());
    reason.clear();
    return true;
}

bool RayPTSceneResources::UpdateParams(const RayPTCamera& camera, const RayPTSky& sky,
                                       const std::vector<RayPTAreaLight>& lights,
                                       const RayPTOptions& options, std::string& reason) {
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
    params.counts[0] = (std::max)(1u, options.samplesPerPixel);
    params.counts[1] = options.maxOpaqueBounces;
    params.counts[2] = options.maxTransparentBounces;
    params.counts[3] = options.seed;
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
    return graphics::Graphics::WriteBuffer(paramsBuffer_,
                                           graphics::ByteView{&params, sizeof(params)}, reason);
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

RayPTGraphHandles ImportRayPTResources(graphics::RenderGraph& graph,
                                       const RayPTSceneResources& resources) {
    RayPTGraphHandles handles;
    handles.tlas = graph.ImportAccelerationStructure(resources.Tlas());
    handles.outputTexture = graph.ImportComputeTexture(resources.OutputTexture());
    handles.paramsBuffer = graph.ImportBuffer(resources.ParamsBuffer());
    handles.positionsBuffer = graph.ImportBuffer(resources.PositionsBuffer());
    handles.normalsBuffer = graph.ImportBuffer(resources.NormalsBuffer());
    handles.uvsBuffer = graph.ImportBuffer(resources.UvsBuffer());
    handles.indicesBuffer = graph.ImportBuffer(resources.IndicesBuffer());
    handles.triangleMaterialBuffer = graph.ImportBuffer(resources.TriangleMaterialBuffer());
    handles.materialBuffer = graph.ImportBuffer(resources.MaterialBuffer());
    return handles;
}

RayTracedPathTracePass::RayTracedPathTracePass(const RayPTSceneResources& resources,
                                               RayPTGraphHandles handles)
    : resources_(resources), handles_(handles) {
}

void RayTracedPathTracePass::Setup(graphics::RenderGraphPassBuilder& builder) {
    graphics::RenderGraphComputeBindings bindings;
    bindings.accelerationStructures.push_back({0, handles_.tlas});
    bindings.graphStorageTextures.push_back({1, handles_.outputTexture});
    bindings.buffers.push_back({2, handles_.paramsBuffer});
    bindings.buffers.push_back({3, handles_.positionsBuffer});
    bindings.buffers.push_back({4, handles_.normalsBuffer});
    bindings.buffers.push_back({5, handles_.uvsBuffer});
    bindings.buffers.push_back({6, handles_.indicesBuffer});
    bindings.buffers.push_back({7, handles_.triangleMaterialBuffer});
    bindings.buffers.push_back({8, handles_.materialBuffer});
    const std::uint32_t groupsX = (resources_.Width() + 7u) / 8u;
    const std::uint32_t groupsY = (resources_.Height() + 7u) / 8u;
    builder.DispatchRayQuery(resources_.Program(), bindings, groupsX, groupsY, 1u);
}

void RayTracedPathTracePass::Execute(graphics::RenderGraphContext&) {
}

} // namespace mikudancestudio::ray
