#pragma once
#include "mikudancestudio/graphics/graphics.hpp"
#include "mikudancestudio/graphics/render_graph.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mikudancestudio::ray {

// Per-material shading data for the GPU path tracer. This mirrors the CPU
// implementation in rt_scene.hpp; the shader consumes seven float4s per material.
struct RayPTMaterial {
    std::array<float, 3> albedo{1.0f, 1.0f, 1.0f};
    std::array<float, 3> emission{0.0f, 0.0f, 0.0f};
    float smoothness = 0.0f;
    float metallic = 0.0f;
    float ior = 1.5f;
    float transmission = 0.0f;
    float roughness = 0.0f;
    // Positive Abbe number enables dispersion around the authored d-line IOR.
    float abbeNumber = 0.0f;
    std::array<float, 3> extinction{0.0f, 0.0f, 0.0f};
    float emissionScale = 1.0f;
    // Checkerboard modulation in UV space (one square per UV unit).
    bool checker = false;
    // One-sided emitters only radiate from their front face.
    bool oneSidedEmission = false;
    // UV-space checkerboard tint: odd cells multiply the albedo by this colour.
    float checkerColor[3] = {1.0f, 1.0f, 1.0f};
    float checkerScale = 1.0f;
    bool atlas = false;
    float opacity = 1.0f; // fractional surface coverage (stochastic alpha)
    // Normalized offset.xy and scale.zw, applied after wrapping interpolated UVs.
    std::array<float, 4> atlasRect{0.0f, 0.0f, 1.0f, 1.0f};
};

// A single merged triangle mesh: the path tracer builds one BLAS so every ray
// query primitive index is global and directly addresses the material table.
struct RayPTMesh {
    std::vector<float> positions;       // 3 floats per vertex
    std::vector<float> normals;         // 3 floats per vertex
    std::vector<float> uvs;             // 2 floats per vertex
    std::vector<std::uint32_t> indices; // 3 per triangle
    std::vector<std::uint32_t> triangleMaterial;
    // Optional per-triangle albedo (3 floats per triangle). When non-empty the
    // shader uses it instead of the material albedo, which is how textured
    // scenes are baked without a texture-array binding.
    std::vector<float> triangleAlbedos; // 1 per triangle
};

struct RayPTCamera {
    std::array<float, 3> eye{0.0f, 10.0f, -45.0f};
    std::array<float, 3> target{0.0f, 10.0f, 0.0f};
    std::array<float, 3> up{0.0f, 1.0f, 0.0f};
    float fovYRadians = 0.5235987756f;
    // 0 keeps the perspective view; otherwise this is the vertical half height
    // of the orthographic view volume, matching RtCamera.
    float orthographicHalfHeight = 0.0f;
};

struct RayPTSky {
    std::array<float, 3> zenith{0.55f, 0.62f, 0.72f};
    std::array<float, 3> horizon{0.86f, 0.88f, 0.92f};
    std::array<float, 3> ground{0.42f, 0.44f, 0.46f};
    float intensity = 1.0f;
    std::array<float, 3> sunDirection{0.35f, 0.82f, -0.45f};
    std::array<float, 3> sunColor{1.0f, 0.98f, 0.94f};
    float sunIntensity = 0.0f;
    // Angular radius of the solar disc in radians (RtSky::sunAngularRadius).
    // 0 keeps the delta-light behaviour of earlier builds.
    float sunAngularRadius = 0.0f;
};

// Emissive triangle for next-event estimation when the scene provides meshes
// instead of analytic area lights (the editor tessellates its lamps).
struct RayPTLightTriangle {
    std::array<float, 3> p0{};
    std::array<float, 3> p1{};
    std::array<float, 3> p2{};
    std::array<float, 3> emission{};
    bool doubleSided = false;
};

struct RayPTSpotLight {
    std::array<float, 3> position{};
    std::array<float, 3> direction{0.0f, -1.0f, 0.0f};
    std::array<float, 3> color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float innerConeCos = 0.9f;
    float outerConeCos = 0.7f;
    float range = 0.0f;
    bool castShadow = true;
};

struct RayPTAreaLight {
    bool doubleSided = false;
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
    // Preview firefly clamp: per-sample radiance above this is clamped (0
    // disables it). The legacy worker suppresses preview fireflies the same way.
    float maxSampleRadiance = 0.0f;
    // Escaped primary rays write alpha 0 so the frame can composite.
    bool transparentBackground = false;
    // Caustic photon pass: light particles traced through glass and splatted into
    // a screen-space buffer that the camera pass adds (matches the legacy
    // worker's light particles). 0 disables the pass.
    std::uint32_t photonSamplesPerPixel = 2;
};

