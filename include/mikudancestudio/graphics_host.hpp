#pragma once
#include "graphics/graphics.hpp"
#include "graphics/system_info.hpp"
#include <memory>
#include <string>

namespace mikudancestudio::graphics {

namespace detail { class SceneFrameAccess; }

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
    // Scene namespace used by the host; distinct per GraphicsScene.
    std::uint64_t SceneId() const;

private:
    struct Impl;
    explicit SceneFrame(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
    friend class detail::SceneFrameAccess;
};

enum class GraphicsWindowSystem { Win32, Cocoa, Xcb, Wayland, Android };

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
};

class GraphicsHost {
public:
    static std::unique_ptr<GraphicsHost> CreateOffscreen(std::uint32_t width,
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
    bool ReadTarget(const SceneFrame& frame, RenderTargetReadback& readback,
                    std::string& reason);
    bool ReadPresentation(RenderTargetReadback& readback, std::string& reason);
    bool SubmitFrame(const SceneFrame& frame, GraphicsFence* fence, std::string& reason);
    // Execute a compiled CommandBuffer through the public scheduling path and
    // finish the implicit frame. Caller must not have BeginFrame active.
    bool SubmitCommandBuffer(CommandBuffer& commands, GraphicsFence* fence,
                             std::string& reason);
    bool UnloadScene(std::uint64_t scene, std::string& reason);
    // Release one frame's render-scene resources; later frames of the same
    // logical scene remain readable.
    bool ReleaseFrame(const SceneFrame& frame, std::string& reason);
    // Diagnostic counts: submitted-but-unreleased frame namespaces and
    // submitted-but-not-yet-collected frames.
    std::size_t LiveFrameCount() const;
    std::size_t PendingFrameCount() const;
    // Backend-owned device memory when available; zeros for non-Vulkan.
    GraphicsMemoryStats MemoryStats() const;
    bool Resize(std::uint32_t width, std::uint32_t height, std::string& reason);
    bool Present(std::string& reason);
    GraphicsDeviceType DeviceType() const;
    SystemInfoSnapshot Info() const;

private:
    struct Impl;
    explicit GraphicsHost(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace mikudancestudio::graphics
