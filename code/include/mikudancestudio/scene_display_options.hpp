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
enum class HybridRtQuality : std::uint8_t {
    Config = 0,
    Balanced = 1,
    Performance = 2
};
// Transient viewport diagnostics. Values match RayHybridSurfelSampleCS.
enum class SurfelDebugView : std::uint8_t {
    Off,
    Variance,
    Rays,
    Contributors,
    Freshness,
    RawDisks,
    AccumulatedDisks,
    IdDisks,
    Lifecycle,
    GiOnly,
    Coverage
};
constexpr bool IsSurfelDiskView(SurfelDebugView view) {
    return view >= SurfelDebugView::RawDisks && view <= SurfelDebugView::Lifecycle;
}
constexpr bool IsFullResolutionSurfelView(SurfelDebugView view) {
    return IsSurfelDiskView(view) || view == SurfelDebugView::GiOnly ||
           view == SurfelDebugView::Coverage;
}
enum class AmbientOcclusionMode : std::uint8_t {
    Inherit,
    Off,
    Gtao,
    Rtao,
    Cortao
};

// AO can override the sidecar independently of the other hybrid switches.
struct HybridRtDisplayOptions {
    bool overrideActive = false;
    bool enabled = false;
    bool rtShadows = true;
    AmbientOcclusionMode ao = AmbientOcclusionMode::Inherit;
    bool surfelGi = true;
    bool ssrPtFallback = true;
    bool svgf = true;
    HybridRtQuality quality = HybridRtQuality::Config;
    SurfelDebugView surfelDebug = SurfelDebugView::Off;
    bool freezeSurfels = false;
    bool operator==(const HybridRtDisplayOptions& o) const {
        return overrideActive == o.overrideActive && enabled == o.enabled &&
               rtShadows == o.rtShadows && ao == o.ao && surfelGi == o.surfelGi &&
               ssrPtFallback == o.ssrPtFallback && svgf == o.svgf && quality == o.quality &&
               surfelDebug == o.surfelDebug && freezeSurfels == o.freezeSurfels;
    }
    bool operator!=(const HybridRtDisplayOptions& o) const { return !(*this == o); }
};
// Live display switches, separate from PMM tracks and undoable document state.
struct SceneDisplayOptions {
    SceneRenderPath renderPath = SceneRenderPath::RayDefault;
    // Optional explicit path to a plain-text Ray-MMD parameter file (.txt).
    // Empty searches `<scene>.ray.txt`, `<sceneDir>/ray.txt`, `./ray.txt`.
    std::string rayConfigPath;
    HybridRtDisplayOptions hybridRt;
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