// Which intersection backend the resources use. Auto prefers inline ray query
// when the device reports it and otherwise builds a software BVH over the same
// mesh, so the pass runs on plain compute hardware too.
enum class RayPTTraversal {
    Auto,
    RayQuery,
    ComputeBvh
};

// User-layer GPU path tracer resources. Owns the traversal structure (inline
// ray query BLAS/TLAS or a software BVH), geometry/material SSBOs, parameter
// UBO, compiled compute program and the output storage texture.
class RayPTSceneResources {
public:
    RayPTSceneResources() = default;
    ~RayPTSceneResources();
    RayPTSceneResources(const RayPTSceneResources&) = delete;
    RayPTSceneResources& operator=(const RayPTSceneResources&) = delete;

    // RGBA8 sRGB albedo atlas. Supply unwrapped mesh UVs and per-material atlasRect.
    void SetAlbedoAtlas(std::vector<std::uint8_t> rgba, std::uint32_t width, std::uint32_t height) {
        atlasRgba_ = std::move(rgba);
        atlasWidth_ = width;
        atlasHeight_ = height;
    }

    // Analytic spot lights used for next-event estimation (max 4). Call before
    // Build; UpdateParams uploads them with the camera.
    void SetSpotLights(const std::vector<RayPTSpotLight>& lights) { spotLights_ = lights; }
    void SetLightTriangles(const std::vector<RayPTLightTriangle>& lights) {
        lightTriangles_ = lights;
    }

    // Optional equirectangular environment (linear RGB, width*height*3) sampled
    // for escaped rays. Call before Build.
    void SetEnvironment(std::vector<float> rgb, std::uint32_t width, std::uint32_t height) {
        environmentRgb_ = std::move(rgb);
        environmentWidth_ = width;
        environmentHeight_ = height;
    }

    bool Build(const RayPTMesh& mesh, const std::vector<RayPTMaterial>& materials,
               std::uint32_t width, std::uint32_t height, std::string& reason,
               RayPTTraversal traversal = RayPTTraversal::Auto);
    bool UpdateParams(const RayPTCamera& camera, const RayPTSky& sky,
                      const std::vector<RayPTAreaLight>& lights, const RayPTOptions& options,
                      std::string& reason);
    // Progressive preview: each call renders options.samplesPerPixel fresh
    // samples and blends them into the HDR film, bumping the seed so samples
    // stay independent. Reset after camera/scene changes.
    bool AdvancePreview(const RayPTCamera& camera, const RayPTSky& sky,
                        const std::vector<RayPTAreaLight>& lights, const RayPTOptions& options,
                        std::string& reason);
    void ResetPreview();
    std::uint32_t AccumulatedSamples() const { return previewSamples_; }

    // Lazily allocate the optional preview guides. Failure leaves path tracing usable.
    bool EnablePreviewGuides(std::string& reason);
    void ReleasePreviewGuides();

    // Optional Vulkan cache. Reset invalidates world-space lighting; a film-only
    // reset can retain the cache. Commit only after all cache dispatches finish.
    bool EnablePreviewSharc(std::string& reason);
    void ReleasePreviewSharc();
    void ResetPreviewSharc() { sharcFrames_ = 0; }
    void CommitPreviewSharc() {
        if (HasPreviewSharc() && sharcFrames_ != UINT32_MAX)
            ++sharcFrames_;
    }
    std::uint32_t PreviewSharcFrames() const { return sharcFrames_; }
    bool HasPreviewSharc() const { return bool(sharcRenderProgram_); }
    bool PreviewSharcReady() const { return HasPreviewSharc() && sharcFrames_ >= 2; }

    bool ReadOutputRgba(std::vector<std::uint8_t>& outRgba, std::string& reason) const;
    // Unexposed linear radiance (RGB, row-major), matching the scheme-2 film
    // contract. Read from the Rgba16Float companion texture.
    bool ReadOutputLinear(std::vector<float>& outRgb, std::string& reason) const;
    void Release();

    bool Valid() const {
        return (bool(tlas_) || bool(bvhBuffer_)) && bool(outputTexture_) && bool(program_);
    }
    // True when the pass dispatches with an inline ray query; false when it
    // walks the software BVH with a plain compute dispatch.
    bool UsesRayQuery() const { return usesRayQuery_; }
    std::uint32_t Width() const { return width_; }
    std::uint32_t Height() const { return height_; }
    std::uint32_t TriangleCount() const { return triangleCount_; }
    std::uint32_t MaterialCount() const { return materialCount_; }

