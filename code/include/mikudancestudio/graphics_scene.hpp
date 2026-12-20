#pragma once
#include "graphics_host.hpp"
#include <array>
#include <filesystem>
#include <memory>
#include <string>

namespace mikudancestudio::runtime {
class SceneRuntime;
}

namespace mikudancestudio::graphics {

class GraphicsScene;
namespace detail {
const runtime::SceneRuntime* GraphicsSceneRuntime(const GraphicsScene&);
}

struct GraphicsModelSlot {
    std::uint8_t slot = 1;
    std::filesystem::path path;
};

struct GraphicsModelMotion {
    std::uint8_t slot = 1;
    std::filesystem::path path;
};

struct GraphicsCamera {
    std::array<float, 3> position{};
    std::array<float, 3> rotation{};
    float distance = -45;
    float fov = 45;
    std::uint8_t perspective = 0;
    // Per-channel Bezier controls x1,x2,y1,y2: position xyz, rotation,
    // distance, fov. All-zero is linear.
    std::array<std::array<std::uint8_t, 4>, 6> interpolation{};
    // Read back by CurrentCamera; SetCamera/SetCameraKey reject explicit
    // parent overrides until bone-attached camera editing is supported.
    std::int32_t parentModel = -1;
    std::int32_t parentBone = -1;
};

struct GraphicsSceneDesc {
    std::filesystem::path modelPath;
    std::filesystem::path assetsDirectory;
    // Restore PMM timeline playback trim as an enforced range on load.
    bool enforcePlaybackRange = false;
    // Optional PMM scene; modelPath supplies the fallback resolved model bytes.
    std::filesystem::path scenePath;
    // Optional PMM slot mapping: index N-1 supplies slot N. Missing entries
    // fall back to modelPath.
    std::vector<std::filesystem::path> modelPaths;
    // Explicit PMM slot mapping; takes precedence over modelPaths.
    std::vector<GraphicsModelSlot> modelSlots;
    // Optional per-slot VMD action tracks.
    std::vector<GraphicsModelMotion> modelMotions;
    // Optional VMD camera track; applied as a standalone camera override.
    std::filesystem::path cameraMotionPath;
    // Optional model VMD bound to slot 0.
    std::filesystem::path modelMotionPath;
    std::uint32_t width = 128, height = 128;
};

// Scene-layer convenience above Graphics: loads one PMX model and produces
// immutable SceneFrames. It owns CPU scene state, never a Device or Swapchain.
class GraphicsScene {
public:
    static constexpr std::uint32_t kDefaultAdvanceFrameLimit = 1000000;
    static std::unique_ptr<GraphicsScene> Load(const GraphicsSceneDesc& description,
                                               std::string& reason);
    ~GraphicsScene();
    GraphicsScene(const GraphicsScene&) = delete;
    GraphicsScene& operator=(const GraphicsScene&) = delete;

    bool Seek(std::uint32_t frame, std::string& reason);
    // Advance one frame; explicit playback trim wins over track-length bounds.
    bool Advance(std::string& reason);
    // Convert elapsed seconds to whole frames using the scene's FPS limit.
    bool AdvanceTime(double seconds, std::string& reason);
    // Drop retained sub-frame time, e.g. after an explicit Seek.
    void ResetPlaybackClock();
    // Maximum frames one AdvanceTime call may advance (default 1,000,000).
    void SetAdvanceFrameLimit(std::uint32_t frames);
    std::uint32_t AdvanceFrameLimit() const;
    void SetPlaybackLoop(bool enabled);
    bool PlaybackLoop() const;
    bool Build(SceneFrame& frame, std::string& reason) const;
    // Legacy path retained for A/B and compatibility: shadow cast is embedded
    // in the full scene frame instead of produced by ShadowGraph.
    bool BuildLegacy(SceneFrame& frame, std::string& reason) const;
    bool BuildShadowFrame(SceneFrame& frame, RenderTextureHandle& shadowTarget,
                          std::string& reason) const;
    // Build a shadow-only ShadowGraph frame and the full scene frame using that
    // shadow target. Both frames share a SceneRenderer namespace and must be
    // submitted in shadow -> main order.
    bool BuildWithShadowGraph(SceneFrame& mainFrame, SceneFrame& shadowFrame, std::string& reason,
                              bool forceShadow = false, bool depthOnly = true) const;
    // Compile the current scene frame into the public command-buffer transport.
    // Stage 1 carries an already compiled scene payload; submission goes through
    // Graphics::ExecuteCommandBuffer/Submit rather than GraphicsHost::SubmitFrame.
    bool BuildCommandBuffer(CommandBuffer& commands, RenderTextureHandle& target,
                            std::string& reason) const;
    std::uint64_t SceneId() const;
    // Highest camera/model VMD frame + 1; zero when no motion track is loaded.
    std::uint32_t FrameCount() const;
    // False when no VMD/manual-key range is known; Seek is then delegated to
    // the runtime without a public upper bound.
    bool HasFrameRange() const;
    // PMM playback trim from the session timeline; false for standalone scenes
    // or invalid/empty ranges.
    bool PlaybackRange(std::uint32_t& start, std::uint32_t& end) const;
    bool SetPlaybackRange(std::uint32_t start, std::uint32_t end, std::string& reason);
    // Persist the current PMM session (timeline/camera edits) to a file.
    bool SaveScene(const std::filesystem::path& path, std::string& reason) const;
    // Remove the explicit playback trim; Seek is bounded by FrameCount only.
    void ClearPlaybackRange();
    std::uint32_t CurrentFrame() const;
    // Delegate to the CPU runtime's physics mode (0 off, 1 on).
    bool SetPhysicsMode(unsigned mode, std::string& reason);
    // PMM FPS limit (30/60/1000); not a frame-range limit.
    bool SetFpsLimit(unsigned limit, std::string& reason);
    // Physics floor/collision ground; rendering floor visibility is separate.
    bool SetPhysicsFloor(bool enabled, std::string& reason);
    // Manual camera override for frames built after this call. A loaded
    // camera VMD still wins on subsequent Seek calls.
    bool SetCamera(const GraphicsCamera& camera, std::string& reason);
    // Manual camera keyframes; applied by Seek when no camera VMD is loaded.
    bool SetCameraKey(std::uint32_t frame, const GraphicsCamera& camera, std::string& reason);
    bool RemoveCameraKey(std::uint32_t frame, std::string& reason);
    // Effective camera for the current frame when a manual/camera override is
    // active; false when the scene uses its default/session camera only.
    bool CurrentCamera(GraphicsCamera& camera) const;
    bool HasCameraOverride() const;
    bool HasFixedCamera() const;
    bool HasCameraKeys() const;
    // Remove manual camera keys while retaining a fixed camera override.
    bool ClearCameraKeys();
    // Drop fixed/manual camera keys and restore the session/default camera.
    void ClearCameraOverride();

private:
    friend const runtime::SceneRuntime* detail::GraphicsSceneRuntime(const GraphicsScene&);
    struct Impl;
    bool SeekInternal(std::uint32_t frame, std::string& reason, bool resetClock);
    explicit GraphicsScene(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace mikudancestudio::graphics
