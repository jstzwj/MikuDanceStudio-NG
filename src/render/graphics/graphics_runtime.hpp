#pragma once
#include "frame_compiler.hpp"
#include "graphics_context.hpp"
#include "mikudancestudio/graphics/types.hpp"
#include <memory>
#include <set>

namespace mikudancestudio::graphics::detail {

struct GraphicsRuntime {
    std::unique_ptr<GraphicsContext> context;
    FrameCommandStream stream;
    bool frameBegun = false;
    GraphicsStats stats;
    rhi::CompletionToken pendingToken{};
    std::uint64_t lastSubmittedFence = 0;
    std::uint64_t lastCompletedFence = 0;
    std::uint64_t lastScene = 1;
    std::map<std::uint64_t, rhi::CompletionToken> pendingFences;
    std::map<std::uint64_t, rhi::ComputeToken> computeFences;
    std::uint64_t nextComputeFence = 1;
    std::uint64_t lastCompletedComputeFence = 0;
    std::map<std::uint64_t, std::set<std::uint64_t>> sceneFrames;
};

bool WaitForPending(std::uint32_t timeoutMs, std::string& reason);
bool IsFenceComplete(std::uint64_t value);
bool WaitForFence(std::uint64_t value, std::uint32_t timeoutMs, std::string& reason);
bool IsComputeFenceComplete(std::uint64_t value);
bool WaitForComputeFence(std::uint64_t value, std::uint32_t timeoutMs, std::string& reason);
bool UnloadSceneGroup(std::uint64_t logicalScene, std::string& reason);

GraphicsRuntime* ActiveRuntime();
void SwapActiveRuntime(std::unique_ptr<GraphicsRuntime>& slot);
bool CreateActiveRuntime(GraphicsDeviceType deviceType, std::uint32_t width, std::uint32_t height,
                         std::string& reason, bool softwareDriver = false);
bool CreateWindowRuntime(const rhi::SwapchainDesc& description, const rhi::BackendOptions& options,
                         std::string& reason);
void DestroyActiveRuntime();

} // namespace mikudancestudio::graphics::detail
