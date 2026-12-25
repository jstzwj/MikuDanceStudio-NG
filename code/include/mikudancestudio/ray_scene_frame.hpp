#pragma once

#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"
#include "mikudancestudio/scene_display_options.hpp"
#include "mikudancestudio/scene_render_list.hpp"
#include "mikudancestudio/viewport_display_background.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace mikudancestudio::ray {

struct RayMaterialParams;
// Resolve the shared MMD inputs before the raster and reference renderers
// specialize their lighting and transport.
void ApplySceneLight(const render::SceneLightSnapshot& light, RayConfig& config);
RayMaterialParams ResolveSceneMaterial(const render::SceneDrawItem& item, const RayConfig& config);
// The .x importer scales the encoded specular channels by 0.1.
float DecodeAccessoryIor(float channel);
std::array<float, 3> LinearAlbedo(const RayMaterialParams& material);

// Rows contain a pixel guard, three projected vertices per occluder, then
// two rows per candidate (NDC rectangle and nearest depth).
using HiZDispatch = std::function<bool(const std::vector<std::array<float, 4>>&, unsigned,
                                       std::vector<std::uint32_t>&)>;

// Resolve the active render path, honoring explicit options and the optional
// `MDS_RENDER_PATH=legacy|ray` environment override.
SceneRenderPath ResolveSceneRenderPath(const SceneDisplayOptions& display);

// Load RayConfig from `display.rayConfigPath`, `MDS_RAY_CONFIG`, or sidecar
// `.txt` files (`<scene>.ray.txt`, `<sceneDir>/ray.txt`, `./ray.txt`).
RayConfig ResolveRayConfig(const SceneDisplayOptions& display,
                           const std::filesystem::path& sceneHintPath = {});

// False when the list carries MMD material state the Ray-default path does
// not express yet: additive ("Add") material blending on model materials,
// which needs the native normal + additive two-pass, and unsupported tint
// cascades. PMX multiply/add sphere maps use evaluated per-subset tints.
// Additive accessories are supported (premultiplied additive forward layers).
// Hosts that can build the Legacy path should fall back rather than drop those
// pixels; the predicate is stable across a sequence, so the chosen renderer
// never switches mid-export.
bool SupportsRayDefault(const render::SceneRenderList& sceneList);

// Inputs outside the scene list that decide whether the Ray-MMD default path
// can render a frame. The viewport and the export job feed the same inputs into
// RayDefaultUnavailableReason so preview and export never pick different
// renderers for the same frame.
struct RayDefaultPathInputs {
    bool mmeEffects = false; // effects.assignments is non-empty
    bool wireframe = false;
    bool transparentModels = false;
    bool backgroundVideo = false;   // a background-video frame is present
    bool backgroundPicture = false; // a loaded background picture is present
    bool pipelineSupported = true;  // RHI can render Rgba16Float on a real device
};

// Empty when Ray-MMD may render `sceneList`; otherwise one stable reason code,
// checked in this order: "wireframe", "mme-effects", "transparent-models",
// "background-video", "background-picture", "ray-pipeline-unsupported",
// "scene-materials-unsupported". `sceneList` is only consulted after every
// input flag has passed, so callers may pass an empty list to classify inputs
// before extracting the scene.
std::string RayDefaultUnavailableReason(const render::SceneRenderList& sceneList,
                                        const RayDefaultPathInputs& inputs);

// Primary entry point: compile a renderer-agnostic SceneRenderList directly
// into the 19-pass Ray-MMD PBR RenderFrame, without building or scraping a
// legacy fixed-function RenderFrame. A compatible preview adapter can consume
// the completed hybrid image through FrameCopy::shared instead of a CPU upload.
bool BuildRaySceneFrame(const render::SceneRenderList& sceneList, const RayConfig& config,
                        rhi::RenderFrame& outFrame, std::string& reason,
                        bool* reusedSchedule = nullptr, const HiZDispatch& hiz = {},
                        const ViewportDisplayBackground* display = nullptr,
                        std::optional<std::array<std::uint8_t, 16>> sharedDevice = std::nullopt);

// Compatibility bridge: extracts a SceneRenderList from an already-built legacy
// RenderFrame and delegates to the primary SceneRenderList overload.
bool BuildRaySceneFrame(const rhi::RenderFrame& legacyFrame, const RayConfig& config,
                        std::uint32_t width, std::uint32_t height, rhi::RenderFrame& outFrame,
                        std::string& reason);

// Release the calling render worker's cached Hybrid RT resources.
void ResetRayHybridBridge();

} // namespace mikudancestudio::ray
