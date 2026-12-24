#pragma once
#include "graphics/graphics.hpp"
#include "graphics/system_info.hpp"
#include <memory>
#include <string>

namespace mikudancestudio::graphics {

namespace detail {
struct HostAccess;
} // namespace detail

namespace detail {
class SceneFrameAccess;
}

// Immutable scene snapshot produced by the scene layer and imported into the
// Graphics host. Applications never inspect or construct RHI frames directly.
class SceneFrame {
public:
    SceneFrame();
    ~SceneFrame();
    SceneFrame(SceneFrame&&) noexcept;
    SceneFrame& operator=(SceneFrame&&) noexcept;
    SceneFrame(const SceneFrame&) = delete;
    SceneFrame& operator=(const SceneFrame&) = delete;
    bool Empty() const;
    // Final RGBA8 target identity; zero when the frame has no final product.
    RenderTextureHandle FinalTarget() const;
    // Renderer scene namespace needed when a RenderGraph samples a target
    // produced by this frame.
    std::uint64_t RenderSceneId() const;
    // Scene namespace used by the host; distinct per GraphicsScene.
    std::uint64_t SceneId() const;
    // Optional shadow-only producer frame submitted before this frame.
    const SceneFrame* ShadowFrame() const;
    void AttachShadowFrame(SceneFrame shadowFrame);

private:
    struct Impl;
    explicit SceneFrame(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
    friend class detail::SceneFrameAccess;
};

enum class GraphicsWindowSystem {
    Win32,
    Cocoa,
    Xcb,
    Wayland,
    Android
};

struct GraphicsWindowDesc {
    GraphicsWindowSystem system = GraphicsWindowSystem::Xcb;
    std::uintptr_t handle = 0;
    // XCB/Wayland: Display*/wl_display*; Win32/Cocoa/Android: 0.
    std::uintptr_t display = 0;
    std::uint32_t width = 0, height = 0;
};

// Host-only lifetime owner. Applications record through CommandBuffer/Graphics;
// device and swapchain details stay inside the implementation.
struct GraphicsMemoryStats {
    std::uint64_t allocatedBytes = 0;
    std::uint64_t peakAllocatedBytes = 0;
    std::uint64_t targetCreations = 0, targetReuses = 0, pooledTargetBytes = 0;
    std::uint64_t replayUploads = 0, replayReuses = 0, pooledReplayBytes = 0;
};

class GraphicsHost {
public:
    static std::unique_ptr<GraphicsHost> CreateOffscreen(std::uint32_t width, std::uint32_t height,
                                                         GraphicsDeviceType deviceType,
                                                         std::string& reason);
    // Explicitly select the backend's CPU/software Vulkan driver (e.g. Mesa Lavapipe)
    // for deterministic software rasterization and VK_KHR_ray_query ray tracing.
    static std::unique_ptr<GraphicsHost> CreateOffscreenSoftware(std::uint32_t width,
                                                                 std::uint32_t height,
                                                                 GraphicsDeviceType deviceType,
                                                                 std::string& reason);
    static std::unique_ptr<GraphicsHost> CreateForWindow(const GraphicsWindowDesc& window,
                                                         GraphicsDeviceType deviceType,
                                                         std::string& reason);
    ~GraphicsHost();
    GraphicsHost(const GraphicsHost&) = delete;
    GraphicsHost& operator=(const GraphicsHost&) = delete;

    bool BeginFrame(std::string& reason);
    bool EndFrame(std::string& reason);
    bool ReadTarget(RenderTextureHandle target, RenderTargetReadback& readback,
                    std::string& reason);
    // Explicit scene namespace; avoids relying on the most recently submitted
    // scene when several SceneFrames are alive.
    bool ReadTarget(const SceneFrame& frame, RenderTargetReadback& readback, std::string& reason);
    bool ReadPresentation(RenderTargetReadback& readback, std::string& reason);
    bool SubmitFrame(const SceneFrame& frame, GraphicsFence* fence, std::string& reason);
    // Execute a compiled CommandBuffer through the public scheduling path and
    // finish the implicit frame. Caller must not have BeginFrame active.
    bool SubmitCommandBuffer(CommandBuffer& commands, GraphicsFence* fence, std::string& reason);
    // Add a GPU dependency from the graphics submission to an outstanding
    // asynchronous compute fence. The graphics queue waits on the compute
    // timeline semaphore; no CPU wait is performed.
    bool SubmitCommandBuffer(CommandBuffer& commands, GraphicsFence* fence,
                             const ComputeFence* waitForCompute, std::string& reason);
    // Wait for all submissions started by this host/runtime (including
    // non-blocking ExecuteCommandBufferAsync work) to complete.
    bool WaitForPending(std::uint32_t timeoutMs, std::string& reason);
    bool UnloadScene(std::uint64_t scene, std::string& reason, RenderTextureHandle keepTarget = {},
                     RenderTextureHandle keepTarget2 = {});
    // Release one frame's render-scene resources; later frames of the same
    // logical scene remain readable.
    bool ReleaseFrame(const SceneFrame& frame, std::string& reason);
    // Diagnostic counts: submitted-but-unreleased frame namespaces and
    // submitted-but-not-yet-collected frames.
    std::size_t LiveFrameCount() const;
    std::size_t PendingFrameCount() const;
    // Recycle completed frame-local targets up to this estimated idle byte
    // budget. Disabled by default. Shrinking the budget retires excess images.
    void SetTargetPoolBudget(std::size_t bytes);
    void SetReplayPoolBudget(std::size_t bytes);
    // Request per-dispatch GPU timestamps for synchronous render graph compute runs.
    void SetComputeProfiling(bool enabled);
    // Target cache counters plus backend memory totals where available.
    GraphicsMemoryStats MemoryStats() const;
    // Register a target produced by an external/SceneFrame path so a
    // RenderGraph can import and sample it. The target id must match the
    // renderer's scene namespace and inverted extent.
    bool RegisterTarget(RenderTextureHandle target, const RenderTextureDesc& description,
                        std::string& reason);
    // Register every target of a compiled SceneFrame so a RenderGraph can
    // import and replay it.
    bool RegisterFrameTargets(const SceneFrame& frame, std::string& reason);
    bool Resize(std::uint32_t width, std::uint32_t height, std::string& reason);
    bool Present(std::string& reason);
    GraphicsDeviceType DeviceType() const;
    SystemInfoSnapshot Info() const;

    // RAII scope that binds this host as the calling thread's active Graphics
    // runtime for static Graphics::* / SystemInfo::Current() calls, restoring
    // the previous binding on exit. Multiple GraphicsHost instances may coexist
    // in the same process (e.g. hardware RADV + software Lavapipe RT).
    class BindScope {
    public:
        explicit BindScope(GraphicsHost& host);
        ~BindScope();
        BindScope(const BindScope&) = delete;
        BindScope& operator=(const BindScope&) = delete;
        BindScope(BindScope&& other) noexcept;
        BindScope& operator=(BindScope&&) = delete;

    private:
        std::uint64_t previousRuntimeId_ = 0;
        bool active_ = false;
    };

    void MakeCurrent();
    static void ClearCurrent();
    bool IsCurrent() const;
    BindScope Bind() { return BindScope(*this); }

private:
    struct Impl;
    explicit GraphicsHost(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
    friend class RenderGraph;
    friend struct detail::HostAccess;
};

} // namespace mikudancestudio::graphics
