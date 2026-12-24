#pragma once
#include "frame_compiler.hpp"
#include "graphics_context.hpp"
#include "mikudancestudio/graphics/types.hpp"
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace mikudancestudio::graphics {
class GraphicsHost;
}

namespace mikudancestudio::graphics::detail {

struct GraphicsRuntime {
    std::uint64_t id = 0;
    std::unique_ptr<GraphicsContext> context;
    FrameCommandStream stream;
    bool frameBegun = false;
    bool profileCompute = false;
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

    GraphicsRuntime();
    ~GraphicsRuntime();
};

// Per-runtime operations (do not depend on thread-local active binding).
bool WaitForPending(GraphicsRuntime& runtime, std::uint32_t timeoutMs, std::string& reason);
bool IsFenceComplete(GraphicsRuntime& runtime, std::uint64_t value);
bool WaitForFence(GraphicsRuntime& runtime, std::uint64_t value, std::uint32_t timeoutMs,
                  std::string& reason);
bool IsComputeFenceComplete(GraphicsRuntime& runtime, std::uint64_t value);
bool WaitForComputeFence(GraphicsRuntime& runtime, std::uint64_t value, std::uint32_t timeoutMs,
                         std::string& reason);
bool UnloadSceneGroup(GraphicsRuntime& runtime, std::uint64_t logicalScene, std::string& reason);

// Convenience wrappers that resolve the calling thread's active runtime (or fence runtimeId).
bool WaitForPending(std::uint32_t timeoutMs, std::string& reason);
bool IsFenceComplete(std::uint64_t value, std::uint64_t runtimeId = 0);
bool WaitForFence(std::uint64_t value, std::uint32_t timeoutMs, std::string& reason,
                  std::uint64_t runtimeId = 0);
bool IsComputeFenceComplete(std::uint64_t value, std::uint64_t runtimeId = 0);
bool WaitForComputeFence(std::uint64_t value, std::uint32_t timeoutMs, std::string& reason,
                         std::uint64_t runtimeId = 0);
bool UnloadSceneGroup(std::uint64_t logicalScene, std::string& reason);

// Thread-local active runtime & runtime ID registry (supports multiple live hosts).
std::shared_ptr<GraphicsRuntime> ActiveRuntimeShared();
GraphicsRuntime* ActiveRuntime();
std::shared_ptr<GraphicsRuntime> FindRuntime(std::uint64_t runtimeId);
std::uint64_t CurrentRuntimeId();
void SetCurrentRuntime(const std::shared_ptr<GraphicsRuntime>& runtime);
void ClearCurrentRuntime();
void ClearCurrentRuntimeIfMatches(const GraphicsRuntime* runtime);

class RuntimeBindGuard {
public:
    explicit RuntimeBindGuard(const std::shared_ptr<GraphicsRuntime>& runtime);
    ~RuntimeBindGuard();
    RuntimeBindGuard(const RuntimeBindGuard&) = delete;
    RuntimeBindGuard& operator=(const RuntimeBindGuard&) = delete;

private:
    std::uint64_t previousId_ = 0;
};

// Factories returning owned runtimes (do not impose single-host process limits).
std::shared_ptr<GraphicsRuntime> CreateOffscreenRuntime(GraphicsDeviceType deviceType,
                                                        std::uint32_t width, std::uint32_t height,
                                                        std::string& reason,
                                                        bool softwareDriver = false);
std::shared_ptr<GraphicsRuntime> CreateWindowRuntime(const rhi::SwapchainDesc& description,
                                                     const rhi::BackendOptions& options,
                                                     std::string& reason);
std::shared_ptr<GraphicsRuntime> CreateCompilerRuntime();
std::shared_ptr<GraphicsRuntime> CreateBorrowedComputeRuntime(rhi::Device&, GraphicsDeviceType);

// Internal accessor implemented in graphics_host.cpp.
std::shared_ptr<GraphicsRuntime> HostRuntime(GraphicsHost& host);

} // namespace mikudancestudio::graphics::detail