    graphics::AccelerationStructureHandle Tlas() const { return tlas_; }
    graphics::ComputeTextureHandle OutputTexture() const { return outputTexture_; }
    graphics::GraphicsBufferHandle ParamsBuffer() const { return paramsBuffer_; }
    graphics::GraphicsBufferHandle PhotonBuffer() const { return photonBuffer_; }
    graphics::ComputeProgramHandle PhotonProgram() const { return photonProgram_; }
    // Portable descriptor slot of the photon splat buffer. D3D11 resolves the
    // writable gPhotonOut binding to native u7 by reflection name (SM5 exposes
    // only eight UAVs); Vulkan uses binding 13 directly.
    unsigned PhotonSlot() const { return 13u; }
    // Caustic photon dispatch parameters, consumed by the next UpdateParams call.
    void SetPhotonBatch(std::uint32_t samplesPerPixel, std::uint32_t seed, bool clear) {
        photonSamples_ = samplesPerPixel;
        photonSeed_ = seed;
        photonClear_ = clear;
    }
    graphics::GraphicsBufferHandle PositionsBuffer() const { return positionsBuffer_; }
    graphics::GraphicsBufferHandle NormalsBuffer() const { return normalsBuffer_; }
    graphics::GraphicsBufferHandle UvsBuffer() const { return uvsBuffer_; }
    graphics::GraphicsBufferHandle IndicesBuffer() const { return indicesBuffer_; }
    graphics::GraphicsBufferHandle TriangleMaterialBuffer() const {
        return triangleMaterialBuffer_;
    }
    graphics::GraphicsBufferHandle MaterialBuffer() const { return materialBuffer_; }
    graphics::ComputeProgramHandle Program() const { return program_; }
    graphics::GraphicsBufferHandle BvhBuffer() const { return bvhBuffer_; }
    graphics::GraphicsBufferHandle TriangleAlbedoBuffer() const { return triangleAlbedoBuffer_; }
    graphics::ComputeTextureHandle LinearTexture() const { return linearTexture_; }
    graphics::ComputeProgramHandle GuideProgram() const { return guideProgram_; }
    graphics::ComputeTextureHandle GuidePosition() const { return guidePosition_; }
    graphics::ComputeTextureHandle GuideNormal() const { return guideNormal_; }
    bool HasEnvironment() const { return environmentEnabled_; }
    graphics::GraphicsBufferHandle EnvironmentBuffer() const { return environmentBuffer_; }
    bool HasAlbedoAtlas() const { return atlasEnabled_; }
    graphics::TextureHandle AtlasTexture() const { return atlasTexture_; }
    graphics::GraphicsBufferHandle LightTriangleBuffer() const { return lightTriangleBuffer_; }

private:
    friend struct RayPTSharcGraphAccess;
    bool UpdateParamsInternal(const RayPTCamera& camera, const RayPTSky& sky,
                              const std::vector<RayPTAreaLight>& lights,
                              const RayPTOptions& options, std::uint32_t accumulatedSamples,
                              std::string& reason);
    std::uint32_t width_ = 0, height_ = 0, triangleCount_ = 0, materialCount_ = 0;
    graphics::AccelerationStructureHandle blas_{};
    graphics::AccelerationStructureHandle tlas_{};
    graphics::ComputeTextureHandle outputTexture_{};
    graphics::ComputeTextureHandle linearTexture_{};
    graphics::ComputeTextureHandle guidePosition_{};
    graphics::ComputeTextureHandle guideNormal_{};
    graphics::ComputeProgramHandle guideProgram_{};
    graphics::GraphicsBufferHandle environmentBuffer_{};
    graphics::TextureHandle atlasTexture_{};
    std::vector<std::uint8_t> atlasRgba_;
    std::uint32_t atlasWidth_ = 0, atlasHeight_ = 0;
    bool atlasEnabled_ = false;
    graphics::GraphicsBufferHandle photonBuffer_{};
    graphics::ComputeProgramHandle photonProgram_{};
    std::array<float, 4> photonFocus_{0.0f, 0.0f, 0.0f, 0.0f};
    std::uint32_t photonSamples_ = 0;
    std::uint32_t photonSeed_ = 0;
    bool photonClear_ = false;
    bool hasGlass_ = false;
    float maxRadiance_ = 0.0f;
    bool transparentBackground_ = false;
    graphics::GraphicsBufferHandle lightTriangleBuffer_{};
    std::uint32_t lightTriangleCount_ = 0;
    float lightTriangleArea_ = 0.0f;
    std::vector<RayPTSpotLight> spotLights_;
    std::vector<RayPTLightTriangle> lightTriangles_;
    std::vector<float> environmentRgb_;
    std::uint32_t environmentWidth_ = 0, environmentHeight_ = 0;
    bool environmentEnabled_ = false;
    graphics::GraphicsBufferHandle paramsBuffer_{};
    graphics::GraphicsBufferHandle positionsBuffer_{};
    graphics::GraphicsBufferHandle normalsBuffer_{};
    graphics::GraphicsBufferHandle uvsBuffer_{};
    graphics::GraphicsBufferHandle indicesBuffer_{};
    graphics::GraphicsBufferHandle triangleMaterialBuffer_{};
    graphics::GraphicsBufferHandle materialBuffer_{};
    graphics::GraphicsBufferHandle bvhBuffer_{};
    graphics::GraphicsBufferHandle triangleAlbedoBuffer_{};
    std::uint32_t bvhNodeCount_ = 0, bvhTriangleOffset_ = 0;
    graphics::ComputeProgramHandle program_{};
    bool usesRayQuery_ = false;
    bool triangleAlbedoEnabled_ = false;
    std::uint32_t previewSamples_ = 0;
    graphics::ComputeProgramHandle sharcClearProgram_{}, sharcUpdateProgram_{};
    graphics::ComputeProgramHandle sharcResolveProgram_{}, sharcRenderProgram_{};
    graphics::GraphicsBufferHandle sharcKeys_{}, sharcAccumulation_{}, sharcResolved_{};
    std::array<float, 3> sharcAnchor_{};
    std::uint32_t sharcFrames_ = 0, sharcTileSide_ = 4;
};

