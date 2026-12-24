#include "viewport.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/cpu_math.hpp"
#include "mikudancestudio/background_placement.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/rhi_vulkan.hpp"
#include "../render/rt/rt_resident_preview.hpp"
#include <QPlatformSurfaceEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QGuiApplication>
#ifdef __ANDROID__
#include <QApplication>
#include <qpa/qplatformwindow.h>
#endif
#include <QCursor>
#include <QCoreApplication>
#include <QTouchEvent>
#include <QLineF>
#include <QThread>
#ifdef _WIN32
#include <qt_windows.h>
#endif
#include <cmath>
#include <chrono>
namespace mikudancestudio::qt {
namespace {
// A persistent FIFO per stage. Asynchronous frames own their snapshots.
// Synchronous commands can borrow from the caller until Call returns.
class CommandThread {
public:
    explicit CommandThread(const char* name) {
        thread_.setObjectName(QString::fromLatin1(name));
        receiver_->moveToThread(&thread_);
        QObject::connect(&thread_, &QThread::finished, receiver_, &QObject::deleteLater);
        thread_.start();
    }
    ~CommandThread() {
        thread_.quit();
        thread_.wait();
    }
    template <class F> auto Post(F command) {
        std::packaged_task<std::invoke_result_t<F>()> task(std::move(command));
        auto result = task.get_future();
        QMetaObject::invokeMethod(
            receiver_, [task = std::move(task)]() mutable { task(); }, Qt::QueuedConnection);
        return result;
    }
    template <class T> static T Wait(std::future<T> result) {
#ifdef _WIN32
        // DXGI can SendMessage to the HWND owner during resize and Present.
        // Service synchronous messages only, never queued input or Qt timers.
        if (QThread::isMainThread()) {
            while (result.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) {
                MSG message;
                PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
            }
        }
#endif
        return result.get();
    }
    template <class F> auto Call(F command) {
        Q_ASSERT(QThread::currentThread() != &thread_);
        return Wait(Post(std::move(command)));
    }

private:
    QThread thread_;
    QObject* receiver_ = new QObject;
};
}

struct Viewport::Pipeline {
    struct Frame {
        render::SceneRenderList pose;
        rhi::RenderFrame overlay, commands;
        SceneDisplayOptions display;
        std::optional<ViewportDisplayBackground> displayBackground;
        std::filesystem::path project;
        std::string error;
        std::future<void> translation, presentation;
        rhi::PreviewState state = rhi::PreviewState::Closed;
        std::uint64_t submissions = 0;
        bool displayed = false;

        bool Build(const ray::HiZDispatch& hiz,
                   std::optional<std::array<std::uint8_t, 16>> sharedDevice) {
            auto config = ray::ResolveRayConfig(display, project);
            if (!display.antialiasing)
                config.aaMode = ray::RayAntiAliasingMode::Off;
            return ray::BuildRaySceneFrame(pose, config, commands, error, nullptr, hiz,
                                           displayBackground ? &*displayBackground : nullptr,
                                           sharedDevice) &&
                   render::SceneEditorOverlay::Compose(commands, std::move(overlay), error);
        }
    };
    std::array<Frame, 2> frames;
    unsigned first = 0, count = 0;
    Frame& Next() {
        Q_ASSERT(count < frames.size());
        return frames[(first + count) % frames.size()];
    }
    void Enqueue() {
        Frame& frame = Next();
        frame.translation = render.Post([this, &frame, adapter = sharedDevice] {
            try {
                const auto hiz = [this](const auto& rows, unsigned triangles, auto& hidden) {
                    return backend.Call([&] {
                        return rt::DispatchHiZ(controller->Options(), rows, triangles, hidden);
                    });
                };
                if (!frame.Build(hiz, adapter)) {
                    if (frame.error.empty())
                        frame.error = "scene_translation_failed";
                    return;
                }
                frame.presentation = backend.Post([this, &frame] {
                    const auto* renderer = controller->GetRenderer();
                    const auto before = renderer ? renderer->Stats().submissions : 0;
                    if (!controller->Draw(frame.commands))
                        frame.error = controller->Reason().empty() ? "scene_draw_failed"
                                                                   : controller->Reason();
                    frame.state = controller->State();
                    if (auto* current = controller->GetRenderer())
                        frame.submissions = current->Stats().submissions;
                    frame.displayed = frame.submissions > before;
                });
            } catch (const std::exception& e) {
                frame.error = e.what();
            }
        });
        ++count;
    }
    bool Retire(bool wait) {
        Frame& frame = frames[first];
        auto finish = [&](std::future<void>& job) {
            if (!job.valid())
                return true;
            if (!wait && job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return false;
            try {
                CommandThread::Wait(std::move(job));
            } catch (const std::exception& e) {
                frame.error = e.what();
            }
            return true;
        };
        if (!finish(frame.translation) || !finish(frame.presentation))
            return false;
        if (frame.state != rhi::PreviewState::Closed) {
            state = frame.state;
            submissions = frame.submissions;
        }
        reason = std::move(frame.error);
        first = (first + 1) % frames.size();
        --count;
        return true;
    }
    CommandThread backend{"MDS RHI"};
    CommandThread render{"MDS Render"};
    CommandThread trace{"MDS Reference"};
    std::unique_ptr<rhi::ScenePreviewController> controller;
    std::unique_ptr<rt::ResidentRayPTPreview> residentPreview;
    bool drewToSurface = false; // Written by Translate, consumed after Complete.
    std::atomic<std::uint64_t> previewReadbacks{0};
    std::atomic<std::uint64_t> previewPresentations{0};
    std::future<bool> opening;
    // Published to the caller at the completion fence, including failed draws.
    rhi::PreviewState state = rhi::PreviewState::Closed;
    std::string reason;
    std::uint64_t submissions = 0;
    unsigned samples = 1;
    bool raySupported = false;
    std::optional<std::array<std::uint8_t, 16>> sharedDevice;
    QSize surfaceExtent;

    Pipeline() {
        backend.Call([this] { controller = std::make_unique<rhi::ScenePreviewController>(); });
    }
    ~Pipeline() {
        while (count)
            Retire(true);
        // Drain render commands before releasing the device they submit to.
        render.Call([] { ray::ResetRayHybridBridge(); });
        trace.Call([] {});
        backend.Call([this] {
            residentPreview.reset();
            controller.reset();
        });
    }
    bool Complete(std::future<bool> result) {
        const bool ok = CommandThread::Wait(std::move(result));
        // No other presentation command can start until the GUI accepts this result.
        state = controller->State();
        reason = controller->Reason();
        submissions =
            controller->GetRenderer() ? controller->GetRenderer()->Stats().submissions : 0;
        return ok;
    }
    template <class F> bool Execute(F command) {
        if (opening.valid())
            Complete(std::move(opening));
        return Complete(backend.Post([&] { return command(*controller); }));
    }
    bool Close() {
        while (count)
            Retire(true);
        samples = 1;
        raySupported = false;
        sharedDevice.reset();
        surfaceExtent = {};
        return Execute([this](auto& c) {
            residentPreview.reset();
            previewReadbacks.store(0, std::memory_order_relaxed);
            previewPresentations.store(0, std::memory_order_relaxed);
            return c.Close();
        });
    }
    bool Resize(unsigned width, unsigned height) {
        const QSize requested{int(width), int(height)};
        if (state == rhi::PreviewState::Ready && surfaceExtent == requested)
            return true;
        const bool ok = Execute([&](auto& c) {
            if (!c.Resize(width, height))
                return false;
            const auto* device = c.GetDevice();
            sharedDevice = device ? device->SharedRgbaDeviceId() : std::nullopt;
            samples = device ? SceneAntialiasSamples(*device) : 1;
            raySupported = device && device->BackendType() != rhi::Backend::Null &&
                           device->FormatFeatures(rhi::TextureFormat::Rgba16Float).render;
            return true;
        });
        surfaceExtent = ok && state == rhi::PreviewState::Ready ? requested : QSize{};
        return ok;
    }
    template <class Build>
    bool Translate(Build build, const rhi::RenderFrame& frame, FrameCpuTimings* timings,
                   std::future<bool>* submitted) {
        // The GUI only lends the scene during translation. On success the
        // command list is frozen through Complete, including all resource versions.
        return render
            .Post([&] {
                if (timings)
                    timings->renderThread = std::this_thread::get_id();
                if (!build())
                    return false;
                if (submitted) {
                    *submitted = backend.Post([this, &frame, timings] {
                        if (timings)
                            timings->rhiThread = std::this_thread::get_id();
                        drewToSurface = false;
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
                        auto* device = controller->GetDevice();
                        if (device && device->BackendType() == rhi::Backend::Vulkan) {
                            const auto before = rhi::QueryVulkanStats(*device).presentations;
                            const bool ok = controller->Draw(frame, nullptr,
                                                             timings ? &timings->draw : nullptr);
                            const auto stats = rhi::QueryVulkanStats(*device);
                            drewToSurface = stats.presentations > before;
                            previewReadbacks.store(stats.readbacks, std::memory_order_relaxed);
                            previewPresentations.store(stats.presentations,
                                                       std::memory_order_relaxed);
                            return ok;
                        }
#endif
                        return controller->Draw(frame, nullptr, timings ? &timings->draw : nullptr);
                    });
                }
                return true;
            })
            .get();
    }
};

rhi::PreviewState Viewport::PresentationState() const {
    return pipeline_->state;
}
const std::string& Viewport::PresentationReason() const {
    return pipeline_->reason;
}

render::SceneRenderSources EditorRenderSources(const editor::EditorAssets& assets) {
    render::SceneRenderSources out;
    out.models = assets.modelPaths;
    for (const auto& [slot, path] : assets.modelTexturePaths)
        out.models[slot] = path;
    out.accessories = assets.accessoryPaths;
    out.modelToons = assets.modelToons;
    out.picture = assets.picture;
    out.sharedToons =
        std::filesystem::u8path(QCoreApplication::applicationDirPath().toUtf8().constData()) /
        "data";
    return out;
}
unsigned SceneAntialiasSamples(const rhi::Device& device) {
    // The Null backend validates render contracts but cannot present pixels;
    // advertising MSAA there leaves the antialias menu command enabled.
    if (device.BackendType() == rhi::Backend::Null)
        return 1;
    const auto mask = device.FormatFeatures(rhi::TextureFormat::Rgba8).sampleCounts &
                      device.FormatFeatures(rhi::TextureFormat::DepthStencil).sampleCounts;
    for (unsigned samples : {8u, 4u, 2u})
        if (mask & samples)
            return samples;
    return 1;
}
std::uint64_t Viewport::SurfaceRebuilds() const {
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
    return pipeline_->backend.Call([this]() -> std::uint64_t {
        if (auto* device = pipeline_->controller->GetDevice();
            device && device->BackendType() == rhi::Backend::Vulkan)
            return rhi::QueryVulkanStats(*device).swapchainRebuilds;
        return 0;
    });
#else
    return 0;
#endif
}
unsigned Viewport::AntialiasSamples() const {
    if (PresentationState() == rhi::PreviewState::Ready)
        return pipeline_->samples;
    if (!supportedSamples_) {
        supportedSamples_ = pipeline_->backend.Call([this] {
            auto options = options_;
            options.surface.reset();
            auto probe = rhi::CreateOffscreenBackendDevice(1, 1, options);
            return probe ? SceneAntialiasSamples(*probe.device) : 1u;
        });
    }
    return supportedSamples_;
}
Viewport::Viewport(editor::EditorSession& session, const std::filesystem::path& assets)
    : session_(session), pipeline_(std::make_unique<Pipeline>()), builtins_(assets) {
    setObjectName("mmd.viewport");
    completionPoll_.setInterval(4);
    connect(&completionPoll_, &QTimer::timeout, this, [this] {
        std::string error;
        if (!RetireFrames(0, false, error) && changed)
            changed(false, error);
    });
    referencePoll_.setInterval(8);
    connect(&referencePoll_, &QTimer::timeout, this, [this] {
        const auto pending = [](const auto& job) {
            return job.valid() &&
                   job.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
        };
        if (pending(pipeline_->opening) || pending(assetJob_) || pending(referenceJob_))
            return;
        referencePoll_.stop();
        if (pipeline_->opening.valid() || assetJob_.valid() ||
            (referenceJob_.valid() &&
             IsRayTracing(ray::ResolveSceneRenderPath(session_.DisplayOptions())))) {
            std::string reason;
            if (!Render(reason) && changed)
                changed(false, reason);
        } else if (referenceJob_.valid()) {
            referenceJob_.get();
        }
    });
#ifdef __ANDROID__
    setSurfaceType(QSurface::VulkanSurface);
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state != Qt::ApplicationActive) {
                    ResetReference();
                    pipeline_->Close();
                    effects_.InvalidateTargets();
                    options_.surface.reset();
                    androidSurfaceSize_ = {};
                    frameCached_ = false;
                    producer_.ResetHistory();
                }
            });
