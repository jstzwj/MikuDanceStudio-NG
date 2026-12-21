#pragma once
#include "model_toon_edit.hpp"
#include "scene_runtime.hpp"
#include "rhi_frame_passes.hpp"
#include "scene_render_list.hpp"
#include "render_self_shadow.hpp"
#include "bone_selection.hpp"
#include "scene_display_options.hpp"
#include "viewport_display_background.hpp"
#include <filesystem>
#include <functional>
#include <atomic>

namespace mikudancestudio::rt {
struct RtScene;
struct ReferencePreview;
}

namespace mikudancestudio::ray {
struct RayConfig;
}
namespace mikudancestudio::render {

// The reference renderer consumes a posed snapshot and the actual viewport camera.
bool BuildReferenceScene(const SceneRenderList&, const ray::RayConfig&, rt::RtScene&, std::string&);
bool ReadReferenceSettings(const std::filesystem::path& sidecar, bool useStillCamera, rt::RtScene&,
                           std::string&, unsigned* exportSamples = nullptr,
                           bool* suppressPreviewFireflies = nullptr);
enum class ReferenceQuality {
    Preview,
    Export
};
// Also check on cache hits: an explicit or newly created local ray config must
// not be masked by an already completed sky preview.
bool CanUseDefaultReferenceSky(const SceneDisplayOptions&, const std::filesystem::path& project);
// Interactive, opaque GPU-RT preview only. The host must exclude capture,
// project assets and backplates; false leaves the output untouched. The copy
// always fits the viewport; the optional document trace extent sets its aspect.
bool TryBuildEmptyReferencePreview(const SceneRenderList&, const SceneDisplayOptions&,
                                   const std::filesystem::path& project, rhi::RenderFrame& out,
                                   unsigned previewWidth = 0, unsigned previewHeight = 0);
bool TraceSceneFrame(const SceneRenderList&, const SceneDisplayOptions&,
                     const std::filesystem::path& project, ReferenceQuality, rhi::RenderFrame&,
                     std::string&, bool transparent = false,
                     const std::atomic_bool* cancelled = nullptr);
bool TraceSceneFrame(const SceneRenderList&, const SceneDisplayOptions&,
                     const std::filesystem::path& project, ReferenceQuality, rhi::RenderFrame&,
                     std::string&, const rhi::BackendOptions&, bool transparent = false,
                     const std::atomic_bool* cancelled = nullptr,
                     rt::ReferencePreview* preview = nullptr, bool restart = true,
                     bool cameraOnly = false,
                     // Synchronous dispatch to the host's device owner, when present.
                     const std::function<bool(std::function<bool()>)>& submitGpu = {},
                     // Interactive preview trace size, normally the document's
                     // renderWidth/renderHeight. Zero keeps the bounded fallback.
                     unsigned previewWidth = 0, unsigned previewHeight = 0);

struct SceneRenderSources {
    std::map<std::uint8_t, std::filesystem::path> models, accessories;
    std::map<std::uint8_t, std::shared_ptr<const ModelToonEdit>> modelToons;
    std::filesystem::path sharedToons;
    std::shared_ptr<const rhi::RgbaImage> picture;
};
struct SceneRenderSettings {
    unsigned width = 640, height = 480;
    SelfShadowSettings shadow;
    bool postProcessCopy = true;
    // Absent: timeline/export convention. Present: native editor mode; 255
    // selects the camera panel, other values select the model reference pivot.
    std::optional<std::uint8_t> editorModel;
    SceneDisplayOptions display;
    // Host-selected frame at this scene time; top-left, opaque SDR RGBA8.
    // No decoder, wall clock or native device leaks into scene production.
    std::shared_ptr<const rhi::RgbaImage> video;
    // Optional camera override for standalone model scenes without a PMM
    // session (for example a VMD camera track applied by a host).
    std::optional<format::PmmEvaluatedCamera> camera;
    // Optional externally produced shadow target (ShadowGraph). When set, the
    // full scene skips its own self-shadow cast and samples target 3 instead.
    std::uint64_t externalShadowTarget = 0;
    std::uint32_t externalShadowWidth = 0, externalShadowHeight = 0;
    // Emit a depth-only shadow map (DepthStencil + Sampled) instead of the
    // legacy R32Float color shadow map.
    bool depthOnlySelfShadow = false;
    // Editor information overlay: frames presented by the host in the last
    // second. Zero hides it. The value never affects scene evaluation.
    unsigned framesPerSecond = 0;
};
bool SceneViewInputs(const runtime::SceneRuntime&, const SceneRenderSettings&, ModelFrameInputs&,
                     std::string&);
// Uses the same camera inputs as scene rendering, in PMM bone-table order.
// No GPU readback or additional scene evaluation is involved.
bool SceneBoneScreenPoints(const runtime::SceneRuntime&, std::uint8_t slot, unsigned width,
                           unsigned height, std::vector<cpu_bone::ScreenPoint>&, std::string&,
                           std::optional<std::uint8_t> editorModel = std::nullopt);
// Consumes an already published P2 scene snapshot. Never advances animation or
// physics and never borrows native GPU objects. GPU caches survive resize;
// changed CPU bytes retain resource IDs and receive increasing versions.
class SceneFrameProducer final {
public:
    SceneFrameProducer();
    ~SceneFrameProducer();
    // Immutable resource references survive edits to the live runtime.
    struct Resources {
        std::map<std::uint8_t, std::shared_ptr<const runtime::ModelResource>> models;
        std::vector<std::pair<std::uint8_t, std::shared_ptr<const runtime::AccessoryResource>>>
            accessories;
        explicit Resources(const runtime::SceneRuntime&);
    };
    bool Load(const Resources&, const SceneRenderSources&, const rhi::AssetSource&, std::string&);
    void Swap(SceneFrameProducer&);
    bool Load(const runtime::SceneRuntime&, const SceneRenderSources&, const rhi::AssetSource&,
              std::string& reason);
    // Re-read material/toon files while retaining live geometry, GPU identities
    // and successful screen/material history. Missing files become unbound, as
    // in DX9; a structural/preparation failure preserves the current set.
    bool ReloadTextures(const runtime::SceneRuntime&, const SceneRenderSources&,
                        const rhi::AssetSource&, std::string& reason);
    // Extract a renderer-agnostic SceneRenderList (posed meshes, materials,
    // textures, camera, primary light, and optional ground grid) without
    // building legacy fixed-function passes, shadow maps, or CPU outline edges.
    bool ExtractScene(const runtime::SceneRuntime&, const SceneRenderSettings&,
                      SceneRenderList& outList, std::string& reason, bool includeGroundGrid = true);
    // Build the legacy MMD v9.32 fixed-function toon RenderFrame.
    bool BuildLegacy(const runtime::SceneRuntime& scene, const SceneRenderSettings& settings,
                     rhi::RenderFrame& frame, std::string& reason,
                     const ViewportDisplayBackground* display = nullptr) {
        return Build(scene, settings, frame, reason, display);
    }
    bool Build(const runtime::SceneRuntime&, const SceneRenderSettings&, rhi::RenderFrame&,
               std::string& reason, const ViewportDisplayBackground* display = nullptr);
    // Shadow-only frame: the self-shadow cast pass and its color/depth targets,
    // suitable for a ShadowGraph producer. Forces self-shadow on for this build.
    bool BuildShadow(const runtime::SceneRuntime&, const SceneRenderSettings&, rhi::RenderFrame&,
                     std::string& reason, bool forceShadow = true, bool depthOnly = false);
    // Advance screen.bmp and stock-effect state only after successful submission.
    // True invalidates a cached frame whose inherited material state changed.
    bool Commit();
    bool HasMaterialHistory() const;
    void ResetHistory();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::uint64_t nextId_ = 0x100000000ull;
};
}
