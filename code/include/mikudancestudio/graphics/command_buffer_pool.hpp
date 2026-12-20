#pragma once
#include "command_buffer.hpp"

namespace mikudancestudio::graphics {

// Reuses CPU command containers. Scheduling copies commands into the frame
// stream, so a buffer can be released immediately after ExecuteCommandBuffer.
class CommandBufferPool {
public:
    static CommandBuffer* Get(const char* name = nullptr);
    static bool Release(CommandBuffer* buffer);
    static PoolStats Stats();
};

} // namespace mikudancestudio::graphics