#else
    setSurfaceType(QSurface::RasterSurface);
#endif
    options_.backend = rhi::DefaultBackend();
    options_.vulkanLibrary = qEnvironmentVariable("MDS_TEST_VULKAN_LIBRARY").toStdString();
    if (qEnvironmentVariable("MDS_GPU_DRIVER") == "software")
        options_.driver = rhi::BackendDriver::Software;
}
Viewport::~Viewport() {
    completionPoll_.stop();
    ResetReference();
    changed = {};
    FinishToolDrag();
    FinishBoxSelection();
    pipeline_.reset();
}
void Viewport::ResetReference() {
    referencePoll_.stop();
    if (referenceCancel_)
        referenceCancel_->store(true);
    // Dropping a packaged-task future detaches the GUI immediately. Retire the
    // device after the captured job on the same FIFO that created it.
    referenceJob_ = {};
    if (referencePreview_)
        pipeline_->trace.Post(
            [pipeline = pipeline_.get(), old = std::move(referencePreview_)]() mutable {
                old.reset();
                pipeline->backend.Call([&] {
                    if (pipeline->residentPreview)
                        pipeline->residentPreview->Collect();
                });
            });
    previewPose_.reset();
    previewScenePose_.reset();
    analyticSky_ = false;
    referenceSamples_ = 0;
    presentedReferenceEngine_.clear();
    presentedReferenceSamples_ = 0;
    presentedReferenceResident_ = false;
    if (!referenceFrame_.passes.empty())
        cachedFrame_ = {};
    referenceFrame_ = {};
}
#ifdef __ANDROID__
QAccessibleInterface* Viewport::accessibleRoot() const {
    // Android enumerates the focused native window. The embedded Vulkan child
    // has no QWidget tree of its own; expose its containing editor instead of
    // hiding the menus and mobile panels whenever the viewport receives focus.
    auto* root = parent();
    while (root && root->parent())
        root = root->parent();
    return root ? root->accessibleRoot() : QWindow::accessibleRoot();
}
#endif
void Viewport::SetOptions(const rhi::BackendOptions& options) {
    FinishToolDrag();
    FinishBoxSelection();
    frameCached_ = false;
    ResetReference();
    pipeline_->Close();
    producer_.ResetHistory();
    options_ = options;
    effects_.Reset();
    deviceError_.clear();
    supportedSamples_ = 0;
}
bool Viewport::Reset(std::string& reason) {
    if (!FlushFrames(reason))
        return false;
    deviceError_.clear();
    FinishToolDrag();
    FinishBoxSelection();
    frameCached_ = false;
    ResetReference();
    pipeline_->surfaceExtent = {};
    producer_.ResetHistory();
    if (!pipeline_->Execute([this](auto& c) {
            pipeline_->residentPreview.reset();
            const bool ok = c.ReplaceDevice();
            if (ok)
                RecordDevice(c);
            return ok;
        })) {
        reason = PresentationReason();
        return false;
    }
    effects_.InvalidateTargets();
    return true;
}
bool Viewport::OutputLimits(QSize& output, std::string& reason) const {
    // Reuse the active device where possible. Before first presentation, query
    // a tiny offscreen device without creating a surface or touching the desktop.
    return pipeline_->backend.Call([&] {
        auto* device = pipeline_->controller->GetDevice();
        rhi::OffscreenBackendDevice probe;
        if (!device) {
            auto options = options_;
            options.surface.reset();
            probe = rhi::CreateOffscreenBackendDevice(1, 1, options);
            if (!probe) {
                reason = probe.reason;
                return false;
            }
            device = probe.device.get();
        }
        const auto limits = device->TargetLimits();
        if (!limits.width || !limits.height || limits.width > 0x7fffffffu ||
            limits.height > 0x7fffffffu) {
            reason = "render-target-limits-unavailable";
            return false;
        }
        // The portable offscreen factory and sequence exporter currently bound
        // each dimension to 4096, independently of a larger native GPU limit.
        output = QSize(int(std::min(4096u, limits.width)), int(std::min(4096u, limits.height)));
        reason.clear();
        return true;
    });
}
std::string Viewport::VideoFailure() const {
    const auto request = session_.RequestVideo();
    return request.identity == videoIdentity_ ? video_.Failure() : std::string{};
}
void Viewport::RetryVideo() {
    video_.Clear();
    videoErrorPresented_ = false;
    frameCached_ = false;
}
bool Viewport::ReloadTextures(std::string& reason) {
    assetJob_ = {};
    if (!FlushFrames(reason))
        return false;
    deviceError_.clear();
    RetryVideo();
    if (session_.Document().avi.enabled)
        session_.RefreshVideo();
    const auto& assets = session_.Assets();
    if (loadedAssets_ && assets.models == loaded_.models &&
        assets.accessories == loaded_.accessories && assets.modelPaths == loaded_.modelPaths &&
        assets.modelTexturePaths == loaded_.modelTexturePaths &&
        assets.accessoryPaths == loaded_.accessoryPaths && assets.picture == loaded_.picture &&
        assets.videoPath == loaded_.videoPath) {
        if (!producer_.ReloadTextures(session_.Runtime(), EditorRenderSources(assets), builtins_,
                                      reason))
            return false;
    } else if (!producer_.Load(session_.Runtime(), EditorRenderSources(assets), builtins_, reason))
        return false;
    if (referenceCancel_)
        referenceCancel_->store(true);
    loaded_ = assets;
    loaded_.video = {};
    loadedAssets_ = true;
    frameCached_ = false;
    return true;
}
void Viewport::SetStageDisplayOnlyBackground(std::optional<ViewportDisplayBackground> background) {
    if (background && !background->enabled)
        background.reset();
    if (stageDisplayBackground_ == background)
        return;
    stageDisplayBackground_ = background;
    // The next PrepareScene() must rebuild the frame: the backdrop is part of
    // the built clear/sky values, not an overlay applied at presentation.
    frameCached_ = false;
}
bool Viewport::Render(std::string& reason, bool hiddenAcceptance) {
    return FlushFrames(reason) && RenderImpl(reason, hiddenAcceptance, false);
}
unsigned Viewport::FramesInFlight() const {
    return pipeline_->count;
}
bool Viewport::FlushFrames(std::string& reason) {
    return RetireFrames(0, true, reason);
}
bool Viewport::RetireFrames(unsigned keep, bool wait, std::string& reason) {
    while (pipeline_->count > keep) {
        auto& oldest = pipeline_->frames[pipeline_->first];
        if (!pipeline_->Retire(wait))
            break;
        if (!pipeline_->reason.empty()) {
            reason = pipeline_->reason;
            const auto width = oldest.pose.camera.width, height = oldest.pose.camera.height;
            while (pipeline_->count)
                pipeline_->Retire(true);
            frameCached_ = false;
            completionPoll_.stop();
            PresentError(width, height);
            return false;
        }
        if (oldest.displayed) {
            SampleFrameRate();
            if (!pipeline_->count)
                cachedFrame_ = std::move(oldest.commands);
        } else {
            frameCached_ = false;
        }
        oldest = {};
    }
    if (!pipeline_->count)
        completionPoll_.stop();
    return true;
}
bool Viewport::QueueFrame(std::string& reason, bool hiddenAcceptance) {
    return RenderImpl(reason, hiddenAcceptance, !profileFrame_);
}
void Viewport::RecordDevice(rhi::ScenePreviewController& controller) {
    pipeline_->previewReadbacks.store(0, std::memory_order_relaxed);
    pipeline_->previewPresentations.store(0, std::memory_order_relaxed);
    if (auto* device = controller.GetDevice()) {
        pipeline_->sharedDevice = device->SharedRgbaDeviceId();
        backendType_.store(int(device->BackendType()), std::memory_order_relaxed);
        rayQuery_.store(device->Features().rayQuery, std::memory_order_relaxed);
    }
}
void Viewport::RecordPathState(SceneRenderPath requested, SceneRenderPath active,
                               std::string fallback) {
    pathState_.requested = requested;
    pathState_.active = active;
    pathState_.prepared = true;
    pathState_.fallbackReason = std::move(fallback);
    activePath_ = active;
}
bool Viewport::RenderImpl(std::string& reason, bool hiddenAcceptance, bool allowQueue) {
    if (presentationBlocked && presentationBlocked()) {
        reason.clear();
        return true;
    }
#ifdef __ANDROID__
    // RHI owns the Vulkan instance; bootstrap Qt's visible native child, then
    // let QtSurface asynchronously acquire the valid matching SurfaceView.
    const bool ready = isVisible() && QGuiApplication::applicationState() == Qt::ApplicationActive;
    if (QApplication::activeModalWidget() || QApplication::activePopupWidget()) {
        reason.clear();
        return true;
    }
#else
    const bool ready = isExposed();
#endif
    if ((!ready && !hiddenAcceptance) || width() < 1 || height() < 1)
        return true;
    auto pixels =
        QSize(qRound(width() * devicePixelRatio()), qRound(height() * devicePixelRatio()));
#ifdef __ANDROID__
    // QWindow's logical geometry is rounded from the native child rectangle.
    // Multiplying back can add a pixel at fractional DPR, leaving swapchain
    // resize permanently pending. The platform rectangle is authoritative.
    if (handle())
        pixels = handle()->geometry().size();
#endif
    const auto w = unsigned(std::max(1, pixels.width()));
    const auto h = unsigned(std::max(1, pixels.height()));
    const auto& display = session_.DisplayOptions();
    const bool queueReference = allowQueue || (!hiddenAcceptance && ready);
    // The render worker owns monitor history. Queue the next immutable pose
    // while the preceding film is being presented.
    allowQueue = allowQueue &&
                 ray::ResolveSceneRenderPath(display) == SceneRenderPath::RayDefault &&
                 !display.physicsBodies && !display.wireframe && !display.transparentModels &&
                 session_.Effects().assignments.empty() && !session_.Assets().picture &&
                 session_.Assets().videoPath.empty();
    const bool sameSurface = cachedWidth_ == w && cachedHeight_ == h;
    if (!RetireFrames(allowQueue && sameSurface ? 1u : 0u, true, reason))
        return false;
#ifdef __ANDROID__
    if (options_.surface && options_.surface->health() == rhi::SurfaceHealth::Removed) {
        ResetReference();
        if (!pipeline_->Close()) {
            reason = PresentationReason();
            return false;
        }
        options_.surface.reset();
        androidSurfaceSize_ = {};
        frameCached_ = false;
        effects_.InvalidateTargets();
        producer_.ResetHistory();
    }
#endif
    if (pipeline_->opening.valid()) {
        if (queueReference &&
            pipeline_->opening.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            reason.clear();
            return true;
        }
        referencePoll_.stop();
        if (!pipeline_->Complete(std::move(pipeline_->opening))) {
            reason = PresentationReason();
            return false;
        }
    }
    if (PresentationState() == rhi::PreviewState::Closed) {
        auto surface = QtSurface(*this, reason);
#ifdef __ANDROID__
        if (!surface && reason == "android-surface-pending") {
            reason.clear();
            return true; // Android creates the SurfaceView asynchronously.
        }
#endif
        if (!surface)
            return false;
        rhi::SwapchainDesc desc;
        desc.window = surface->window;
        desc.width = w;
        desc.height = h;
        desc.depth = rhi::SurfaceDepth::Depth24Stencil8;
        options_.surface = std::move(surface);
        if (queueReference && IsRayTracing(ray::ResolveSceneRenderPath(display))) {
            pipeline_->opening = pipeline_->backend.Post(
                [this, controller = pipeline_->controller.get(), desc, options = options_] {
                    const bool ok = controller->Open(desc, options);
                    if (ok)
                        RecordDevice(*controller);
                    return ok;
                });
            referencePoll_.start();
            reason.clear();
            return true;
        }
        if (!pipeline_->Execute([&](auto& c) {
                const bool ok = c.Open(desc, options_);
                if (ok)
                    RecordDevice(c);
                return ok;
            })) {
            reason = PresentationReason();
            return false;
        }
    }
#ifdef __ANDROID__
    if (androidSurfaceSize_ != pixels) {
        ResizeAndroidSurface(*this, pixels);
        androidSurfaceSize_ = pixels;
    }
#endif
    if (!pipeline_->count && !pipeline_->Resize(w, h)) {
#ifdef __ANDROID__
        if (options_.surface->health() == rhi::SurfaceHealth::Removed) {
            reason.clear();
            return true;
        }
#endif
        reason = PresentationReason();
        return false;
    }
    // Android delivers Qt geometry and native Surface dimensions separately.
    // RetryLater retains the old swapchain; do not submit a new-sized frame to
    // it (or let recovery rebuild the old extent while drawing the new frame).
    if (PresentationState() == rhi::PreviewState::Suspended) {
        reason.clear();
        return true;
    }
    QElapsedTimer buildTimer;
    if (profileFrame_)
        buildTimer.start();
    const auto submissions = Submissions();
    std::future<bool> submitted;
    if (!PrepareScene(w, h, reason, &submitted, allowQueue, queueReference)) {
        if (reason == "background-video-pending" || reason == "reference-render-pending") {
            reason.clear();
            return true; // Never submit a previous seek's frame as the new time.
        }
        // Present an unmistakable error surface, never the previous successful
        // scene. No scene history or staged effect state is committed here.
        std::string pendingError;
        FlushFrames(pendingError);
        effects_.Abandon();
        frameCached_ = false;
        if (VideoFailure().empty() || !videoErrorPresented_)
            PresentError(w, h);
        videoErrorPresented_ = !VideoFailure().empty();
        return false;
    }
    videoErrorPresented_ = false;
    if (!submitted.valid()) {
        completionPoll_.start();
        reason.clear();
        return true;
    }
    if (profileFrame_)
        cpuTimings_.build = buildTimer.nsecsElapsed() / 1e6;
    if (!pipeline_->Complete(std::move(submitted))) {
        effects_.Abandon();
        frameCached_ = false;
#ifdef __ANDROID__
        if (options_.surface->health() == rhi::SurfaceHealth::Removed) {
            reason.clear();
            return true;
        }
#endif
        reason = PresentationReason();
        deviceError_ = reason;
        failedRevision_ = session_.Revision();
        failedEffects_ = session_.EffectRevision();
        failedUpdates_ = session_.Runtime().Counters().frames;
        failedWidth_ = w;
        failedHeight_ = h;
        PresentError(w, h);
        return false;
    }
    if (pipeline_->drewToSurface && !referenceFrame_.passes.empty()) {
        const auto& film = referenceFrame_.passes.front();
        presentedReferenceSamples_ = referenceSamples_;
        presentedReferenceEngine_ = film.name;
        presentedReferenceResident_ = film.copy && bool(film.copy->resident);
    }
    if (Submissions() > submissions) {
        SampleFrameRate();
        if (!effects_.Commit(reason)) {
            frameCached_ = false;
            effects_.Abandon();
            PresentError(w, h);
            return false;
        }
        const bool material = producer_.Commit(), overlay = overlay_.Commit();
        if (material || overlay || !session_.Effects().assignments.empty())
            frameCached_ = false;
    }
    reason.clear();
    return true;
}
void Viewport::PresentError(unsigned w, unsigned h) {
    presentedReferenceEngine_.clear();
    presentedReferenceSamples_ = 0;
    presentedReferenceResident_ = false;
    if (PresentationState() == rhi::PreviewState::Failed) {
        ResetReference();
        if (!pipeline_->Execute([this](auto& c) {
                pipeline_->residentPreview.reset();
                const bool ok = c.ReplaceDevice();
                if (ok)
                    RecordDevice(c);
                return ok;
            }))
            return;
    }
    // The clear-only frame drops scene resources. Start a new scene lifetime,
    // so recovery can upload the same immutable CPU versions again rather than
    // attempting to revive versions retired by this diagnostic frame.
    if (!pipeline_->Execute([](auto& c) { return c.Unload(); }))
        return;
    effects_.InvalidateTargets();
    producer_.ResetHistory();
    rhi::RenderFrame error;
    error.targets.push_back({1,
                             {w, h, rhi::TextureFormat::Rgba8,
                              rhi::TextureAccess::ColorAttachment | rhi::TextureAccess::Sampled |
                                  rhi::TextureAccess::CopySource}});
    rhi::FramePass pass;
    pass.name = "effect_error";
    pass.color = rhi::FrameAttachment{1, rhi::AttachmentLoad::Clear};
    pass.color->clear = {.16f, .025f, .025f, 1};
    error.passes.push_back(std::move(pass));
    error.finalColor = 1;
    pipeline_->Execute([&](auto& c) {
        c.Resume();
        return c.Draw(error);
    });
}
bool Viewport::PrepareFrame(unsigned w, unsigned h, std::string& reason) {
    return FlushFrames(reason) && PrepareScene(w, h, reason, nullptr);
}
bool Viewport::PrepareScene(unsigned w, unsigned h, std::string& reason,
                            std::future<bool>* submitted, bool allowQueue, bool queueReference) {
    if (!deviceError_.empty() && failedRevision_ == session_.Revision() &&
        failedEffects_ == session_.EffectRevision() &&
        failedUpdates_ == session_.Runtime().Counters().frames && failedWidth_ == w &&
        failedHeight_ == h) {
        reason = deviceError_;
        return false;
    }
    deviceError_.clear();
    using Clock = std::chrono::steady_clock;
    const auto now = [&] { return profileFrame_ ? Clock::now() : Clock::time_point{}; };
    auto start = now();
    const auto elapsed = [&] {
        const auto end = now();
        const double ms = std::chrono::duration<double, std::milli>(end - start).count();
        start = end;
        return ms;
    };
    cpuTimings_ = {};
    const auto translate = [&](auto build) {
        return pipeline_->Translate(std::move(build), cachedFrame_,
                                    profileFrame_ ? &cpuTimings_ : nullptr, submitted);
    };
    if (!w || !h || w > 4096 || h > 4096) {
        reason = "scene_render_settings";
        return false;
    }
    if (!session_.PrepareView(reason) || !overlay_.Load(builtins_, reason))
        return false;
    cpuTimings_.view = elapsed();
    const auto& assets = session_.Assets();
    const auto currentAssets = [&](const editor::EditorAssets& loaded) {
        return assets.models == loaded.models && assets.accessories == loaded.accessories &&
               assets.modelPaths == loaded.modelPaths &&
               assets.modelTexturePaths == loaded.modelTexturePaths &&
               assets.accessoryPaths == loaded.accessoryPaths && assets.picture == loaded.picture &&
               assets.videoPath == loaded.videoPath;
    };
    const bool asyncAssets =
        queueReference && IsRayTracing(ray::ResolveSceneRenderPath(session_.DisplayOptions()));
    if (!asyncAssets)
        assetJob_ = {};
    if (assetJob_.valid()) {
        if (assetJob_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            reason = "reference-render-pending";
            return false;
        }
        auto job = assetJob_.get();
        if (currentAssets(job->assets) && assets.modelToons == job->assets.modelToons) {
            if (!job->error.empty()) {
                reason = std::move(job->error);
                return false;
            }
            producer_.Swap(job->producer);
            loaded_ = std::move(job->assets);
            loadedAssets_ = true;
            frameCached_ = false;
        }
        pipeline_->trace.Post([old = std::move(job)]() mutable { old.reset(); });
    }
    if (!loadedAssets_ || !currentAssets(loaded_)) {
        if (asyncAssets) {
            ResetReference();
            auto job = std::make_unique<AssetLoad>();
            job->assets = assets;
            job->assets.video = {};
            producer_.Swap(job->producer);
            loadedAssets_ = false;
            // CPU preparation owns its snapshot and needs no trace device. Don't
            // queue the new project behind a cancelled trace of the old one.
            assetJob_ = pipeline_->render.Post(
                [job = std::move(job),
                 resources = render::SceneFrameProducer::Resources(session_.Runtime()),
                 builtins = builtins_]() mutable {
                    if (!job->producer.Load(resources, EditorRenderSources(job->assets), builtins,
                                            job->error) &&
                        job->error.empty())
                        job->error = "scene_asset_load_failed";
                    return std::move(job);
                });
            referencePoll_.start();
            reason = "reference-render-pending";
            return false;
        }
        if (!producer_.Load(session_.Runtime(), EditorRenderSources(assets), builtins_, reason))
            return false;
        if (referenceCancel_)
            referenceCancel_->store(true);
        loaded_ = assets;
        loaded_.video = {};
        loadedAssets_ = true;
        frameCached_ = false;
    }
    cpuTimings_.assets = elapsed();
    if (assets.modelToons != loaded_.modelToons) {
        if (!producer_.ReloadTextures(session_.Runtime(), EditorRenderSources(assets), builtins_,
                                      reason))
            return false;
        loaded_.modelToons = assets.modelToons;
        frameCached_ = false;
    }
    render::SceneRenderSettings settings;
    settings.width = w;
    settings.height = h;
    settings.editorModel = session_.Selected().model;
    settings.display = session_.DisplayOptions();
    const bool information = session_.Document().view.fpsOverlay != 0;
    if (information && !informationWasOn_) {
        fpsFrames_ = 0;
        framesPerSecond_ = 0;
        fpsClock_.restart();
    }
    const bool informationChanged = informationWasOn_ != information ||
                                    (information && cachedFramesPerSecond_ != framesPerSecond_);
    informationWasOn_ = information;
    settings.framesPerSecond = information ? framesPerSecond_ : 0;
    render::ViewportTools tools;
    tools.coordinateSystem = int(session_.CoordinateSystem());
    tools.operation = toolOperation_;
    tools.dragMode = int(session_.BoneDragMode());
    tools.selectionBox = box_;
    const auto boxStart = DevicePoint(anchor_), boxEnd = DevicePoint(previous_);
    tools.box = {boxStart.x(), boxStart.y(), boxEnd.x(), boxEnd.y()};
    if (IsRayTracing(ray::ResolveSceneRenderPath(settings.display))) {
        if (!PrepareReference(settings, reason, queueReference))
            return false;
        // Keep the progressive film free of UI, including when reusing a finished film.
        const auto& runtime = session_.Runtime();
        const bool playing = session_.Playing();
        return translate([&] {
            cachedFrame_ = referenceFrame_;
            return overlay_.Append(runtime, settings, {}, playing, cachedFrame_, reason, &tools,
                                   render::SceneEditorOverlay::Content::ViewportHud);
        });
    }
    if (referencePreview_ || analyticSky_) {
        frameCached_ = false;
        ResetReference();
    }
    const auto request = session_.RequestVideo();
    if (videoIdentity_ != request.identity) {
        video_.Clear();
        videoIdentity_ = request.identity;
    }
    if (!request.path.empty()) {
        auto frame = assets.video.frozen;
        std::int64_t time;
        if (!media::VideoTime(request.seconds, time)) {
            reason = "background-video-time-or-path-invalid";
            return false;
        }
        if (assets.video.nativeThirtyHz != request.nativeThirtyHz || !frame.Covers(time)) {
            const auto ready = video_.Request(request.path, request.seconds, frame, reason,
                                              request.nativeThirtyHz, !session_.Playing());
            if (ready == VideoReady::Failed)
                return false;
            if (ready == VideoReady::Pending) {
                reason = "background-video-pending";
                return false;
            }
            if (!session_.PublishVideo(request, frame, reason))
                return false;
        }
        settings.video = frame.image;
    } else {
        video_.Clear();
    }
    if (cachedVideo_ != settings.video)
        frameCached_ = false;
    cachedVideo_ = settings.video;
    // PrepareFrame callers can replay a Hybrid RT frame on a different adapter.
    if (!submitted && !cachedFrame_.passes.empty()) {
        const auto& copy = cachedFrame_.passes.front().copy;
        if (copy && copy->shared)
            frameCached_ = false;
    }
    const auto samples = settings.display.antialiasing ? pipeline_->samples : 1;
    const auto revision = session_.Revision(), updates = session_.Runtime().Counters().frames;
    const bool history = session_.Document().view.captureMode != 0;
    const auto physics = physicsEdit ? physicsEdit() : render::PhysicsEditView{};
    // MDS_RENDER_PATH is resolved per frame, so a change to it must invalidate
    // a cached frame even though the session itself did not change.
    const auto requestedNow = ray::ResolveSceneRenderPath(settings.display);
    if (pipeline_->count || !frameCached_ || history || physics.edit ||
        cachedEffects_ != session_.EffectRevision() || cachedRevision_ != revision ||
        cachedUpdates_ != updates || cachedWidth_ != w || cachedHeight_ != h ||
        cachedSamples_ != samples || cachedModel_ != session_.Selected().model ||
        cachedBone_ != ActiveBone() || cachedPlaying_ != session_.Playing() ||
        cachedSelectedBones_ != session_.Selected().bones || informationChanged ||
        cachedEditMode_ != session_.Document().timeline.editMode ||
        cachedCoordinateSystem_ != session_.CoordinateSystem() ||
        cachedToolOperation_ != toolOperation_ || pathState_.requested != requestedNow ||
        cachedAppearanceRevision_ != session_.AppearanceRevision() ||
        cachedDisplayBackground_ != stageDisplayBackground_) {
        frameCached_ = false;
        const auto& runtime = session_.Runtime();
        const auto& effects = session_.Effects();
        const auto effectRevision = session_.EffectRevision();
        const auto& bones = session_.Selected().bones;
        const auto playing = session_.Playing();
        const auto project = session_.Path();
        const auto sources = EditorRenderSources(assets);
        tools.physicsEdit = physics;
        // A single scene request. The UI keeps the borrowed pose stable until
        // translation finishes. Only the assembled RenderFrame crosses into RHI.
        const ray::RayDefaultPathInputs rayInputs{
            !effects.assignments.empty(),       settings.display.wireframe,
            settings.display.transparentModels, settings.video != nullptr,
            assets.picture != nullptr,          pipeline_->raySupported};
        const bool rayRequested =
            ray::ResolveSceneRenderPath(settings.display) == SceneRenderPath::RayDefault;
        bool rayBuilt = false;
        if (allowQueue && !physics.edit && rayRequested &&
            ray::RayDefaultUnavailableReason({}, rayInputs).empty()) {
            auto& frame = pipeline_->Next();
            frame = {};
            if (!producer_.ExtractScene(runtime, settings, frame.pose, reason))
                return false;
            if (ray::SupportsRayDefault(frame.pose)) {
                frame.display = settings.display;
                frame.displayBackground = stageDisplayBackground_;
                frame.project = project;
                if (project.empty() && !assets.modelPaths.empty())
                    frame.project = assets.modelPaths.begin()->second;
                if (!overlay_.Append(runtime, settings, bones, playing, frame.overlay, reason,
                                     &tools, render::SceneEditorOverlay::Content::Detached))
                    return false;
                pipeline_->Enqueue();
                rayBuilt = true;
            }
        }
        const bool built =
            rayBuilt ||
            (FlushFrames(reason) && translate([&] {
                 const bool useRayDefault =
                     rayRequested && ray::RayDefaultUnavailableReason({}, rayInputs).empty();
                 if (useRayDefault) {
                     render::SceneRenderList sceneList;
                     if (!producer_.ExtractScene(runtime, settings, sceneList, reason))
                         return false;
                     // Fall back for MMD material state the Ray path does not express.
                     if (ray::RayDefaultUnavailableReason(sceneList, rayInputs).empty()) {
                         // Prefer the project itself so `<scene>.ray.txt` is found for
                         // accessory-only scenes that carry no model path.
                         std::filesystem::path hintPath = project;
                         if (hintPath.empty() && !assets.modelPaths.empty())
                             hintPath = assets.modelPaths.begin()->second;
                         auto rayCfg = ray::ResolveRayConfig(settings.display, hintPath);
                         if (!settings.display.antialiasing)
                             rayCfg.aaMode = ray::RayAntiAliasingMode::Off;
                         if (!ray::BuildRaySceneFrame(
                                 sceneList, rayCfg, cachedFrame_, reason,
                                 profileFrame_ ? &cpuTimings_.reusedSchedule : nullptr, {},
                                 stageDisplayBackground_ ? &*stageDisplayBackground_ : nullptr,
                                 submitted ? pipeline_->sharedDevice : std::nullopt))
                             return false;
                         rayBuilt = true;
                     }
                 }
                 if (!rayBuilt) {
                     if (!producer_.BuildLegacy(runtime, settings, cachedFrame_, reason,
                                                stageDisplayBackground_ ? &*stageDisplayBackground_
                                                                        : nullptr))
                         return false;
                     rhi::RenderFrame effected;
                     if (!effects_.Build(effects, effectRevision, runtime, sources, settings,
                                         options_, cachedFrame_, effected, reason))
                         return false;
                     cachedFrame_ = std::move(effected);
                 }
                 cpuTimings_.scene = elapsed();
                 if (!overlay_.Append(runtime, settings, bones, playing, cachedFrame_, reason,
                                      &tools))
                     return false;
                 const auto multisampled =
                     rhi::ApplyFrameMultisampling(cachedFrame_, rayBuilt ? 1u : samples);
                 if (!multisampled) {
                     reason = multisampled.reason;
                     return false;
                 }
                 cpuTimings_.overlay = elapsed();
                 return true;
             }));
        if (!built)
            return false;
        ++frameBuilds_;
        cachedRevision_ = revision;
        cachedEffects_ = session_.EffectRevision();
        cachedAppearanceRevision_ = session_.AppearanceRevision();
        cachedUpdates_ = updates;
        cachedSamples_ = samples;
        cachedFramesPerSecond_ = framesPerSecond_;
        const auto requestedPath = ray::ResolveSceneRenderPath(settings.display);
        const auto builtPath = rayBuilt ? SceneRenderPath::RayDefault : SceneRenderPath::Legacy;
        std::string fallback;
        if (builtPath != requestedPath && requestedPath == SceneRenderPath::RayDefault) {
            // The same policy produced the decision above; reuse it for the
            // reason so the UI can say why the selected path is not on screen.
            fallback = ray::RayDefaultUnavailableReason({}, rayInputs);
            if (fallback.empty())
                fallback = "scene-materials-unsupported";
        }
        RecordPathState(requestedPath, builtPath, std::move(fallback));
        cachedWidth_ = w;
        cachedHeight_ = h;
        cachedModel_ = session_.Selected().model;
        cachedBone_ = ActiveBone();
        cachedSelectedBones_ = session_.Selected().bones;
        cachedEditMode_ = session_.Document().timeline.editMode;
        cachedCoordinateSystem_ = session_.CoordinateSystem();
        cachedToolOperation_ = toolOperation_;
        cachedPlaying_ = session_.Playing();
        cachedDisplayBackground_ = stageDisplayBackground_;
        frameCached_ = !history;
    } else if (submitted) {
        return translate([] { return true; });
    }
    reason.clear();
    return true;
}
static bool NearlyEqualMatrix(const cpu_math::Matrix& a, const cpu_math::Matrix& b) {
    for (size_t k = 0; k < a.size(); ++k) {
        const float scale = std::max(1.f, std::max(std::abs(a[k]), std::abs(b[k])));
        if (!(std::abs(a[k] - b[k]) <= 1e-4f * scale))
            return false;
    }
    return true;
}
static bool NearlyEqualVector(const cpu_math::Vec3& a, const cpu_math::Vec3& b) {
    for (size_t k = 0; k < a.size(); ++k) {
        const float scale = std::max(1.f, std::max(std::abs(a[k]), std::abs(b[k])));
        if (!(std::abs(a[k] - b[k]) <= 1e-4f * scale))
            return false;
    }
    return true;
}
// Everything the reference BVH, materials, textures and sky depend on, except
// the view/projection camera. Camera-only drags then reuse the packed scene.
static bool SameSceneGeometry(const render::SceneRenderList& a, const render::SceneRenderList& b) {
    if (a.draws.size() != b.draws.size())
        return false;
    if (a.camera.width != b.camera.width || a.camera.height != b.camera.height)
        return false;
    if (a.light.enabled != b.light.enabled || a.light.color != b.light.color)
        return false;
    const bool orbitChanged = a.camera.world != b.camera.world;
    // MMD folds the camera orbit into the camera world, every object's world
    // and the stored main-light direction. Compare the effective reference
    // transforms so an orbit that cancels out still counts as unchanged.
    cpu_math::Matrix undoA, undoB;
    if (orbitChanged) {
        if (!cpu_math::Inverse(a.camera.world, undoA) || !cpu_math::Inverse(b.camera.world, undoB))
            return false;
        const auto worldLight = [](const auto& list, const auto& undo) {
            const auto& d = list.light.direction;
            return cpu_math::TransformDirection(cpu_math::Vec3{-d[0], -d[1], -d[2]}, undo);
        };
        if (!NearlyEqualVector(worldLight(a, undoA), worldLight(b, undoB)))
            return false;
    } else if (a.light.direction != b.light.direction) {
        return false;
    }
    const auto meshEqual = [](const auto& x, const auto& y) {
        return x == y || (x && y && x->indexFormat == y->indexFormat && x->bytes == y->bytes);
    };
    for (size_t i = 0; i < a.draws.size(); ++i) {
        const auto& x = a.draws[i];
        const auto& y = b.draws[i];
        if (x.sceneObject != y.sceneObject)
            return false;
        if (x.sceneSubset != y.sceneSubset)
            return false;
        if (x.accessoryPlacement != y.accessoryPlacement)
            return false;
        if (!x.accessoryPlacement &&
            (orbitChanged ? !NearlyEqualMatrix(cpu_math::Multiply(x.world, undoA),
                                               cpu_math::Multiply(y.world, undoB))
                          : x.world != y.world))
            return false;
        if (x.vertexLayout != y.vertexLayout)
            return false;
        if (x.firstIndex != y.firstIndex)
            return false;
        if (x.indexCount != y.indexCount)
            return false;
        if (!meshEqual(x.vertices, y.vertices))
            return false;
        if (!meshEqual(x.indices, y.indices))
            return false;
        if (x.material.diffuse != y.material.diffuse)
            return false;
        if (x.material.ambient != y.material.ambient)
            return false;
        if (x.material.specular != y.material.specular)
            return false;
        if (x.material.emissive != y.material.emissive)
            return false;
        if (x.material.shininess != y.material.shininess)
            return false;
        if (x.material.doubleSided != y.material.doubleSided)
            return false;
        if (x.material.additive != y.material.additive)
            return false;
        if (x.material.materialTintMorphs != y.material.materialTintMorphs)
            return false;
        if (x.material.screenUv != y.material.screenUv ||
            x.material.sphereTexture != y.material.sphereTexture ||
            x.material.sphereMode != y.material.sphereMode ||
            x.material.sphereMultiply != y.material.sphereMultiply ||
            x.material.sphereAdd != y.material.sphereAdd)
            return false;
        if (x.material.baseTexture != y.material.baseTexture)
            return false;
        if (x.material.objectOpacity != y.material.objectOpacity)
            return false;
    }
    return true;
}

