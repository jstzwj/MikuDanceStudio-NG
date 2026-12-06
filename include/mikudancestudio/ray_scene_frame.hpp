#pragma once

#include "mikudancestudio/ray_config.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"
#include "mikudancestudio/scene_display_options.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace mikudancestudio::ray {

// Resolve the active render path, honoring explicit options and the optional
// `MDS_RENDER_PATH=legacy|ray` environment override.
SceneRenderPath ResolveSceneRenderPath(const SceneDisplayOptions& display);

// Load RayConfig from `display.rayConfigPath`, `MDS_RAY_CONFIG`, or sidecar
// `.txt` files (`<scene>.ray.txt`, `<sceneDir>/ray.txt`, `./ray.txt`).
RayConfig ResolveRayConfig(const SceneDisplayOptions& display,
                           const std::filesystem::path& sceneHintPath = {});

// Convert a Legacy MMD scene RenderFrame (containing deformed PMD/PMX/X mesh
// resources, textures, camera matrices, and light state) into the complete
// 19-pass Ray-MMD PBR RenderFrame using the built-in SPIR-V shaders.
bool BuildRaySceneFrame(const rhi::RenderFrame& legacyFrame, const RayConfig& config,
                        std::uint32_t width, std::uint32_t height,
                        rhi::RenderFrame& outFrame, std::string& reason);

} // namespace mikudancestudio::ray