struct RayPTGraphHandles {
    graphics::RenderGraphAccelerationStructureHandle tlas{};
    graphics::ComputeTextureHandle outputTexture{};
    graphics::ComputeTextureHandle linearTexture{};
    graphics::RenderGraphBufferHandle paramsBuffer{};
    graphics::RenderGraphBufferHandle positionsBuffer{};
    graphics::RenderGraphBufferHandle normalsBuffer{};
    graphics::RenderGraphBufferHandle uvsBuffer{};
    graphics::RenderGraphBufferHandle indicesBuffer{};
    graphics::RenderGraphBufferHandle triangleMaterialBuffer{};
    graphics::RenderGraphBufferHandle materialBuffer{};
    graphics::RenderGraphBufferHandle bvhBuffer{};
    graphics::RenderGraphBufferHandle triangleAlbedoBuffer{};
    graphics::RenderGraphBufferHandle environmentBuffer{};
    graphics::TextureHandle atlasTexture{};
    graphics::RenderGraphBufferHandle lightTriangleBuffer{};
    graphics::RenderGraphBufferHandle photonBuffer{};
    graphics::RenderGraphBufferHandle sharcKeys{}, sharcAccumulation{}, sharcResolved{};
    // Both RGBA16F: world position and normal, w = packed positive surface / 0 miss / -1 unstable.
    graphics::ComputeTextureHandle guidePosition{};
    graphics::ComputeTextureHandle guideNormal{};
};

RayPTGraphHandles ImportRayPTResources(graphics::RenderGraph& graph,
                                       const RayPTSceneResources& resources,
                                       bool importGuides = false, bool importSharc = false);

enum class RayPTSharcStage {
    Clear,
    Update,
    Resolve
};

class RayPTSharcPass final : public graphics::RenderGraphPass {
public:
    RayPTSharcPass(const RayPTSceneResources& resources, RayPTGraphHandles handles,
                   RayPTSharcStage stage);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext&) override;

private:
    const RayPTSceneResources& resources_;
    RayPTGraphHandles handles_;
    RayPTSharcStage stage_;
};

// RenderGraph pass that dispatches RayPhotonCS: light particles are traced from
// the emissive catalogue through glass (Beer-Lambert in ACEScg) and splatted into
// the screen-space photon buffer.
class RayTracedPhotonPass final : public graphics::RenderGraphPass {
public:
    RayTracedPhotonPass(const RayPTSceneResources& resources, RayPTGraphHandles handles);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayPTSceneResources& resources_;
    RayPTGraphHandles handles_;
};

// Dispatches RayTracedPathTraceCS (multi-bounce path tracer with glass, emissive
// area lights and Russian roulette).
class RayTracedPathTracePass final : public graphics::RenderGraphPass {
public:
    RayTracedPathTracePass(const RayPTSceneResources& resources, RayPTGraphHandles handles);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayPTSceneResources& resources_;
    RayPTGraphHandles handles_;
};

// Writes unjittered primary-hit guides for preview reconstruction only.
class RayPTGuidePass final : public graphics::RenderGraphPass {
public:
    RayPTGuidePass(const RayPTSceneResources& resources, RayPTGraphHandles handles);
    void Setup(graphics::RenderGraphPassBuilder& builder) override;
    void Execute(graphics::RenderGraphContext& context) override;

private:
    const RayPTSceneResources& resources_;
    RayPTGraphHandles handles_;
};

} // namespace mikudancestudio::ray
