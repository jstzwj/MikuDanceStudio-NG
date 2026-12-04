#pragma once
#include "command_buffer_internal.hpp"
#include "resource_registry.hpp"
#include "mikudancestudio/rhi_frame_passes.hpp"

namespace mikudancestudio::graphics::detail {

// Convert a fully evaluated scene RenderFrame into public command-buffer
// commands plus a private resource registry. Programs carry the evaluated MMD
// draw; targets are addressed by their native IDs so compilation can resolve
// attachments without a global registry.
bool CompileSceneCommands(const rhi::RenderFrame& frame, FrameCommandStream& commands,
                          ResourceRegistry& registry, std::string& reason);

} // namespace mikudancestudio::graphics::detail
