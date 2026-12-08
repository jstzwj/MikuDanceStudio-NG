#pragma once
#include "rhi_frame_passes.hpp"
#include <cstdint>
#include <vector>

namespace mikudancestudio::rhi {
// Options for the deterministic frame-graph compiler. Transformations are
// explicit and can be disabled independently; the emitted frame is always
// revalidated before it is returned.
struct FrameGraphOptions {
    // Move independent passes earlier when they write the same target set as
    // the previous pass. Dependent passes never reorder.
    bool reorder = true;
    // Merge adjacent passes with compatible attachments and load/store state.
    bool mergePasses = true;
    // Drop passes without attachments, samples, mip generation or draws.
    bool cullEmptyPasses = true;
    // Turn an intermediate Store into Discard when no later pass reads the
    // contents and a later write replaces the whole target. FinalColor,
    // history and externally visible final stores are retained.
    bool trimIntermediateStores = true;
    // Keep every declared target externally visible. When false, only
    // finalColor and history targets are roots; unreferenced writer passes and
    // their now-unused uploads are removed. ReadTarget callers need true.
    bool preserveExternalTargets = true;
};

struct FrameGraphEdge {
    std::uint32_t producer = 0, consumer = 0;
    std::uint64_t target = 0;
};

struct FrameGraphLifetime {
    std::uint64_t target = 0;
    std::uint32_t firstPass = 0, lastPass = 0;
    bool used = false, read = false;
};

struct FrameGraphStats {
    std::uint32_t inputPasses = 0, outputPasses = 0;
    std::uint32_t culledPasses = 0, mergedPasses = 0, reorderedPasses = 0;
    std::uint32_t edges = 0, maxLiveTargets = 0, transientTargets = 0;
    std::uint32_t aliasCandidates = 0, trimmedStores = 0;
};

// A compiled plan. `schedule[i]` is the input pass index emitted at position i;
// merged passes retain the earlier pass index. Edges refer to input indices.
struct FrameGraphPlan {
    RenderFrame frame;
    std::vector<std::uint32_t> schedule;
    std::vector<FrameGraphEdge> edges;
    std::vector<FrameGraphLifetime> lifetimes;
    FrameGraphStats stats;
};

// Single-entry cache for ordered graphs. Owns only a structural key, pass
// indices and scheduling statistics. Dynamic draws and resources are rebound
// from the caller's frame. Options requiring transformations use the full compiler.
class FrameGraphScheduleCache {
public:
    ModelReplayResult Compile(RenderFrame&, const FrameGraphOptions&, FrameGraphStats&);
    std::uint64_t Hits() const { return hits_; }

private:
    std::vector<std::uint64_t> key_, scratch_;
    std::vector<std::uint32_t> schedule_;
    FrameGraphStats stats_;
    std::uint64_t hits_ = 0;
};

// Compiles a frame into a dependency-scheduled, optionally merged frame. RAW,
// WAR and WAW edges are derived from attachments, sampled targets, mip
// generation and load operations. The result is validated with
// ValidateRenderFrame; failure leaves `plan` empty and reports the reason.
ModelReplayResult CompileRenderGraph(const RenderFrame&, const FrameGraphOptions&,
                                     FrameGraphPlan&);
// In-place convenience wrapper. On failure the input frame is unchanged.
ModelReplayResult CompileRenderGraph(RenderFrame&, const FrameGraphOptions&,
                                     FrameGraphStats* = nullptr);
}
