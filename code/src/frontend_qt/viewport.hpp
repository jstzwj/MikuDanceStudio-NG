#pragma once
#include "mikudancestudio/editor_session.hpp"
#include "mikudancestudio/rhi_scene_preview.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"
#include "mikudancestudio/viewport_display_background.hpp"
#include "mikudancestudio/scene_editor_overlay.hpp"
#include "mikudancestudio/scene_effects.hpp"
#include "relative_pointer.hpp"
#include "background_video.hpp"
#include "viewport_touch.hpp"
#include <QElapsedTimer>
#include <QWindow>
#include <QImage>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <optional>
#include <thread>
#include <QTimer>
namespace mikudancestudio::qt {
render::SceneRenderSources EditorRenderSources(const editor::EditorAssets&);
std::shared_ptr<const rhi::WindowSurfaceSource> QtSurface(QWindow&, std::string&);
#ifdef __ANDROID__
void ResizeAndroidSurface(QWindow&, QSize);
#endif
unsigned SceneAntialiasSamples(const rhi::Device&);
struct FrameCpuTimings {
    std::thread::id renderThread, rhiThread;
    double view = 0, assets = 0, scene = 0, overlay = 0, build = 0;
    rhi::PreviewDrawTimings draw;
    bool reusedSchedule = false;
};
class Viewport final : public QWindow {
public:
    explicit Viewport(editor::EditorSession&, const std::filesystem::path& assets);
    ~Viewport() override;
    bool Render(std::string&, bool hiddenAcceptance = false);
    // Interactive Ray frames may complete after the call. Render and PrepareFrame
    // remain synchronization points for callers inspecting the finished frame.
    bool QueueFrame(std::string&, bool hiddenAcceptance = false);
    bool FlushFrames(std::string&);
    unsigned FramesInFlight() const;
    // Physical-pixel CPU preparation, also usable before a native surface
    // exists. This never creates a device, submits work or advances history.
    bool PrepareFrame(unsigned width, unsigned height, std::string&);
    const rhi::RenderFrame& PreparedFrame() const { return cachedFrame_; }
    void SetFrameProfiling(bool enabled) { profileFrame_ = enabled; }
    const FrameCpuTimings& CpuTimings() const { return cpuTimings_; }
    void SetOptions(const rhi::BackendOptions&);
    const rhi::BackendOptions& Options() const { return options_; }
    // W-28/W-340: Velvet-only display backdrop (default absent/disabled). This
    // is display state only: it is never stored in the session, the scene
    // document, SceneDisplayOptions, export snapshots, RT, the classic shell or
    // the global defaults. Only RayDefault and Legacy frame builds receive it;
    // RenderImage()/exports never do. Setting it invalidates the cached frame.
    // A background with enabled=false is normalized to std::nullopt.
    void SetStageDisplayOnlyBackground(std::optional<ViewportDisplayBackground> background);
    std::optional<ViewportDisplayBackground> StageDisplayOnlyBackground() const {
        return stageDisplayBackground_;
    }
    bool Reset(std::string&);
    bool ReloadTextures(std::string&);
    std::string VideoFailure() const;
    void RetryVideo();
    VideoPreviewStats VideoStats() const { return video_.Stats(); }
    bool OutputLimits(QSize&, std::string&) const;
    unsigned AntialiasSamples() const;
    // True when the last prepared frame came from the Ray default pipeline.
    // That pipeline resolves antialiasing inside its own passes and therefore
    // allocates no MSAA resolve attachments.
    bool RayPathActive() const { return activePath_ == SceneRenderPath::RayDefault; }
    SceneRenderPath ActivePath() const { return activePath_; }
    // What the renderer actually ran versus what was asked for. The two differ
    // when Ray-MMD falls back for scene features it cannot express (wireframe,
    // MME effects, tint morphs...). UI readouts must follow this state instead
    // of re-deriving the path from the session request.
    struct PathState {
        SceneRenderPath requested = SceneRenderPath::RayDefault;
        SceneRenderPath active = SceneRenderPath::RayDefault;
        bool prepared = false;
        std::string fallbackReason;
    };
    const PathState& CurrentPathState() const { return pathState_; }
    // Last device selected by the presentation pipeline. The Ray/RT engine
    // names depend on these capabilities, so Android qualification reports them.
    int BackendType() const { return backendType_.load(std::memory_order_relaxed); }
    bool RayQuerySupported() const { return rayQuery_.load(std::memory_order_relaxed); }
    std::function<void(QPoint, Qt::MouseButtons, Qt::KeyboardModifiers)> drag;
    std::function<void(int)> zoom;
    // Left click on the render surface; returns true when a model was picked.
    std::function<bool(QPointF)> modelClick;
    // Raised once per accepted joint drag. Tutorial gating uses it instead of
    // guessing from the undo stack.
    std::function<void()> boneDragStarted;
    std::function<bool()> presentationBlocked;
    std::function<void(bool, const std::string&)> changed;
    std::function<render::PhysicsEditView()> physicsEdit;
    std::function<bool(unsigned, int, bool)> physicsDrag;
    std::uint64_t Submissions() const;
    unsigned ReferenceSamples() const { return referenceSamples_; }
    unsigned PresentedReferenceSamples() const { return presentedReferenceSamples_; }
    const std::string& ReferenceEngine() const { return presentedReferenceEngine_; }
    bool ReferenceResident() const { return presentedReferenceResident_; }
    // Current Vulkan presentation-device counters sampled after viewport draws;
    // these exclude an independent legacy worker's staging reads.
    std::uint64_t PreviewDeviceReadbacks() const;
    std::uint64_t PreviewDevicePresentations() const;
    std::uint64_t FrameBuilds() const { return frameBuilds_; }
    // Last one-second render-frame sample (0 until a frame has been presented).
    unsigned FramesPerSecond() const { return framesPerSecond_; }
    rhi::PreviewState PresentationState() const;
    const std::string& EffectReport() const {
        return deviceError_.empty() ? effects_.Report() : deviceError_;
    }
    std::shared_ptr<const mme::EffectDefinition> EffectDefinition(editor::EffectAddress a) {
        return effects_.Inspect(a, session_.Effects(), session_.EffectRevision());
    }
    const std::string& PresentationReason() const;
    std::uint64_t SurfaceRebuilds() const;
    bool BeginHeaderDrag(unsigned operation, QPoint position, QPoint restore,
                         QWindow* inputSurface = nullptr);
    bool HeaderDragging() const { return headerDragOperation_ != 0; }
    // True while a viewport drag or a recent wheel event is manipulating the
    // camera.  Used to skip path-tracer refinement until the view settles.
    bool CameraInteracting() const;
    void MarkCameraInteraction();
    void CancelInput();
#ifdef __ANDROID__
    QAccessibleInterface* accessibleRoot() const override;
#endif

protected:
    bool event(QEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;

private:
    editor::EditorSession& session_;
    rhi::BackendOptions options_;
    struct Pipeline;
    std::unique_ptr<Pipeline> pipeline_;
    void RecordDevice(rhi::ScenePreviewController&);
    std::atomic<int> backendType_{0};
    std::atomic<bool> rayQuery_{false};
    QTimer completionPoll_;
    bool RetireFrames(unsigned keep, bool wait, std::string&);
    bool RenderImpl(std::string&, bool hiddenAcceptance, bool allowQueue);
    bool PrepareScene(unsigned width, unsigned height, std::string&, std::future<bool>* submitted,
                      bool allowQueue = false, bool queueReference = false);
    void ResetReference();
    render::SceneFrameProducer producer_;
    struct AssetLoad {
        render::SceneFrameProducer producer;
        editor::EditorAssets assets;
        std::string error;
    };
    std::future<std::unique_ptr<AssetLoad>> assetJob_;
    render::SceneEffects effects_;
    VideoPreview video_;
    std::uint64_t videoIdentity_ = 0;
    bool videoErrorPresented_ = false;
    std::shared_ptr<const rhi::RgbaImage> cachedVideo_;
    std::uint64_t cachedEffects_ = 0;
    std::string deviceError_;
    std::uint64_t failedRevision_ = 0, failedEffects_ = 0, failedUpdates_ = 0;
    unsigned failedWidth_ = 0, failedHeight_ = 0;
    void PresentError(unsigned width, unsigned height);
    render::SceneEditorOverlay overlay_;
    rhi::FileAssetSource builtins_;
    editor::EditorAssets loaded_;
    rhi::RenderFrame cachedFrame_;
    std::uint64_t cachedRevision_ = 0, cachedUpdates_ = 0, frameBuilds_ = 0;
    std::optional<ViewportDisplayBackground> stageDisplayBackground_;
    std::optional<ViewportDisplayBackground> cachedDisplayBackground_;
    unsigned cachedWidth_ = 0, cachedHeight_ = 0, cachedSamples_ = 0;
    mutable unsigned supportedSamples_ = 0;
    std::uint8_t cachedModel_ = 255;
    int cachedBone_ = -1;
    std::vector<std::uint32_t> cachedSelectedBones_;
    int cachedEditMode_ = -1;
    unsigned cachedCoordinateSystem_ = 0;
    int toolOperation_ = 0, cachedToolOperation_ = -1;
    bool cachedPlaying_ = false;
    std::uint64_t cachedAppearanceRevision_ = 0;
    int ActiveBone() const;
    int ToolAt(QPointF);
    bool frameCached_ = false;
    SceneRenderPath activePath_ = SceneRenderPath::Legacy;
    PathState pathState_;
    void RecordPathState(SceneRenderPath requested, SceneRenderPath active, std::string fallback);
    struct ReferenceResult {
        rhi::RenderFrame frame;
        std::string error;
        unsigned samples = 0;
        bool rebuiltScene = false;
    };
    unsigned referenceSamples_ = 0;
    unsigned presentedReferenceSamples_ = 0;
    std::string presentedReferenceEngine_;
    bool presentedReferenceResident_ = false;
    bool analyticSky_ = false; // referenceFrame_ contains an environment image, not a trace sample.
    bool referenceAllowsResident_ = false;
    std::string referenceRayConfig_;
    rhi::RenderFrame referenceFrame_; // Completed film before viewport composition.
    bool sharedReferenceEnabled_ = true;
    std::future<ReferenceResult> referenceJob_;
    QTimer referencePoll_;
    std::shared_ptr<std::atomic_bool> referenceCancel_;
    std::filesystem::path referenceProject_;
    QSize referenceExtent_;
    QSize referenceTraceExtent_;
    std::uint64_t referenceRevision_ = 0, referenceAppearance_ = 0;
    SceneRenderPath referencePath_ = SceneRenderPath::RayTracing;
    bool referencePlaying_ = false;
    std::shared_ptr<rt::ReferencePreview> referencePreview_;
    std::shared_ptr<const render::SceneRenderList> previewPose_;
    std::shared_ptr<const render::SceneRenderList> previewScenePose_;
    std::uint64_t previewPoseUpdates_ = 0;
    bool PrepareReference(const render::SceneRenderSettings&, std::string&, bool queueReference);
    bool profileFrame_ = false;
    void SampleFrameRate();
    QElapsedTimer fpsClock_;
    unsigned fpsFrames_ = 0;
    unsigned framesPerSecond_ = 0;
    unsigned cachedFramesPerSecond_ = 0;
    bool informationWasOn_ = false;
    FrameCpuTimings cpuTimings_;
    bool loadedAssets_ = false, pressed_ = false;
    std::chrono::steady_clock::time_point cameraInteractionUntil_{};
#ifdef __ANDROID__
    QSize androidSurfaceSize_;
#endif
    int boneDragMode_ = 0;
    unsigned physicsDragMode_ = 0;
    unsigned sceneDragMode_ = 0;
    unsigned headerDragOperation_ = 0;
    std::uint8_t dragModel_ = 255;
    std::shared_ptr<const runtime::ModelResource> dragResource_;
    editor::BoneDragInput boneDrag_;
    void FinishToolDrag(bool restorePosition = false);
    bool BeginCenteredCursor(int operation, QWindow* inputSurface = nullptr);
    void ToolMotion(QPoint physical, Qt::KeyboardModifiers);
    QPoint toolPrevious_;
    QPointF relativePosition_;
    std::unique_ptr<RelativePointer> relativePointer_;
    bool centeredCursor_ = false, cursorWarped_ = false;
    QPoint restoreCursor_;
    QCursor savedCursor_;
    QPoint DevicePoint(QPointF) const;
    void FinishBoxSelection();
    bool box_ = false, boxAdditive_ = false;
    QPointF pressPosition_;
    std::uint8_t boxModel_ = 255;
    QPointF anchor_;
    std::vector<cpu_bone::ScreenPoint> bonePoints_;
    QPointF previous_;
    ViewportTouchNavigation touchNavigation_;
};
// Export uses its own scene/renderer. It never reads the editor swapchain.
bool RenderImage(const runtime::SceneRuntime&, const editor::EditorAssets&,
                 const std::filesystem::path& builtins, const rhi::BackendOptions&, unsigned width,
                 unsigned height, QImage&, std::string&, const SceneDisplayOptions& = {},
                 const editor::EffectDocument& = {}, const std::filesystem::path& project = {},
                 std::optional<std::uint8_t> editorModel = {});
}