// Resource versions can change on a tick without changing the posed vertices.
static bool SameReferencePose(const render::SceneRenderList& a, const render::SceneRenderList& b) {
    return a.camera.world == b.camera.world && a.camera.view == b.camera.view &&
           a.camera.projection == b.camera.projection && SameSceneGeometry(a, b);
}

bool Viewport::PrepareReference(const render::SceneRenderSettings& settings, std::string& reason,
                                bool queueReference) {
    const QSize extent(int(settings.width), int(settings.height));
    // The path-traced preview follows the document's output size. The finished
    // film is scaled to the viewport when presented; exports keep using the
    // export dialog's own width/height.
    QSize traceExtent(0, 0);
    const auto& output = session_.Document().envelope.settings;
    if (output.renderWidth > 0 && output.renderHeight > 0 && output.renderWidth <= 16384 &&
        output.renderHeight <= 16384)
        traceExtent = QSize(int(output.renderWidth), int(output.renderHeight));
    const unsigned traceWidth = unsigned(traceExtent.width());
    const unsigned traceHeight = unsigned(traceExtent.height());
    const auto frameTime = session_.Runtime().Session()->Pose().frame;
    const auto path = ray::ResolveSceneRenderPath(settings.display);
    const auto& runtime = session_.Runtime();
    const auto extract = [&](render::SceneRenderList& list) {
        return pipeline_->render.Call(
            [&] { return producer_.ExtractScene(runtime, settings, list, reason, false); });
    };
    const auto& assets = session_.Assets();
    const auto& doc = session_.Document();
    // With no geometry every primary ray sees the environment. Draw that image
    // directly rather than starting an empty BVH or a progressive trace. Check
    // asset slots, not just this frame's draw list (hidden models are not empty).
    if (queueReference && path == SceneRenderPath::RayTracingGpu && !doc.view.captureMode &&
        doc.models.empty() && doc.accessories.empty() && assets.models.empty() &&
        assets.accessories.empty() && assets.modelPaths.empty() && assets.accessoryPaths.empty() &&
        !assets.picture && assets.picturePath.empty() && !doc.picture.enabled &&
        assets.videoPath.empty() && !doc.avi.enabled && session_.Effects().assignments.empty() &&
        settings.display.rayConfigPath.empty()) {
        render::SceneRenderList pose;
        if (!extract(pose))
            return false;
        if (analyticSky_ && frameCached_ && referenceProject_ == session_.Path() &&
            referenceRevision_ == session_.Revision() &&
            referenceAppearance_ == session_.AppearanceRevision() &&
            referenceTraceExtent_ == traceExtent && SameReferencePose(*previewPose_, pose) &&
            render::CanUseDefaultReferenceSky(settings.display, session_.Path())) {
            referenceFrame_.source = pose.source;
            reason.clear();
            return true;
        }
        rhi::RenderFrame sky;
        if (render::TryBuildEmptyReferencePreview(pose, settings.display, session_.Path(), sky,
                                                  traceWidth, traceHeight)) {
            if (referencePreview_)
                ResetReference();
            analyticSky_ = true;
            referenceProject_ = session_.Path();
            referenceRevision_ = session_.Revision();
            referenceAppearance_ = session_.AppearanceRevision();
            referenceTraceExtent_ = traceExtent;
            previewPose_ = std::make_shared<render::SceneRenderList>(std::move(pose));
            referenceFrame_ = std::move(sky);
            RecordPathState(path, path, {});
            frameCached_ = true;
            ++frameBuilds_;
            reason.clear();
            return true;
        }
    }
    if (analyticSky_) {
        ResetReference();
        frameCached_ = false;
    }
    // An accessory monitor is resolved by camera rays in the reference film.
    // It does not turn the interactive viewport into a synchronous capture.
    const bool allowTemporalDenoise = queueReference;
    bool allowResident = false;
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
    allowResident = allowTemporalDenoise && path == SceneRenderPath::RayTracingGpu &&
                    BackendType() == int(rhi::Backend::Vulkan) &&
                    !qEnvironmentVariableIsSet("MDS_RAYPT_NO_RESIDENT");
#ifdef __ANDROID__
    // Keep software traversal off the presentation queue on Android.
    allowResident = allowResident && RayQuerySupported();
#endif
#endif
    if (referencePreview_ && (referenceAllowsResident_ != allowResident ||
                              referencePreview_->allowTemporalDenoise != allowTemporalDenoise))
        ResetReference();
    const bool compatible = referencePreview_ && referencePath_ == path &&
                            referenceProject_ == session_.Path() && referenceExtent_ == extent &&
                            referenceTraceExtent_ == traceExtent &&
                            referenceRayConfig_ == settings.display.rayConfigPath;
    const bool current = compatible && cachedModel_ == session_.Selected().model &&
                         referenceRevision_ == session_.Revision() &&
                         referenceAppearance_ == session_.AppearanceRevision() &&
                         referencePlaying_ == session_.Playing();
    if (referenceJob_.valid()) {
        const bool draggingSameView =
            path == SceneRenderPath::RayTracingGpu && referencePath_ == path &&
            (pressed_ || touchNavigation_.Active() || sceneDragMode_ || headerDragOperation_) &&
            referenceExtent_ == extent && referenceTraceExtent_ == traceExtent &&
            referenceProject_ == session_.Path() &&
            referenceAppearance_ == session_.AppearanceRevision() &&
            referencePlaying_ == session_.Playing() && cachedModel_ == session_.Selected().model;
        const bool sameTime = previewPose_ && previewPose_->source.frame == frameTime;
        bool accept =
            (current && (sameTime || session_.Playing())) || (compatible && draggingSameView);
        if (!compatible || referenceAppearance_ != session_.AppearanceRevision() ||
            cachedModel_ != session_.Selected().model || referencePlaying_ != session_.Playing() ||
            (!session_.Playing() && !draggingSameView &&
             (!sameTime || referenceRevision_ != session_.Revision())))
            referenceCancel_->store(true);
        if (referenceJob_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            reason = "reference-render-pending";
            return false;
        }
        if (!accept && compatible && previewPose_ && !referenceCancel_->load()) {
            render::SceneRenderList latest;
            if (!extract(latest))
                return false;
            accept = SameReferencePose(*previewPose_, latest);
        }
        if (!accept)
            referenceCancel_->store(true);
        auto completed = referenceJob_.get();
        referencePoll_.stop();
        if (referenceCancel_->load()) {
            previewPose_.reset();
            previewScenePose_.reset();
            frameCached_ = false;
        } else if (completed.rebuiltScene && completed.error.empty()) {
            previewScenePose_ = previewPose_;
        }
        if (accept && !referenceCancel_->load() &&
            (session_.Playing() || !completed.error.empty() ||
             completed.frame.source.frame == frameTime)) {
            if (!completed.error.empty()) {
                reason = std::move(completed.error);
                return false;
            }
            frameCached_ = true;
            referenceSamples_ = completed.samples;
            referenceFrame_ = std::move(completed.frame);
            RecordPathState(path, path, {});
            ++frameBuilds_;
            reason.clear();
            return true;
        }
    }
    // Hold the captured pose for a paused progressive film. The editor continues
    // to simulate hair and cloth at idle, but that drift must not throw away
    // every sample batch. A seek (even to the same frame) still counts.
    const auto& counters = runtime.Counters();
    const auto updates = counters.frames - counters.idleFrames;
    const bool sameAppearance = referenceAppearance_ == session_.AppearanceRevision();
    bool restart = !compatible || !frameCached_ || !previewPose_ || !sameAppearance;
    bool cameraOnly = false;
    auto pose = previewPose_;
    // Compare actual poses on edits and timeline changes. Identical geometry
    // can still accumulate across consecutive playback frames.
    if (restart || !current || referenceFrame_.source.frame != frameTime ||
        (!session_.Assets().models.empty() && previewPoseUpdates_ != updates)) {
        auto latest = std::make_shared<render::SceneRenderList>();
        if (!extract(*latest))
            return false;
        const bool samePose = pose && SameReferencePose(*pose, *latest);
        // A view-only change can keep the packed reference scene and its BVH;
        // only the camera rows need to be rewritten for the next sample. This
        // also applies while the previous async frame has not been presented
        // yet (frameCached_ == false), which is the normal state during a drag.
        // Compare to a full-scene pose, not the last camera-only pose: small
        // differences must not accumulate over successive drags.
        const bool moved = pose && (pose->camera.world != latest->camera.world ||
                                    pose->camera.view != latest->camera.view ||
                                    pose->camera.projection != latest->camera.projection);
        if (compatible && sameAppearance && moved && previewScenePose_ &&
            cachedModel_ == session_.Selected().model && path == SceneRenderPath::RayTracingGpu &&
            SameSceneGeometry(*previewScenePose_, *latest))
            cameraOnly = true;
        restart = restart || !samePose;
        pose = std::move(latest);
    }
    if (!compatible) {
        if (referencePreview_)
            ResetReference();
        referencePreview_ = std::make_shared<rt::ReferencePreview>();
        referencePreview_->allowTemporalDenoise = allowTemporalDenoise;
    }
    previewPose_ = pose;
    previewPoseUpdates_ = updates;
    if (!restart && referencePreview_->samples >= rt::ReferencePreview::MaxSamples)
        return true;
    // Do not start a long refinement batch while the camera is being dragged:
    // it would occupy the single reference job and stall the next camera sample.
    if (!restart && path == SceneRenderPath::RayTracingGpu && CameraInteracting() &&
        !referenceFrame_.passes.empty())
        return true;
    referenceRayConfig_ = settings.display.rayConfigPath;
    referenceCancel_ = std::make_shared<std::atomic_bool>(false);
    referenceProject_ = session_.Path();
    cachedModel_ = session_.Selected().model;
    referenceExtent_ = extent;
    referenceTraceExtent_ = traceExtent;
    referencePath_ = path;
    referenceRevision_ = session_.Revision();
    referenceAppearance_ = session_.AppearanceRevision();
    referencePlaying_ = session_.Playing();
    referenceAllowsResident_ = allowResident;
    frameCached_ = false;
    auto backend = options_;
    backend.surface.reset();
    rt::ResidentPreviewDispatch dispatch;
#ifdef MIKUDANCESTUDIO_RHI_VULKAN
    if (allowResident) {
        dispatch = [pipeline = pipeline_.get(), cancel = referenceCancel_](const auto& work) {
            return pipeline->backend.Call([&] {
                auto* device = pipeline->controller->GetDevice();
                if (cancel->load() || !device ||
                    pipeline->controller->State() != rhi::PreviewState::Ready ||
                    device->BackendType() != rhi::Backend::Vulkan)
                    return false;
                if (!pipeline->residentPreview)
                    pipeline->residentPreview = std::make_unique<rt::ResidentRayPTPreview>(*device);
                return work(*pipeline->residentPreview);
            });
        };
    }
#endif
    auto render = [pose, display = settings.display, project = session_.Path(), backend,
                   preview = referencePreview_, restart, cameraOnly, cancel = referenceCancel_,
                   dispatch = std::move(dispatch), traceWidth, traceHeight] {
        ReferenceResult result;
        if (cancel->load())
            return result;
        try {
            const bool ok =
                dispatch ? render::TraceSceneFrameResident(*pose, display, project, result.frame,
                                                           result.error, backend, cancel.get(),
                                                           preview, restart, cameraOnly, dispatch,
                                                           traceWidth, traceHeight)
                         : render::TraceSceneFrame(
                               *pose, display, project, render::ReferenceQuality::Preview,
                               result.frame, result.error, backend, false, cancel.get(),
                               preview.get(), restart, cameraOnly, {}, traceWidth, traceHeight);
            if (!ok && result.error.empty())
                result.error = "reference-render-failed";
            result.samples = preview->samples;
            result.rebuiltScene = preview->rebuiltScene;
        } catch (const std::exception& error) {
            result.error = error.what();
        }
        return result;
    };
    if (queueReference) {
        referenceJob_ = pipeline_->trace.Post(std::move(render));
        referencePoll_.start();
        reason = "reference-render-pending";
        return false;
    }
    auto completed = pipeline_->trace.Call(std::move(render));
    reason = std::move(completed.error);
    if (!reason.empty())
        return false;
    if (completed.rebuiltScene)
        previewScenePose_ = previewPose_;
    frameCached_ = true;
    referenceSamples_ = completed.samples;
    referenceFrame_ = std::move(completed.frame);
    RecordPathState(path, path, {});
    ++frameBuilds_;
    return true;
}
int Viewport::ActiveBone() const {
    return session_.ActiveBone();
}
int Viewport::ToolAt(QPointF point) {
    render::ViewportTools tools;
    tools.camera = session_.Selected().model == 255;
    tools.playing = session_.Playing();
    tools.editMode = session_.Document().timeline.editMode;
    const auto ratio = devicePixelRatio();
    const auto w = unsigned(std::max(1, qRound(width() * ratio)));
    const auto h = unsigned(std::max(1, qRound(height() * ratio)));
    if (!tools.camera && ActiveBone() >= 0) {
        std::string reason;
        if (!session_.PrepareView(reason) ||
            !render::SceneBoneScreenPoints(session_.Runtime(), session_.Selected().model, w, h,
                                           bonePoints_, reason, session_.Selected().model))
            return 0;
        if (unsigned(ActiveBone()) < bonePoints_.size()) {
            tools.centerX = bonePoints_[unsigned(ActiveBone())].x;
            tools.centerY = bonePoints_[unsigned(ActiveBone())].y;
        }
    }
    return render::ViewportToolAt(tools, qRound(point.x() * ratio), qRound(point.y() * ratio),
                                  float(w), float(h), render::BackgroundViewScale(int(w)));
}
std::uint64_t Viewport::Submissions() const {
    return pipeline_->submissions;
}
std::uint64_t Viewport::PreviewDeviceReadbacks() const {
    return pipeline_->previewReadbacks.load(std::memory_order_relaxed);
}
std::uint64_t Viewport::PreviewDevicePresentations() const {
    return pipeline_->previewPresentations.load(std::memory_order_relaxed);
}
void Viewport::SampleFrameRate() {
    if (!fpsClock_.isValid())
        fpsClock_.start();
    ++fpsFrames_;
    if (fpsClock_.elapsed() <= 1000)
        return;
    // Match the original one-second render-frame counter: the sampled frame is
    // excluded, and cap-adjacent results snap to the nominal rate.
    framesPerSecond_ = IsRayTracing(activePath_)
                           ? unsigned(std::lround(1000.0 * fpsFrames_ / fpsClock_.elapsed()))
                           : (fpsFrames_ > 0 ? fpsFrames_ - 1 : 0);
    if (framesPerSecond_ == 29)
        framesPerSecond_ = 30;
    else if (framesPerSecond_ == 59)
        framesPerSecond_ = 60;
    fpsFrames_ = 0;
    fpsClock_.restart();
}
QPoint Viewport::DevicePoint(QPointF point) const {
    return {qRound(point.x() * devicePixelRatio()), qRound(point.y() * devicePixelRatio())};
}
void Viewport::FinishBoxSelection() {
    if (!box_)
        return;
    std::string reason;
    bool ok = true;
    if (!session_.Playing() && session_.Selected().model == boxModel_) {
        const auto bounds = QRect(DevicePoint(anchor_), DevicePoint(previous_)).normalized();
        ok = session_.BoxSelectBones(bonePoints_, bounds.left(), bounds.top(), bounds.right(),
                                     bounds.bottom(), boxAdditive_, true, reason);
    }
    box_ = false;
    pressed_ = false;
    frameCached_ = false;
    if (isExposed())
        setMouseGrabEnabled(false);
    if (changed)
        changed(ok, reason);
}
bool Viewport::BeginCenteredCursor(int operation, QWindow* inputSurface) {
    if (operation < 9 && operation != 1 && operation != 2)
        return true;
    const auto ratio = devicePixelRatio();
    const int w = qRound(width() * ratio), h = qRound(height() * ratio);
    if (operation >= 9) {
        const auto restore =
            render::ViewportToolRestorePoint(operation, w, h, render::BackgroundViewScale(w));
        restoreCursor_ = {qRound(restore[0] / ratio), qRound(restore[1] / ratio)};
    }
    savedCursor_ = cursor();
    centeredCursor_ = true;
    setCursor(Qt::BlankCursor);
    // Hidden/offscreen tests never request capture or global pointer movement.
    cursorWarped_ = isExposed() && !QGuiApplication::platformName().startsWith("wayland");
    if (cursorWarped_) {
        previous_ = QPoint(qRound((w / 2) / ratio), qRound((h / 2) / ratio));
        QCursor::setPos(mapToGlobal(previous_.toPoint()));
    }
    toolPrevious_ = DevicePoint(previous_);
    relativePosition_ = toolPrevious_;
    if (isExposed() && QGuiApplication::platformName().startsWith("wayland")) {
        if (!relativePointer_)
            relativePointer_ = CreateWaylandRelativePointer();
        auto* surface = inputSurface ? inputSurface : this;
        std::string reason;
        // The pointer is focused on the canvas for a header press, and on the
        // child native window for an axis press. Lock the actual focused surface.
        const auto restore = surface->mapFromGlobal(mapToGlobal(restoreCursor_));
        relativePosition_ = QPoint(w / 2, h / 2);
        toolPrevious_ = relativePosition_.toPoint();
        const bool ok =
            relativePointer_ &&
            relativePointer_->Begin(
                *surface, restore,
                [this](QPointF delta) {
                    relativePosition_ += delta * devicePixelRatio();
                    if (!std::isfinite(relativePosition_.x()) ||
                        !std::isfinite(relativePosition_.y()) ||
                        std::abs(relativePosition_.x()) > 100000000 ||
                        std::abs(relativePosition_.y()) > 100000000) {
                        CancelInput();
                        if (changed)
                            changed(false, "relative-pointer-position-overflow");
                        return;
                    }
                    ToolMotion(relativePosition_.toPoint(), QGuiApplication::keyboardModifiers());
                },
                [this](const std::string& error) {
                    CancelInput();
                    if (changed)
                        changed(false, error);
                },
                reason);
        if (!ok) {
            FinishToolDrag();
            if (changed)
                changed(false, reason.empty() ? "wayland-relative-pointer-unavailable" : reason);
            return false;
        }
    }
    return true;
}
void Viewport::FinishToolDrag(bool restorePosition) {
    if (!boneDragMode_ && !physicsDragMode_ && !sceneDragMode_ && !headerDragOperation_)
        return;
    if (boneDragMode_)
        session_.EndBoneDrag();
    boneDragMode_ = 0;
    physicsDragMode_ = 0;
    sceneDragMode_ = 0;
    headerDragOperation_ = 0;
    dragResource_.reset();
    pressed_ = false;
    toolOperation_ = 0;
    if (centeredCursor_) {
        if (relativePointer_)
            relativePointer_->End(restorePosition);
        const bool warp = cursorWarped_ && restorePosition && isExposed();
        centeredCursor_ = cursorWarped_ = false;
        setCursor(savedCursor_);
        if (warp)
            QCursor::setPos(mapToGlobal(restoreCursor_));
    }
    if (isExposed() && !QGuiApplication::platformName().startsWith("wayland"))
        setMouseGrabEnabled(false);
}
bool Viewport::BeginHeaderDrag(unsigned operation, QPoint position, QPoint restore,
                               QWindow* inputSurface) {
    if ((operation != 1 && operation != 2) || boneDragMode_ || physicsDragMode_ || sceneDragMode_ ||
        headerDragOperation_ || box_)
        return false;
    headerDragOperation_ = operation;
    pressed_ = true;
    MarkCameraInteraction();
    previous_ = position;
    restoreCursor_ = restore;
    if (!BeginCenteredCursor(int(operation), inputSurface))
        return false;
    if (isExposed() && !QGuiApplication::platformName().startsWith("wayland"))
        setMouseGrabEnabled(true);
    if (changed)
        changed(true, {});
    return true;
}
void Viewport::CancelInput() {
    const bool active =
        boneDragMode_ || physicsDragMode_ || sceneDragMode_ || headerDragOperation_ || box_;
    FinishToolDrag();
    FinishBoxSelection();
    pressed_ = false;
    touchNavigation_.Reset();
    if (active && changed)
        changed(true, {});
}
bool Viewport::event(QEvent* event) {
#if defined(__ANDROID__) || defined(Q_OS_WIN)
    if (event->type() == QEvent::TouchBegin || event->type() == QEvent::TouchUpdate ||
        event->type() == QEvent::TouchEnd || event->type() == QEvent::TouchCancel) {
        auto* touch = static_cast<QTouchEvent*>(event);
        QList<QPointF> positions;
        positions.reserve(touch->points().size());
        for (const auto& point : touch->points())
            positions.append(point.position());
        const auto step = touchNavigation_.Handle(
            event->type(), positions,
            [this](QPointF point) {
                return session_.Selected().model == 255 && ToolAt(point) == 0;
            },
            [this] { CancelInput(); });
        if (step.handled) {
            if (step.ended) {
                // The one-finger orbit is over. The mouse/wheel grace period
                // bridges separate moves while a drag is still in progress; a
                // completed touch gesture must not keep refinement idle for a
                // second after the finger is lifted.
                cameraInteractionUntil_ = {};
            } else {
                if (drag && step.hasDrag) {
                    const QPoint delta = DevicePoint(step.dragDelta);
                    if (!delta.isNull())
                        drag(delta, step.buttons, Qt::NoModifier);
                }
                if (zoom && step.wheelDelta)
                    zoom(step.wheelDelta);
                MarkCameraInteraction();
            }
            touch->accept();
            return true;
        }
    }
#endif
    const bool geometryChanged = event->type() == QEvent::ScreenChangeInternal ||
                                 event->type() == QEvent::DevicePixelRatioChange ||
                                 event->type() == QEvent::Resize;
    if (geometryChanged)
        frameCached_ = false;
    if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide ||
        event->type() == QEvent::UngrabMouse || geometryChanged) {
        CancelInput();
    }
    if (event->type() == QEvent::PlatformSurface &&
        static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() ==
            QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
        FinishToolDrag();
        FinishBoxSelection();
        frameCached_ = false;
        ResetReference();
        pipeline_->Close();
        effects_.InvalidateTargets();
        producer_.ResetHistory();
        options_.surface.reset();
#ifdef __ANDROID__
        androidSurfaceSize_ = {};
#endif
    }
    return QWindow::event(event);
}
void Viewport::mousePressEvent(QMouseEvent* e) {
    if (boneDragMode_ || physicsDragMode_ || sceneDragMode_ || headerDragOperation_)
        return;
    pressed_ = true;
    MarkCameraInteraction();
    previous_ = e->position();
    pressPosition_ = e->position();
    const int operation = e->button() == Qt::LeftButton ? ToolAt(previous_) : 0;
    if (operation == 21) {
        session_.CycleCoordinateSystem();
        if (changed)
            changed(true, {});
        return;
    }
    if (operation >= 15 && operation <= 20 && session_.Selected().model == 255 &&
        !session_.Playing()) {
        sceneDragMode_ = unsigned(operation - 2);
        toolOperation_ = operation;
        if (!BeginCenteredCursor(operation))
            return;
        if (isExposed() && !QGuiApplication::platformName().startsWith("wayland"))
            setMouseGrabEnabled(true);
        if (changed)
            changed(true, {});
        return;
    }
    const auto physics = physicsEdit ? physicsEdit() : render::PhysicsEditView{};
    if (physics.edit && operation >= 3 && operation <= 5)
        return; // Native physics editor consumes these rotation modes without editing bones.
    if (physics.edit && physicsDrag && operation >= 9 && operation <= 14 && !session_.Playing()) {
        static constexpr unsigned modes[]{4, 5, 6, 10, 11, 12};
        physicsDragMode_ = modes[operation - 9];
        dragModel_ = physics.slot;
        dragResource_ = session_.Runtime().Resource(dragModel_);
        toolOperation_ = operation;
        toolPrevious_ = DevicePoint(previous_);
        if (!BeginCenteredCursor(operation))
            return;
        if (isExposed() && !QGuiApplication::platformName().startsWith("wayland"))
            setMouseGrabEnabled(true);
        if (changed)
            changed(true, {});
        return;
    }
    if (e->button() == Qt::LeftButton && session_.Selected().model != 255 && !session_.Playing()) {
        std::string reason;
        if (!session_.PrepareView(reason)) {
            if (changed)
                changed(false, reason);
            return;
        }
        if (!render::SceneBoneScreenPoints(
                session_.Runtime(), session_.Selected().model,
                unsigned(std::max(1, qRound(width() * devicePixelRatio()))),
                unsigned(std::max(1, qRound(height() * devicePixelRatio()))), bonePoints_, reason,
                session_.Selected().model)) {
            if (changed)
                changed(false, reason);
            return;
        }
        if (operation >= 3 && operation <= 14 && ActiveBone() >= 0 &&
            unsigned(ActiveBone()) < bonePoints_.size()) {
            static constexpr int modes[]{1, 2, 3, 7, 8, 9, 4, 5, 6, 10, 11, 12};
            const auto ratio = devicePixelRatio();
            boneDrag_ = {};
            boneDrag_.mode = modes[operation - 3];
            boneDrag_.viewWidth = std::max(1, qRound(width() * ratio));
            boneDrag_.viewHeight = std::max(1, qRound(height() * ratio));
            // Use the physical viewport for picking, clip W and drag sensitivity together.
            if (!render::SceneBoneScreenPoints(session_.Runtime(), session_.Selected().model,
                                               unsigned(boneDrag_.viewWidth),
                                               unsigned(boneDrag_.viewHeight), bonePoints_, reason,
                                               session_.Selected().model)) {
                if (changed)
                    changed(false, reason);
                return;
            }
            const auto& active = bonePoints_[unsigned(ActiveBone())];
            boneDrag_.originX = active.x;
            boneDrag_.originY = active.y;
            boneDrag_.clipW = active.clipW;
            boneDrag_.viewScale = render::BackgroundViewScale(boneDrag_.viewWidth);
            if (boneDrag_.mode >= 7 && boneDrag_.mode <= 9 && boneDrag_.clipW <= 0) {
                if (changed)
                    changed(false, "bone-drag-projection-unavailable");
                return;
            }
            if (!session_.BeginBoneDrag(unsigned(boneDrag_.mode), reason)) {
                if (changed)
                    changed(false, reason);
                return;
            }
            boneDragMode_ = boneDrag_.mode;
            if (boneDragStarted)
                boneDragStarted();
            dragModel_ = session_.Selected().model;
            dragResource_ = session_.Runtime().Resource(dragModel_);
            toolOperation_ = operation;
            toolPrevious_ = DevicePoint(previous_);
            if (!BeginCenteredCursor(operation))
                return;
            if (isExposed() && !QGuiApplication::platformName().startsWith("wayland"))
                setMouseGrabEnabled(true);
            if (changed)
                changed(true, {});
            return;
        }
        anchor_ = previous_;
        box_ = session_.Document().timeline.editMode == 1;
        if (box_) {
            boxModel_ = session_.Selected().model;
            boxAdditive_ = e->modifiers() & Qt::ShiftModifier;
            frameCached_ = false;
            if (isExposed())
                setMouseGrabEnabled(true);
            if (changed)
                changed(true, {});
        }
        if (session_.Document().timeline.editMode == 0) {
            const bool ok = session_.PickBone(bonePoints_, DevicePoint(previous_).x(),
                                              DevicePoint(previous_).y(),
                                              e->modifiers() & Qt::ShiftModifier, reason);
            if (changed)
                changed(ok, reason);
        }
    }
}
void Viewport::mouseMoveEvent(QMouseEvent* e) {
    if (!pressed_) {
        const auto operation = ToolAt(e->position());
        if (operation != toolOperation_) {
            toolOperation_ = operation;
            if (changed)
                changed(true, {});
        }
        return;
    }
    auto point = e->position();
    const auto delta = DevicePoint(point) - DevicePoint(previous_);
    if (headerDragOperation_ || sceneDragMode_ || boneDragMode_ || physicsDragMode_) {
        if (!(e->buttons() & Qt::LeftButton)) {
            CancelInput();
            return;
        }
        // A pending/active Wayland request consumes only relative protocol
        // motion. Do not count its matching absolute Qt event a second time.
        if (!relativePointer_ || !relativePointer_->Requested())
            ToolMotion(DevicePoint(point), e->modifiers());
        return;
    }
    previous_ = point;
    if (box_ && (e->buttons() & Qt::LeftButton)) {
        std::string reason;
        if (session_.Playing() || session_.Selected().model != boxModel_) {
            FinishBoxSelection();
            return;
        }
        boxAdditive_ = e->modifiers() & Qt::ShiftModifier;
        frameCached_ = false;
        const auto bounds = QRect(DevicePoint(anchor_), DevicePoint(point)).normalized();
        const bool ok = session_.BoxSelectBones(bonePoints_, bounds.left(), bounds.top(),
                                                bounds.right(), bounds.bottom(),
                                                e->modifiers() & Qt::ShiftModifier, false, reason);
        if (changed)
            changed(ok, reason);
        return;
    }
    if (drag)
        drag(delta, e->buttons(), e->modifiers());
}
void Viewport::ToolMotion(QPoint point, Qt::KeyboardModifiers modifiers) {
    MarkCameraInteraction();
    const auto motion = point - toolPrevious_;
    const auto previous = toolPrevious_;
    toolPrevious_ = point;
    if (headerDragOperation_) {
        std::string reason;
        const bool ok = session_.DragViewTool(
            headerDragOperation_, motion.x(), motion.y(), modifiers & Qt::ShiftModifier,
            modifiers & Qt::ControlModifier,
            render::BackgroundViewScale(qRound(width() * devicePixelRatio())), reason);
        if (!ok)
            FinishToolDrag();
        if (changed)
            changed(ok, reason);
        return;
    }
    if (sceneDragMode_) {
        if (session_.Playing() || session_.Selected().model != 255) {
            FinishToolDrag();
            if (changed)
                changed(true, {});
            return;
        }
        std::string reason;
        const bool ok =
            session_.DragSceneAxis(sceneDragMode_, motion.y(), modifiers & Qt::ShiftModifier,
                                   modifiers & Qt::ControlModifier, reason);
        if (!ok)
            FinishToolDrag();
        if (changed)
            changed(ok, reason);
        return;
    }
    if (physicsDragMode_) {
        const auto physics = physicsEdit ? physicsEdit() : render::PhysicsEditView{};
        if (!physics.edit || physics.slot != dragModel_ || session_.Playing() ||
            session_.Runtime().Resource(dragModel_) != dragResource_ || !physicsDrag ||
            !physicsDrag(physicsDragMode_, motion.y(), modifiers & Qt::ShiftModifier))
            FinishToolDrag();
        if (changed)
            changed(true, {});
        return;
    }
    if (boneDragMode_) {
        std::string reason;
        if (session_.BoneDragMode() != unsigned(boneDragMode_) ||
            session_.Selected().model != dragModel_ || session_.Playing() ||
            session_.Runtime().Resource(dragModel_) != dragResource_) {
            FinishToolDrag();
            if (changed)
                changed(true, {});
            return;
        }
        if (!session_.PrepareView(reason) ||
            !render::SceneBoneScreenPoints(
                session_.Runtime(), dragModel_, unsigned(boneDrag_.viewWidth),
                unsigned(boneDrag_.viewHeight), bonePoints_, reason, dragModel_) ||
            ActiveBone() < 0 || unsigned(ActiveBone()) >= bonePoints_.size()) {
            FinishToolDrag();
            if (changed)
                changed(false, reason);
            return;
        }
        boneDrag_.clipW = bonePoints_[unsigned(ActiveBone())].clipW;
        boneDrag_.previousX = previous.x();
        boneDrag_.previousY = previous.y();
        boneDrag_.x = point.x();
        boneDrag_.y = point.y();
        boneDrag_.shift = modifiers & Qt::ShiftModifier;
        boneDrag_.control = modifiers & Qt::ControlModifier;
        const bool ok = session_.DragBones(boneDrag_, reason);
        if (!ok)
            FinishToolDrag();
        if (changed)
            changed(ok, reason);
        return;
    }
}
void Viewport::mouseReleaseEvent(QMouseEvent* e) {
    const bool wasBox = box_;
    if ((boneDragMode_ || physicsDragMode_ || sceneDragMode_ || headerDragOperation_) &&
        e->button() == Qt::LeftButton) {
        FinishToolDrag(true);
        if (changed)
            changed(true, {});
        return;
    }
    if (box_ && e->button() == Qt::LeftButton) {
        previous_ = e->position();
        boxAdditive_ = e->modifiers() & Qt::ShiftModifier;
        FinishBoxSelection();
    }
    pressed_ = false;
    if (e->button() == Qt::LeftButton && !wasBox && !boneDragMode_ && !physicsDragMode_ &&
        !sceneDragMode_ && !headerDragOperation_ && modelClick &&
        (e->position() - pressPosition_).manhattanLength() <= 4)
        modelClick(pressPosition_);
}
void Viewport::MarkCameraInteraction() {
    // Keep refinement paused long enough that a slow camera sample plus input
    // dispatch cannot let a long refinement batch slip between two drag moves.
    cameraInteractionUntil_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
}
bool Viewport::CameraInteracting() const {
    return pressed_ || touchNavigation_.Active() ||
           std::chrono::steady_clock::now() < cameraInteractionUntil_;
}
void Viewport::wheelEvent(QWheelEvent* e) {
    if (zoom) {
        MarkCameraInteraction();
        zoom(e->angleDelta().y());
    }
}
bool RenderImage(const runtime::SceneRuntime& scene, const editor::EditorAssets& assets,
                 const std::filesystem::path& builtins, const rhi::BackendOptions& options,
                 unsigned width, unsigned height, QImage& image, std::string& reason,
                 const SceneDisplayOptions& display, const editor::EffectDocument& effectDocument,
                 const std::filesystem::path& project, std::optional<std::uint8_t> editorModel) {
    rhi::FileAssetSource files(builtins);
    render::SceneFrameProducer producer;
    if (!producer.Load(scene, EditorRenderSources(assets), files, reason))
        return false;
    render::SceneRenderSettings settings;
    settings.width = width;
    settings.height = height;
    settings.display = display;
    settings.editorModel = editorModel;
    if (IsRayTracing(ray::ResolveSceneRenderPath(display))) {
        render::SceneRenderList list;
        rhi::RenderFrame traced;
        if (!producer.ExtractScene(scene, settings, list, reason, false) ||
            !render::TraceSceneFrame(list, display, project, render::ReferenceQuality::Export,
                                     traced, reason, options))
            return false;
        const auto& pixels = traced.resources.front().texture.levels.front().pixels;
        image =
            QImage(pixels.data(), int(width), int(height), int(width * 4), QImage::Format_RGBA8888)
                .copy();
        return !image.isNull();
    }
    auto backend = rhi::CreateOffscreenBackendDevice(width, height, options);
    if (!backend) {
        reason = backend.reason;
        return false;
    }
    VideoDecoder video;
    if (scene.Session() && !assets.videoPath.empty()) {
        const bool visible = scene.Session()->Document().avi.enabled != 0;
        const double seconds = visible ? scene.Session()->Pose().frame / 30. : assets.video.seconds;
        const bool native = visible ? !scene.Playing() : assets.video.nativeThirtyHz;
        media::VideoFrame decoded;
        std::int64_t time;
        if (media::VideoTime(seconds, time) && assets.video.nativeThirtyHz == native &&
            assets.video.frozen.Covers(time))
            decoded = assets.video.frozen;
        else if (!video.Open(assets.videoPath, reason) ||
                 !video.ReadScene(seconds, native, decoded, {}, reason))
            return false;
        settings.video = decoded.image;
    }
    rhi::RenderFrame frame;
    const ray::RayDefaultPathInputs rayInputs{
        !effectDocument.assignments.empty(),
        settings.display.wireframe,
        settings.display.transparentModels,
        settings.video != nullptr,
        assets.picture != nullptr,
        backend.device->BackendType() != rhi::Backend::Null &&
            backend.device->FormatFeatures(rhi::TextureFormat::Rgba16Float).render};
    const bool useRayDefault =
        ray::ResolveSceneRenderPath(settings.display) == SceneRenderPath::RayDefault &&
        ray::RayDefaultUnavailableReason({}, rayInputs).empty();
    bool rayBuilt = false;
    if (useRayDefault) {
        render::SceneRenderList sceneList;
        if (!producer.ExtractScene(scene, settings, sceneList, reason))
            return false;
        // Fall back for MMD material state the Ray path does not express.
        if (ray::RayDefaultUnavailableReason(sceneList, rayInputs).empty()) {
            // The project path locates `<scene>.ray.txt` for every scene,
            // including accessory-only ones with no model path.
            std::filesystem::path hintPath = project;
            if (hintPath.empty() && !assets.modelPaths.empty())
                hintPath = assets.modelPaths.begin()->second;
            auto rayCfg = ray::ResolveRayConfig(settings.display, hintPath);
            if (!settings.display.antialiasing)
                rayCfg.aaMode = ray::RayAntiAliasingMode::Off;
            if (!ray::BuildRaySceneFrame(sceneList, rayCfg, frame, reason))
                return false;
            rayBuilt = true;
        }
    }
    if (!rayBuilt) {
        if (!producer.BuildLegacy(scene, settings, frame, reason))
            return false;
        render::SceneEffects effects;
        rhi::RenderFrame effected;
        if (!effects.Build(effectDocument, 1, scene, EditorRenderSources(assets), settings, options,
                           frame, effected, reason))
            return false;
        frame = std::move(effected);
        const auto multisampled = rhi::ApplyFrameMultisampling(
            frame, display.antialiasing ? SceneAntialiasSamples(*backend.device) : 1);
        if (!multisampled) {
            reason = multisampled.reason;
            return false;
        }
        rhi::SceneRenderer renderer(*backend.device);
        rhi::PreparedModelFrame prepared;
        rhi::CompletionToken token;
        auto result = renderer.Prepare(1, frame, prepared);
        if (result)
            result = renderer.Submit(prepared, token);
        if (!result) {
            reason = result.reason;
            return false;
        }
        if (!effects.Commit(reason))
            return false;
        rhi::AttachmentReadback pixels;
        if (!renderer.ReadTarget(1, frame.finalColor, pixels)) {
            reason = "export-readback-failed";
            return false;
        }
        image = QImage(pixels.bytes.data(), int(width), int(height), int(width * 4),
                       QImage::Format_RGBA8888)
                    .copy();
        return !image.isNull();
    }
    rhi::SceneRenderer renderer(*backend.device);
    rhi::PreparedModelFrame prepared;
    rhi::CompletionToken token;
    auto result = renderer.Prepare(1, frame, prepared);
    if (result)
        result = renderer.Submit(prepared, token);
    if (!result) {
        reason = result.reason;
        return false;
    }
    rhi::AttachmentReadback pixels;
    if (!renderer.ReadTarget(1, frame.finalColor, pixels)) {
        reason = "export-readback-failed";
        return false;
    }
    image = QImage(pixels.bytes.data(), int(width), int(height), int(width * 4),
                   QImage::Format_RGBA8888)
                .copy();
    return !image.isNull();
}
}
