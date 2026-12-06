#pragma once

#include "mikudancestudio/graphics/types.hpp"
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// User-layer IR for the MME scene-script subset that Ray-MMD's ray.fx uses.
//
// This header belongs to src/render/scene_passes (see AGENTS.md "RenderGraph
// 分层约束"): it only depends on public graphics headers, never on the RHI.
//
// The script is a linear command stream. Its semantics are a sticky binding
// state: RenderColorTarget/RenderDepthStencilTarget stay in effect until the
// next binding, and Pass draws with that state. The IR materializes the state
// after every command so a lowerer never has to replay the script.

namespace mikudancestudio::graphics {

enum class RayTargetKind {
    Color,
    Depth,
    Offscreen
};

// One RENDERCOLORTARGET / RENDERDEPTHSTENCILTARGET declaration. The script only
// carries names; formats and viewport ratios come from the included libraries.
struct RayTargetDecl {
    std::string name;
    RayTargetKind kind = RayTargetKind::Color;
    // FX format token, e.g. "A16B16G16R16F". Empty = inherited/default RGBA8.
    std::string format;
    // ViewportRatio attribute; 1/1 is the full scene extent.
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    // Dimensions attribute (absolute pixels); 0 = derive from the viewport.
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// Sticky render-target binding state. Index -1 means "unbound".
struct RayBindingState {
    int color[4] = {-1, -1, -1, -1};
    int depth = -1;
};

enum class RayStepKind {
    BindColor,
    BindDepth,
    SetClearColor,
    SetClearDepth,
    ClearColor,
    ClearDepth,
    Draw,
    ScriptExternal,
    OffscreenTurn
};

struct RayStep {
    RayStepKind kind = RayStepKind::Draw;
    // Target index for Bind* steps; -1 unbinds.
    int target = -1;
    // Color slot for BindColor (0..3).
    std::uint32_t slot = 0;
    // Pass name for Draw, technique name for ScriptExternal.
    std::string name;
    // State after this step. Draw steps read the snapshot of the Draw itself.
    RayBindingState bindings;
    std::uint32_t sourceLine = 0;
};

// One Draw lowered pass: the attachments that were bound when it ran.
struct RayPassIr {
    std::string name;
    int colors[4] = {-1, -1, -1, -1};
    int depth = -1;
    std::uint32_t sourceLine = 0;
    std::uint32_t step = 0;
};

struct RayScriptIr {
    std::vector<RayTargetDecl> targets;
    std::vector<RayStep> steps;
    // Executed draws, one per `Pass=` command in declaration order.
    std::vector<RayPassIr> passes;
    // Declared technique pass entries (`pass Name {...}`) active under the same
    // defines. This is the unit MME compiles to SPIR-V; a declared entry may
    // never be bound by the default script (for example the SSDO blur passes
    // when SSDO_BLUR_RADIUS is 0).
    std::vector<std::string> declaredPasses;
    // Diagnostics used by the golden test: every executed command counts once.
    std::uint32_t commandCount = 0;
    std::uint32_t scriptExternalCount = 0;

    // Executed pass names with no declared entry (script/body mismatch).
    std::vector<std::string> UndeclaredPasses() const;
    int FindTarget(std::string_view name) const;
    int InternTarget(std::string_view name, RayTargetKind kind);
    std::size_t ColorTargetCount() const;
    std::size_t DepthTargetCount() const;
};

using RayDefines = std::map<std::string, long long>;

// Evaluates one MME #if expression against a define table. Undefined names are
// 0 and `defined(X)` is supported, matching the FX preprocessor. Used by the
// include-chain declaration walk so a target is never declared "missing" only
// because a guard was not evaluated.
bool EvaluateRayCondition(std::string_view expression, const RayDefines& defines);

// Parses "#define NAME value" lines (ray.conf / ray_advanced.conf). Non-numeric
// macros are ignored; an undefined name evaluates to 0 like the C preprocessor.
bool ParseRayDefines(std::string_view text, RayDefines& defines);

// Parses the Script attribute of every technique in an expanded effect source
// and evaluates #if/#ifdef/#ifndef/#elif/#else/#endif against `defines`.
// Fails closed on a command outside the supported subset, so a caller can fall
// back to the whole-frame DX9 path instead of rendering a partial frame.
bool ParseRayScript(std::string_view source, const RayDefines& defines, RayScriptIr& ir,
                    std::string& reason);

// Parses RENDERCOLORTARGET / RENDERDEPTHSTENCILTARGET declarations. Duplicated
// shared declarations are resolved by "last one wins".
bool ParseRayTargetDeclarations(std::string_view source, std::vector<RayTargetDecl>& out,
                                std::string& reason);

// Copies formats/scales/absolutes from declarations onto the script targets.
void MergeRayTargetDeclarations(const std::vector<RayTargetDecl>& declarations, RayScriptIr& ir);

// Maps an FX9 format token to the public GraphicsFormat. Returns false when the
// format is not available yet (A8L8/R16F/A2B10G10R10); the caller must fall
// back rather than substitute a different format.
bool ParseRayGraphicsFormat(std::string_view token, GraphicsFormat& format);

} // namespace mikudancestudio::graphics
