#pragma once

#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"

namespace mikudancestudio::rt {

// Device-owner-thread state, released before its borrowed device is retired.
// A snapshot is immutable for the lifetime of the FrameCopy lease.
class ResidentScheme3Preview {
public:
    explicit ResidentScheme3Preview(rhi::Device&);
    ~ResidentScheme3Preview();
    ResidentScheme3Preview(const ResidentScheme3Preview&) = delete;
    ResidentScheme3Preview& operator=(const ResidentScheme3Preview&) = delete;

    struct Result {
        std::shared_ptr<const rhi::ResidentRgbaTexture> image;
        unsigned samples = 0;
    };
    bool Advance(const std::shared_ptr<ReferencePreview>& owner, const RtScene*, const RtCamera*,
                 const Float3* sun, const RtRenderOptions&, const rhi::BackendOptions&,
                 unsigned width, unsigned height, Result&, std::string& engine, std::string& reason,
                 const std::atomic_bool* cancelled);
    void Collect();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Runs only the same-device GPU work on the device owner. Scene cooking and
// the independent fallback renderer remain on the calling worker.
using ResidentPreviewDispatch =
    std::function<bool(const std::function<bool(ResidentScheme3Preview&)>&)>;

} // namespace mikudancestudio::rt

namespace mikudancestudio::render {

bool TraceSceneFrameResident(const SceneRenderList&, const SceneDisplayOptions&,
                             const std::filesystem::path&, rhi::RenderFrame&, std::string&,
                             const rhi::BackendOptions&, const std::atomic_bool*,
                             const std::shared_ptr<rt::ReferencePreview>&, bool restart,
                             bool cameraOnly, const rt::ResidentPreviewDispatch&,
                             // Document renderWidth/renderHeight; zero keeps the
                             // viewport-derived bounded fallback.
                             unsigned previewWidth = 0, unsigned previewHeight = 0);

} // namespace mikudancestudio::render
