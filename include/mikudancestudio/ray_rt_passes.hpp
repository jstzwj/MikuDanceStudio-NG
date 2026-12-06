#pragma once
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include "mikudancestudio/ray_config.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mikudancestudio::ray {

// Per-mesh CPU input for building Vulkan BLAS/TLAS acceleration structures
// in user-layer Lavapipe / Vulkan software ray-tracing RenderGraph passes.
struct RayRTMeshInput {
    // Tightly packed xyz float3 positions (3 floats per vertex).
    std::vector<float> positions;
    // Optional uint32 triangle indices (3 per triangle). When empty, vertices
    // are consumed sequentially as triangles.
    std::vector<std::uint32_t> indices;
    // Optional per-triangle flat/face normals (3 floats per triangle). When
    // empty, geometric face normals are computed from triangle edges.
    std::vector<float> triangleNormals;
    // Optional per-triangle albedo RGB (3 floats per triangle). When empty,
    // `albedo` is applied uniformly to all triangles of this mesh.
    std::vector<float> triangleAlbedos;
    std::array<float, 3> albedo{0.85f, 0.85f, 0.85f};
    float roughness = 0.45f;
    float metallic = 0.0f;
    // Row-major 3x4 affine object-to-world instance transform (identity default).
    std::array<float, 12> transform{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::uint8_t mask = 0xFF;
};

struct RayRTCamera {
    std::array<float, 3> eye{0.0f, 10.0f, -45.0f};
    std::array<float, 3> target{0.0f, 10.0f, 0.0f};
    std::array<float, 3> up{0.0f, 1.0f, 0.0f};
    float fovYRadians = 0.5235987756f; // 30 degrees (MMD default)
};

// User-layer GPU resources for Lavapipe / Vulkan inline ray tracing (VK_KHR_ray_query).
// Owns the BLAS array, TLAS, triangle attribute SSBO, instance offset SSBO,
// parameter UBO, compiled compute programs, and output storage texture.
class RayRTSceneResources {
public:
    RayRTSceneResources() = default;
    ~RayRTSceneResources();
    RayRTSceneResources(const RayRTSceneResources&) = delete;
    RayRTSceneResources& operator=(const RayRTSceneResources&) = delete;

    // Build BLAS/TLAS + triangle attribute buffers + RayQuery compute pipelines
    // on the currently active Graphics context (requires features.rayQuery == true).
    bool Build(const std::vector<RayRTMeshInput>& meshes, std::uint32_t width,
               std::uint32_t height, std::string& reason);

    // Update camera/sun/sky/RT flags uniform buffer before graph compilation.
    bool UpdateParams(const RayRTCamera& camera, const RayConfig& config,
                      std::uint32_t frameSeed, std::string& reason);

    // Read back RGBA8 output pixels produced by the ray-tracing RenderGraph pass.
    bool ReadOutputRgba(std::vector<std::uint8_t>& outRgba, std::string& reason) const;

    void Release();

    bool Valid() const { return bool(tlas_) && bool(outputTexture_) && bool(pathProgram_); }
    std::uint32_t Width() const { return width_; }
    std::uint32_t Height() const { return height_; }
    std::uint32_t TriangleCount() const { return totalTriangles_; }

    graphics::AccelerationStructureHandle Tlas() const { return tlas_; }
    graphics::ComputeTextureHandle OutputTexture() const { return outputTexture_; }
    graphics::GraphicsBufferHandle ParamsBuffer() const { return paramsBuffer_; }
    graphics::GraphicsBufferHandle TriAttribBuffer() const { return triAttribBuffer_; }
    graphics::GraphicsBufferHandle InstanceOffsetBuffer() const { return instOffsetBuffer_; }
    graphics::ComputeProgramHandle PathProgram() const { return pathProgram_; }
    graphics::ComputeProgramHandle ShadowMaskProgram() const { return shadowMaskProgram_; }

private:
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::uint32_t totalTriangles_ = 0;
    std::vector<graphics::AccelerationStructureHandle> blasList_;
    graphics::AccelerationStructureHandle tlas_{};
    graphics::ComputeTextureHandle outputTexture_{};
    graphics::GraphicsBufferHandle paramsBuffer_{};
    graphics::GraphicsBufferHandle triAttribBuffer_{};
    graphics::GraphicsBufferHandle instOffsetBuffer_{};
    graphics::ComputeProgramHandle pathProgram_{};
    graphics::ComputeProgramHandle shadowMaskProgram_{};
};

struct RayRTGraphHandles {
    graphics::RenderGraphAccelerationStructureHandle tlas{};
    graphics::ComputeTextureHandle outputTexture{};
    graphics::RenderGraphBufferHandle paramsBuffer{};
    graphics::RenderGraphBufferHandle triAttribBuffer{};
    graphics::RenderGraphBufferHandle instOffsetBuffer{};
};

// Import all RayRTSceneResources into a RenderGraph so user-layer RT passes can bind them.
RayRTGraphHandles ImportRayRTResources(graphics::RenderGraph& graph,
                                       const RayRTSceneResources& resources);

// User-layer RenderGraphPass: full Lavapipe/Vulkan RayQuery path shader
// (primary hit + geometric shadow ray + RTAO hemisphere rays + 1-bounce reflection + ACES).
class RayTracedScenePass final : public graphics::RenderGraphPass {
public:
    RayTracedScenePass(const RayRTSceneResources& resources, RayRTGraphHandles handles);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayRTSceneResources& resources_;
    RayRTGraphHandles handles_;
};

// User-layer RenderGraphPass: dedicated RayQuery shadow & AO visibility mask
// (R = sun visibility, G = hit mask, B = RTAO, A = 1).
class RayTracedShadowMaskPass final : public graphics::RenderGraphPass {
public:
    RayTracedShadowMaskPass(const RayRTSceneResources& resources, RayRTGraphHandles handles);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayRTSceneResources& resources_;
    RayRTGraphHandles handles_;
};

} // namespace mikudancestudio::ray
