#pragma once
#include "command_buffer_internal.hpp"
#include "resource_registry.hpp"
#include "mikudancestudio/rhi_render_graph.hpp"

namespace mikudancestudio::graphics::detail {

struct OfflineGraphOutput {
    rhi::FrameGraphScheduleCache& cache;
    rhi::RenderFrame frame;
};

struct CompiledFrame {
    rhi::RenderFrame frame;
};

// Identity compiler: one ordered command stream -> one immutable RenderFrame.
// M2 supports targets, clears, fullscreen RGBA8 blits, temporary targets and
// mip generation. Draws/copies/custom materials report unsupported instead of
// producing a partial frame.
bool CompileFrame(const FrameCommandStream& stream, const ResourceRegistry& registry,
                  CompiledFrame& compiled, std::string& reason);

} // namespace mikudancestudio::graphics::detail
