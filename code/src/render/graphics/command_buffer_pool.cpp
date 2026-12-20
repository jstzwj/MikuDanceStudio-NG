#include "mikudancestudio/graphics/command_buffer_pool.hpp"
#include <algorithm>
#include <memory>
#include <mutex>
#include <vector>

namespace mikudancestudio::graphics {
namespace {

constexpr std::size_t kPoolLimit = 64;

struct PoolState {
    std::mutex mutex;
    std::vector<std::unique_ptr<CommandBuffer>> owned;
    std::vector<CommandBuffer*> available;
    PoolStats stats;
};

PoolState& State() {
    static PoolState state;
    return state;
}

} // namespace

CommandBuffer* CommandBufferPool::Get(const char* name) {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    CommandBuffer* buffer = nullptr;
    if (!state.available.empty()) {
        buffer = state.available.back();
        state.available.pop_back();
        ++state.stats.reuses;
    } else {
        if (state.owned.size() >= kPoolLimit)
            return nullptr;
        state.owned.push_back(std::make_unique<CommandBuffer>());
        buffer = state.owned.back().get();
        ++state.stats.allocations;
    }
    buffer->Clear();
    buffer->SetName(name ? name : "");
    ++state.stats.gets;
    state.stats.bytes = state.owned.size() * sizeof(CommandBuffer);
    return buffer;
}

bool CommandBufferPool::Release(CommandBuffer* buffer) {
    if (!buffer)
        return false;
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto owned = std::find_if(state.owned.begin(), state.owned.end(),
                                    [&](const std::unique_ptr<CommandBuffer>& entry) {
                                        return entry.get() == buffer;
                                    });
    if (owned == state.owned.end())
        return false;
    if (std::find(state.available.begin(), state.available.end(), buffer) != state.available.end())
        return false;
    buffer->Clear();
    buffer->SetName({});
    state.available.push_back(buffer);
    ++state.stats.releases;
    return true;
}

PoolStats CommandBufferPool::Stats() {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.stats;
}

} // namespace mikudancestudio::graphics
