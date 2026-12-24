#pragma once
#include "rhi_model_replay.hpp"
#include "rhi_frame_passes.hpp"

namespace mikudancestudio::rhi {
enum class FrameOutput {
    Offscreen,
    Presentation
};
// Scene namespaces must be nonzero and unique while loaded. Versions identify
// immutable content, not GPU handles. Explicit unload allows namespace reuse.
struct SceneRendererStats {
    std::uint64_t uploads = 0, uploadBytes = 0, textureUploads = 0, targetRebuilds = 0,
                  submissions = 0;
    std::uint64_t bufferCreations = 0, bufferReuses = 0, bufferWaits = 0;
    std::size_t pooledBuffers = 0, pooledBufferBytes = 0, residentBufferBytes = 0,
                retiringBufferBytes = 0, peakRetiringResources = 0;
    std::size_t residentResources = 0, retiringResources = 0, cpuResources = 0;
    std::size_t residentTargets = 0;
    std::uint64_t targetCreations = 0, targetReuses = 0;
    std::size_t pooledTargets = 0, pooledTargetBytes = 0;
    std::uint64_t replayReuses = 0;
    std::size_t pooledReplayBytes = 0;
};
class PreparedModelFrame {
public:
    PreparedModelFrame();
    ~PreparedModelFrame();
    PreparedModelFrame(PreparedModelFrame&&) noexcept;
    PreparedModelFrame& operator=(PreparedModelFrame&&) noexcept;
    PreparedModelFrame(const PreparedModelFrame&) = delete;
    PreparedModelFrame& operator=(const PreparedModelFrame&) = delete;

private:
    struct Data;
    std::unique_ptr<Data> data;
    friend class SceneRenderer;
};
// Single owner / render thread. The device must outlive the renderer. Frames
// are CPU command snapshots, not a second native device or GPU resource owner.
class SceneRenderer {
public:
    // Per logical resource in a single-version stream, including its current
    // allocation. Explicit simultaneous versions raise the bound to active+1.
    // Reuse never overwrites a current version or pending GPU submission.
    static constexpr unsigned BufferSlots = 4;
    explicit SceneRenderer(Device&);
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;
    ModelReplayResult Prepare(std::uint64_t scene, const ModelReplayStream&, PreparedModelFrame&,
                              FrameOutput = FrameOutput::Offscreen);
    ModelReplayResult Prepare(std::uint64_t scene, const RenderFrame&, PreparedModelFrame&,
                              FrameOutput = FrameOutput::Offscreen);
    bool ReadTarget(std::uint64_t scene, std::uint64_t target, AttachmentReadback&);
    // Native GPU handle of a resident render target in `scene`, or invalid when
    // absent. Allows same-device compute passes in an interleaved RenderGraph
    // to read rendered targets without CPU readback.
    Handle TargetHandle(std::uint64_t scene, std::uint64_t target) const;
    // No target reconstruction, uploads, validation scans, or readback here.
    // A new Prepare for the same scene invalidates the prior prepared frame.
    ModelReplayResult Submit(const PreparedModelFrame&, CompletionToken&);
    bool Collect();
    // Retire all frame resources and version stamps. Up to two named history targets
    // can remain resident for the next submission under the same scene ID.
    bool Unload(std::uint64_t scene, std::uint64_t keepTarget = 0, std::uint64_t keepTarget2 = 0);
    // Opt in to recycling completed, frame-local attachments across scene
    // unloads. The budget covers estimated idle image bytes. Zero disables it.
    void SetTargetPoolBudget(std::size_t bytes);
    // Optional cache of completed immutable uploads. Namespace/version validation
    // still applies, and a hit requires identical descriptors and payload.
    void SetReplayPoolBudget(std::size_t bytes);
    // Wait for old-device work before releasing handles, retain CPU snapshots.
    bool Rebind(Device&, std::uint32_t timeoutMs = 5000);
    // Release old GPU ownership while preserving CPU versions. Required before
    // recreating a removed native device on APIs that reuse per-adapter devices.
    bool Detach(std::uint32_t timeoutMs = 5000);
    SceneRendererStats Stats() const;

private:
    ModelReplayResult PrepareImpl(std::uint64_t, const ModelReplayStream&, PreparedModelFrame&,
                                  FrameOutput, const RenderFrame*);
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
