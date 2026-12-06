#pragma once
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mikudancestudio::ray {

// Per-material shading data for the GPU path tracer. This mirrors the CPU
// implementation in rt_scene.hpp; the shader consumes four float4s per material.
struct RayPTMaterial {
    std::array<float, 3> albedo{1.0f, 1.0f, 1.0f};
    std::array<float, 3> emission{0.0f, 0.0f, 0.0f};
    float smoothness = 0.0f;
    float metallic = 0.0f;
    float ior = 1.5f;
    float transmission = 0.0f;
    float roughness = 0.0f;
    std::array<float, 3> extinction{0.0f, 0.0f, 0.0f};
    float emissionScale = 1.0f;
    // Checkerboard modulation in UV space (one square per UV unit).
    bool checker = false;
};

// A single merged triangle mesh: the path tracer builds one BLAS so every ray
// query primitive index is global and directly addresses the material table.
struct RayPTMesh {
    std::vector<float> positions;                // 3 floats per vertex
    std::vector<float> normals;                  // 3 floats per vertex
    std::vector<float> uvs;                      // 2 floats per vertex
    std::vector<std::uint32_t> indices;          // 3 per triangle
    std::vector<std::uint32_t> triangleMaterial; // 1 per triangle
};

struct RayPTCamera {
    std::array<float, 3> eye{0.0f, 10.0f, -45.0f};
    std::array<float, 3> target{0.0f, 10.0f, 0.0f};
    std::array<float, 3> up{0.0f, 1.0f, 0.0f};
    float fovYRadians = 0.5235987756f;
};

struct RayPTSky {
    std::array<float, 3> zenith{0.55f, 0.62f, 0.72f};
    std::array<float, 3> horizon{0.86f, 0.88f, 0.92f};
    std::array<float, 3> ground{0.42f, 0.44f, 0.46f};
    float intensity = 1.0f;
    std::array<float, 3> sunDirection{0.35f, 0.82f, -0.45f};
    std::array<float, 3> sunColor{1.0f, 0.98f, 0.94f};
    float sunIntensity = 0.0f;
};

struct RayPTAreaLight {
    std::array<float, 3> corner{};
    std::array<float, 3> edgeU{};
    std::array<float, 3> edgeV{};
    std::array<float, 3> emission{};
    std::array<float, 3> normal{0.0f, -1.0f, 0.0f};
};

struct RayPTOptions {
    std::uint32_t samplesPerPixel = 16;
    std::uint32_t maxOpaqueBounces = 5;
    std::uint32_t maxTransparentBounces = 8;
    std::uint32_t seed = 1;
    float exposure = 1.0f;
};

// User-layer GPU resources for the VK_KHR_ray_query path tracer. Owns the merged
// BLAS/TLAS, geometry/material SSBOs, parameter UBO, compiled compute program and
// the output storage texture.
class RayPTSceneResources {
public:
    RayPTSceneResources() = default;
    ~RayPTSceneResources();
    RayPTSceneResources(const RayPTSceneResources&) = delete;
    RayPTSceneResources& operator=(const RayPTSceneResources&) = delete;

    bool Build(const RayPTMesh& mesh, const std::vector<RayPTMaterial>& materials,
               std::uint32_t width, std::uint32_t height, std::string& reason);
    bool UpdateParams(const RayPTCamera& camera, const RayPTSky& sky,
                      const std::vector<RayPTAreaLight>& lights, const RayPTOptions& options,
                      std::string& reason);
    bool ReadOutputRgba(std::vector<std::uint8_t>& outRgba, std::string& reason) const;
    void Release();

    bool Valid() const { return bool(tlas_) && bool(outputTexture_) && bool(program_); }
    std::uint32_t Width() const { return width_; }
    std::uint32_t Height() const { return height_; }
    std::uint32_t TriangleCount() const { return triangleCount_; }
    std::uint32_t MaterialCount() const { return materialCount_; }

    graphics::AccelerationStructureHandle Tlas() const { return tlas_; }
    graphics::ComputeTextureHandle OutputTexture() const { return outputTexture_; }
    graphics::GraphicsBufferHandle ParamsBuffer() const { return paramsBuffer_; }
    graphics::GraphicsBufferHandle PositionsBuffer() const { return positionsBuffer_; }
    graphics::GraphicsBufferHandle NormalsBuffer() const { return normalsBuffer_; }
    graphics::GraphicsBufferHandle UvsBuffer() const { return uvsBuffer_; }
    graphics::GraphicsBufferHandle IndicesBuffer() const { return indicesBuffer_; }
    graphics::GraphicsBufferHandle TriangleMaterialBuffer() const {
        return triangleMaterialBuffer_;
    }
    graphics::GraphicsBufferHandle MaterialBuffer() const { return materialBuffer_; }
    graphics::ComputeProgramHandle Program() const { return program_; }

private:
    std::uint32_t width_ = 0, height_ = 0, triangleCount_ = 0, materialCount_ = 0;
    graphics::AccelerationStructureHandle blas_{};
    graphics::AccelerationStructureHandle tlas_{};
    graphics::ComputeTextureHandle outputTexture_{};
    graphics::GraphicsBufferHandle paramsBuffer_{};
    graphics::GraphicsBufferHandle positionsBuffer_{};
    graphics::GraphicsBufferHandle normalsBuffer_{};
    graphics::GraphicsBufferHandle uvsBuffer_{};
    graphics::GraphicsBufferHandle indicesBuffer_{};
    graphics::GraphicsBufferHandle triangleMaterialBuffer_{};
    graphics::GraphicsBufferHandle materialBuffer_{};
    graphics::ComputeProgramHandle program_{};
};

struct RayPTGraphHandles {
    graphics::RenderGraphAccelerationStructureHandle tlas{};
    graphics::ComputeTextureHandle outputTexture{};
    graphics::RenderGraphBufferHandle paramsBuffer{};
    graphics::RenderGraphBufferHandle positionsBuffer{};
    graphics::RenderGraphBufferHandle normalsBuffer{};
    graphics::RenderGraphBufferHandle uvsBuffer{};
    graphics::RenderGraphBufferHandle indicesBuffer{};
    graphics::RenderGraphBufferHandle triangleMaterialBuffer{};
    graphics::RenderGraphBufferHandle materialBuffer{};
};

RayPTGraphHandles ImportRayPTResources(graphics::RenderGraph& graph,
                                       const RayPTSceneResources& resources);

// RenderGraph pass that dispatches RayTracedPathTraceCS (multi-bounce path
// tracer with glass, emissive area lights and Russian roulette).
class RayTracedPathTracePass final : public graphics::RenderGraphPass {
public:
    RayTracedPathTracePass(const RayPTSceneResources& resources, RayPTGraphHandles handles);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayPTSceneResources& resources_;
    RayPTGraphHandles handles_;
};

} // namespace mikudancestudio::ray
