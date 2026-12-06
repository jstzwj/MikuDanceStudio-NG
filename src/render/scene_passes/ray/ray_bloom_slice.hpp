#pragma once

#include "mikudancestudio/graphics/render_graph.hpp"
#include "ray_script_ir.hpp"
#include <array>
#include <cstdint>

// Bloom vertical slice for the Ray-MMD scene script (user layer).
//
// Lowers exactly three passes of the DeferredLighting script into a
// graphics::RenderGraph:
//
//   GlareDetection  : ShadingMap          -> DownsampleMap1st   (RGBA16F, 0.5x)
//   BloomBlurX1     : DownsampleMap1st    -> BloomMap1stTemp    (RGBA16F, 0.5x)
//   BloomBlurY1     : BloomMap1stTemp     -> BloomMap1st        (RGBA16F, 0.5x)
//
// It is deliberately narrow: the shader programs are supplied by the caller
// (the pixel path) and every sampled graph target is declared with ReadTexture
// so graph culling keeps its producer.

namespace mikudancestudio::graphics {

// Truncating viewport-ratio scaling. MME sizes a ratio target with an integer
// conversion of viewport * ratio, so 65 * 0.5 is 32, not 33.
std::uint32_t RayScaledExtent(std::uint32_t extent, float scale);

std::size_t RayBloomPassCount();
// "GlareDetection", "BloomBlurX1", "BloomBlurY1" in script order.
const char* RayBloomPassName(std::size_t index);
// Graph target written by pass `index`.
const char* RayBloomWriteTarget(std::size_t index);
// Graph target sampled by pass `index` (the previous pass output).
const char* RayBloomSampleTarget(std::size_t index);

struct RayBloomSliceDesc {
    // Imported full-size RGBA16F ray "ShadingMap" (caller owns it).
    RenderTextureHandle source;
    // Viewport extent used for the 0.5x targets.
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // Optional caller-owned RGBA16F targets indexed like RayBloomWriteTarget.
    // When an entry is set the slice imports it instead of creating a transient,
    // which lets a pixel harness ReadTarget() the intermediate result after
    // submission (pure colour -> pure colour, impulse -> blur shape, X vs Y
    // direction). Unset entries stay graph-owned transients.
    std::array<RenderTextureHandle, 3> importedTargets{};
    // Additional graph targets each pass samples besides the chain input. A
    // compiled ray pass can read more than the previous stage (GlareDetection
    // also samples the G-buffer for glare rejection); they must be declared with
    // ReadTexture or ResolveSampled cannot resolve them and culling would drop
    // their producers.
    std::array<std::vector<RenderGraphTextureHandle>, 3> extraSampled{};
    // Optional draw recorders, in RayBloomPassName order. Empty entries leave
    // attachment-only passes, which is all a structure test needs.
    //
    // The pixel/A-B harness owns FX9 -> program translation and fills these:
    //   draws[i](context) should
    //     1. set that pass' constants (SetConstantBuffer; layout is the program's
    //        b0..b3, authored by the harness, not by the lowering),
    //     2. bind the sampled input with
    //        context.Commands().SetTexture(0,
    //            context.ResolveSampled(<the sampled handle for pass i>)),
    //     3. draw the fullscreen quad with its program material.
    // The lowering has already declared the color attachment and the sampled
    // dependency (ReadTexture), so a recorder must not re-declare them; the
    // sampled handle for pass i is `source` for GlareDetection, `downsample` for
    // BloomBlurX1 and `blurTemp` for BloomBlurY1 (see RayBloomSampleTarget).
    std::array<RenderGraphRenderFunc, 3> draws{};
};

struct RayBloomSliceResult {
    RenderGraphTextureHandle source;
    RenderGraphTextureHandle downsample; // DownsampleMap1st
    RenderGraphTextureHandle blurTemp;   // BloomMap1stTemp
    RenderGraphTextureHandle bloom;      // BloomMap1st
    std::uint32_t passCount = 0;
    // ray.fx keeps the full-size DepthBuffer bound through the 0.5x bloom chain.
    // The slice does not attach it: those passes have ZEnable/ZWriteEnable/
    // StencilEnable off, and NG requires attachment extents to match. The flag
    // records that the script binding was seen and deliberately elided (pass
    // state parsing is required before this can be generalized).
    bool depthBound = false;
};

// Pre-flight check. Never touches a graph, so a caller can reject the slice and
// use the whole-frame DX9 fallback without leaving a partial frame behind.
bool ValidateRayBloomSlice(const RayScriptIr& ir, std::string& reason);

// Lowers the slice into `graph` (which must be between Begin and End).
// On failure nothing is added to the graph: validation runs first and resource
// descriptions are resolved before the first graph mutation.
bool AddRayBloomSlicePasses(RenderGraph& graph, const RayScriptIr& ir,
                            const RayBloomSliceDesc& desc, RayBloomSliceResult& out,
                            std::string& reason);

} // namespace mikudancestudio::graphics
