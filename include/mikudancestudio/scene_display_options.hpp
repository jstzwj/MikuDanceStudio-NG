#pragma once
#include <cstdint>
#include <array>
#include <string>
namespace mikudancestudio {
// Primary scene rendering pipeline selector.
// RayDefault runs the complete 19-pass Ray-MMD PBR RenderGraph pipeline by
// default (configured via plain-text ray.txt). Legacy retains the original
// MMD v9.32 fixed-function toon pipeline.
enum class SceneRenderPath : std::uint8_t {
    RayDefault = 0,
    Legacy = 1,
    RayTracing = 2, // CPU reference, persisted by previous releases.
    RayTracingGpu = 3
};
constexpr bool IsRayTracing(SceneRenderPath path) {
    return path == SceneRenderPath::RayTracing || path == SceneRenderPath::RayTracingGpu;
}
// Live display switches, separate from PMM tracks and undoable document state.
struct SceneDisplayOptions {
    SceneRenderPath renderPath = SceneRenderPath::RayDefault;
    // Optional explicit path to a plain-text Ray-MMD parameter file (.txt).
    // Empty searches `<scene>.ray.txt`, `<sceneDir>/ray.txt`, `./ray.txt`.
    std::string rayConfigPath;
    bool transparentModels = false;
    bool hideModels = false;
    bool mipmaps = true;
    bool wireframe = false;
    bool antialiasing = true;
    bool physicsBodies = false;
    // PMM loading initializes each model's displayState to zero without
    // resetting the global effect parameter. Ordinary model imports inherit it.
    std::array<bool, 255> opaqueModels{};
    bool Transparent(std::uint8_t slot) const {
        return transparentModels && slot < opaqueModels.size() && !opaqueModels[slot];
    }
};
}
