#pragma once

#include "mikudancestudio/rhi_model_replay.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace mikudancestudio::render {

// Renderer-agnostic camera snapshot produced from SceneRuntime + SceneRenderSettings.
struct SceneCameraSnapshot {
    std::array<float, 16> view{
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1,
    };
    std::array<float, 16> projection{
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1,
    };
    std::array<float, 16> world{
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1,
    };
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float fovDegrees = 30.0f;
    float nearZ = 0.5f;
    float farZ = 1000.0f;
};

// Primary directional light snapshot synchronized with MMD's scene light state.
struct SceneLightSnapshot {
    bool enabled = true;
    // Direction the light rays travel (DX9/MMD light direction convention).
    std::array<float, 3> direction{-0.5f, -1.0f, -0.5f};
    std::array<float, 3> color{0.6f, 0.6f, 0.6f};
};

// Renderer-agnostic material properties + immutable CPU texture snapshots.
struct SceneMaterialSnapshot {
    std::array<float, 4> diffuse{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<float, 3> ambient{0.0f, 0.0f, 0.0f};
    std::array<float, 3> specular{0.0f, 0.0f, 0.0f};
    std::array<float, 3> emissive{0.0f, 0.0f, 0.0f};
    float shininess = 5.0f;
    bool doubleSided = false;
    bool additive = false;
    // UV scale and offset of screen.bmp in the captured frame. Zero disables capture.
    std::array<float, 4> screenUv{};
    // MMD outline (edge) intent. PMX materials carry their own edge colour and
    // size; PMD materials share the document-wide outline colour. The expanded
    // positions live in SceneDrawItem::outlineVertices, so consumers draw the
    // same MMD geometry instead of re-deriving the extrusion.
    bool drawsOutline = false;
    std::array<float, 4> outlineColor{0.0f, 0.0f, 0.0f, 1.0f};
    // A bound base, toon or additional-UV texture needs the legacy tint cascade
    // at some point in this motion. Independent of the evaluated morph weight.
    bool materialTintMorphs = false;
    std::shared_ptr<const rhi::ModelReplayResource> baseTexture;
    std::shared_ptr<const rhi::ModelReplayResource> sphereTexture;
    std::shared_ptr<const rhi::ModelReplayResource> toonTexture;
    // For accessories diffuse alpha includes this animated object opacity.
    float objectOpacity = 1.f;
    std::uint8_t sphereMode = 0; // PMX sphere mapping: 1 multiply, 2 add
    std::array<float, 4> sphereMultiply{1, 1, 1, 1}, sphereAdd{};
};

// Single posed mesh subset ready for consumption by Ray-MMD, Software RT, or
// any future renderer without scraping a legacy fixed-function RenderFrame.
struct SceneDrawItem {
    // 1 + modelSlot for PMD/PMX models, 257 + accessorySlot for X accessories.
    std::uint32_t sceneObject = 0;
    int sceneSubset = -1;
    std::array<float, 16> world{
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1,
    };
    rhi::VertexLayout vertexLayout = rhi::VertexLayout::PositionNormalUv;
    std::shared_ptr<const rhi::ModelReplayResource> vertices;
    // MMD outline geometry in `vertexLayout` with positions already expanded
    // along the posed normals. Shared by every subset of the model; null when
    // the model has no MMD edge. Consumers that draw the outline must use
    // these bytes (or skip it) because per-vertex PMX edge scales cannot be
    // reproduced from a single shader constant.
    std::shared_ptr<const rhi::ModelReplayResource> outlineVertices;
    std::shared_ptr<const rhi::ModelReplayResource> indices;
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    SceneMaterialSnapshot material;
    // Exact accessory placement before MMD folds in the orbit. Recovering it
    // by inverse multiplication introduces camera-dependent BVH cache misses.
    std::optional<std::array<float, 16>> accessoryPlacement;
    bool animatedPlacement = false;
};

// Optional MMD coordinate ground grid overlay lines.
struct SceneGroundGridSnapshot {
    std::vector<rhi::ModelReplayDraw> lineDraws;
    std::vector<std::shared_ptr<const rhi::ModelReplayResource>> resources;
};

// Complete renderer-agnostic snapshot of a posed scene at one frame.
struct SceneRenderList {
    SceneCameraSnapshot camera;
    SceneLightSnapshot light;
    std::vector<SceneDrawItem> draws;
    SceneGroundGridSnapshot groundGrid;
    rhi::HistoryIdentity source;
    // A real-time playback tick may span several 30 Hz timeline frames.
    bool playing = false;
};

} // namespace mikudancestudio::render
