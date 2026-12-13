#include "viewport.hpp"
#include "mikudancestudio/rt_scene.hpp"
#include "mikudancestudio/cpu_math.hpp"
#include "mikudancestudio/background_placement.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/rhi_vulkan.hpp"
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
#include <cmath>
#include <chrono>
namespace mikudancestudio::qt {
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
    if (auto* device = const_cast<rhi::ScenePreviewController&>(controller_).GetDevice();
        device && device->BackendType() == rhi::Backend::Vulkan)
        return rhi::QueryVulkanStats(*device).swapchainRebuilds;
#endif
    return 0;
}
unsigned Viewport::AntialiasSamples() const {
    if (const auto* device = controller_.GetDevice())
        return SceneAntialiasSamples(*device);
    if (!supportedSamples_) {
        auto options = options_;
        options.surface.reset();
        auto probe = rhi::CreateOffscreenBackendDevice(1, 1, options);
        supportedSamples_ = probe ? SceneAntialiasSamples(*probe.device) : 1;
    }
    return supportedSamples_;
}
Viewport::Viewport(editor::EditorSession& session, const std::filesystem::path& assets)
    : session_(session), builtins_(assets) {
    setObjectName("mmd.viewport");
    referencePoll_.setInterval(8);
    connect(&referencePoll_, &QTimer::timeout, this, [this] {
        if (!referenceJob_.valid() ||
            referenceJob_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        referencePoll_.stop();
        if (IsRayTracing(ray::ResolveSceneRenderPath(session_.DisplayOptions()))) {
            std::string reason;
            Render(reason);
        } else {
            referenceJob_.get();
        }
    });
#ifdef __ANDROID__
    setSurfaceType(QSurface::VulkanSurface);
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state != Qt::ApplicationActive) {
                    controller_.Close();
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
    if (referenceCancel_)
        referenceCancel_->store(true);
    changed = {};
    FinishToolDrag();
    FinishBoxSelection();
    controller_.Close();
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
    controller_.Close();
    producer_.ResetHistory();
    if (referenceJob_.valid())
        referenceCancel_->store(true);
    referencePreview_.reset();
    previewPose_.reset();
    options_ = options;
    effects_.Reset();
    deviceError_.clear();
    supportedSamples_ = 0;
}
bool Viewport::Reset(std::string& reason) {
    deviceError_.clear();
    FinishToolDrag();
    FinishBoxSelection();
    frameCached_ = false;
    producer_.ResetHistory();
    if (!controller_.ReplaceDevice()) {
        reason = controller_.Reason();
        return false;
    }
    effects_.InvalidateTargets();
    return true;
}
bool Viewport::OutputLimits(QSize& output, std::string& reason) const {
    // Reuse the active device where possible. Before first presentation, query
    // a tiny offscreen device without creating a surface or touching the desktop.
    auto* device = controller_.GetDevice();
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
bool Viewport::Render(std::string& reason, bool hiddenAcceptance) {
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
#ifdef __ANDROID__
    if (options_.surface && options_.surface->health() == rhi::SurfaceHealth::Removed) {
        if (!controller_.Close()) {
            reason = controller_.Reason();
            return false;
        }
        options_.surface.reset();
        androidSurfaceSize_ = {};
        frameCached_ = false;
        effects_.InvalidateTargets();
        producer_.ResetHistory();
    }
#endif
    if (controller_.State() == rhi::PreviewState::Closed) {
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
        if (!controller_.Open(desc, options_)) {
            reason = controller_.Reason();
            return false;
        }
    }
#ifdef __ANDROID__
    if (androidSurfaceSize_ != pixels) {
        ResizeAndroidSurface(*this, pixels);
        androidSurfaceSize_ = pixels;
    }
#endif
    if (!controller_.Resize(w, h)) {
#ifdef __ANDROID__
        if (options_.surface->health() == rhi::SurfaceHealth::Removed) {
            reason.clear();
            return true;
        }
#endif
        reason = controller_.Reason();
        return false;
    }
    // Android delivers Qt geometry and native Surface dimensions separately.
    // RetryLater retains the old swapchain; do not submit a new-sized frame to
    // it (or let recovery rebuild the old extent while drawing the new frame).
    if (controller_.State() == rhi::PreviewState::Suspended) {
        reason.clear();
        return true;
    }
    QElapsedTimer buildTimer;
    if (profileFrame_)
        buildTimer.start();
    if (!PrepareFrame(w, h, reason)) {
        if (reason == "background-video-pending" || reason == "reference-render-pending") {
            reason.clear();
            return true; // Never submit a previous seek's frame as the new time.
        }
        // Present an unmistakable error surface, never the previous successful
        // scene. No scene history or staged effect state is committed here.
        effects_.Abandon();
        frameCached_ = false;
        if (VideoFailure().empty() || !videoErrorPresented_)
            PresentError(w, h);
        videoErrorPresented_ = !VideoFailure().empty();
        return false;
    }
    videoErrorPresented_ = false;
    const auto submissions = Submissions();
    if (profileFrame_)
        cpuTimings_.build = buildTimer.nsecsElapsed() / 1e6;
    if (!controller_.Draw(cachedFrame_, nullptr, profileFrame_ ? &cpuTimings_.draw : nullptr)) {
        effects_.Abandon();
        frameCached_ = false;
#ifdef __ANDROID__
        if (options_.surface->health() == rhi::SurfaceHealth::Removed) {
            reason.clear();
            return true;
        }
#endif
        reason = controller_.Reason();
        deviceError_ = reason;
        failedRevision_ = session_.Revision();
        failedEffects_ = session_.EffectRevision();
        failedUpdates_ = session_.Runtime().Counters().frames;
        failedWidth_ = w;
        failedHeight_ = h;
        PresentError(w, h);
        return false;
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
    if (controller_.State() == rhi::PreviewState::Failed && !controller_.ReplaceDevice())
        return;
    // The clear-only frame drops scene resources. Start a new scene lifetime,
    // so recovery can upload the same immutable CPU versions again rather than
    // attempting to revive versions retired by this diagnostic frame.
    if (!controller_.Unload())
        return;
    effects_.InvalidateTargets();
    producer_.ResetHistory();
    controller_.Resume();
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
    controller_.Draw(error);
}
bool Viewport::PrepareFrame(unsigned w, unsigned h, std::string& reason) {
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
    if (!w || !h || w > 4096 || h > 4096) {
        reason = "scene_render_settings";
        return false;
    }
    if (!session_.PrepareView(reason) || !overlay_.Load(builtins_, reason))
        return false;
    cpuTimings_.view = elapsed();
    const auto& assets = session_.Assets();
    if (!loadedAssets_ || assets.models != loaded_.models ||
        assets.accessories != loaded_.accessories || assets.modelPaths != loaded_.modelPaths ||
        assets.modelTexturePaths != loaded_.modelTexturePaths ||
        assets.accessoryPaths != loaded_.accessoryPaths || assets.picture != loaded_.picture ||
        assets.videoPath != loaded_.videoPath) {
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
        if (!PrepareReference(settings, reason))
            return false;
        // Keep the progressive film free of UI, including when reusing a finished film.
        cachedFrame_ = referenceFrame_;
        return overlay_.Append(session_.Runtime(), settings, {}, session_.Playing(), cachedFrame_,
                               reason, &tools, render::SceneEditorOverlay::Content::ViewportHud);
    }
    if (referenceCancel_)
        referenceCancel_->store(true);
    if (IsRayTracing(activePath_)) {
        frameCached_ = false;
        referenceFrame_ = {};
        referencePreview_.reset();
        previewPose_.reset();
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
    const auto* device = controller_.GetDevice();
    const auto samples =
        settings.display.antialiasing && device ? SceneAntialiasSamples(*device) : 1;
    const auto revision = session_.Revision(), updates = session_.Runtime().Counters().frames;
    const bool history = session_.Document().view.captureMode != 0;
    const auto physics = physicsEdit ? physicsEdit() : render::PhysicsEditView{};
    if (!frameCached_ || history || physics.edit || cachedEffects_ != session_.EffectRevision() ||
        cachedRevision_ != revision || cachedUpdates_ != updates || cachedWidth_ != w ||
        cachedHeight_ != h || cachedSamples_ != samples ||
        cachedModel_ != session_.Selected().model || cachedBone_ != ActiveBone() ||
        cachedPlaying_ != session_.Playing() || cachedSelectedBones_ != session_.Selected().bones ||
        informationChanged || cachedEditMode_ != session_.Document().timeline.editMode ||
        cachedCoordinateSystem_ != session_.CoordinateSystem() ||
        cachedToolOperation_ != toolOperation_ ||
        cachedAppearanceRevision_ != session_.AppearanceRevision()) {
        frameCached_ = false;
        const bool useRayDefault =
            ray::ResolveSceneRenderPath(settings.display) == SceneRenderPath::RayDefault &&
            session_.Effects().assignments.empty() && !settings.display.wireframe &&
            !settings.display.transparentModels && !settings.video && !assets.picture && device &&
            device->BackendType() != rhi::Backend::Null &&
            device->FormatFeatures(rhi::TextureFormat::Rgba16Float).render;
        bool rayBuilt = false;
        if (useRayDefault) {
            render::SceneRenderList sceneList;
            if (!producer_.ExtractScene(session_.Runtime(), settings, sceneList, reason))
                return false;
            // Fall back for MMD material state the Ray path does not express.
            if (ray::SupportsRayDefault(sceneList)) {
                // Prefer the project itself so `<scene>.ray.txt` is found for
                // accessory-only scenes that carry no model path.
                std::filesystem::path hintPath = session_.Path();
                if (hintPath.empty() && !assets.modelPaths.empty())
                    hintPath = assets.modelPaths.begin()->second;
                auto rayCfg = ray::ResolveRayConfig(settings.display, hintPath);
                if (!settings.display.antialiasing)
                    rayCfg.aaMode = ray::RayAntiAliasingMode::Off;
                if (!ray::BuildRaySceneFrame(sceneList, rayCfg, cachedFrame_, reason,
                                             profileFrame_ ? &cpuTimings_.reusedSchedule : nullptr))
                    return false;
                rayBuilt = true;
            }
        }
        if (!rayBuilt) {
            if (!producer_.BuildLegacy(session_.Runtime(), settings, cachedFrame_, reason))
                return false;
            rhi::RenderFrame effected;
            if (!effects_.Build(session_.Effects(), session_.EffectRevision(), session_.Runtime(),
                                EditorRenderSources(assets), settings, options_, cachedFrame_,
                                effected, reason))
                return false;
            cachedFrame_ = std::move(effected);
        }
        cpuTimings_.scene = elapsed();
        tools.physicsEdit = physics;
        if (!overlay_.Append(session_.Runtime(), settings, session_.Selected().bones,
                             session_.Playing(), cachedFrame_, reason, &tools))
            return false;
        const auto multisampled =
            rhi::ApplyFrameMultisampling(cachedFrame_, rayBuilt ? 1u : samples);
        if (!multisampled) {
            reason = multisampled.reason;
            return false;
        }
        cpuTimings_.overlay = elapsed();
        ++frameBuilds_;
        cachedRevision_ = revision;
        cachedEffects_ = session_.EffectRevision();
        cachedAppearanceRevision_ = session_.AppearanceRevision();
        cachedUpdates_ = updates;
        cachedSamples_ = samples;
        cachedFramesPerSecond_ = framesPerSecond_;
        activePath_ = rayBuilt ? SceneRenderPath::RayDefault : SceneRenderPath::Legacy;
        cachedWidth_ = w;
        cachedHeight_ = h;
        cachedModel_ = session_.Selected().model;
        cachedBone_ = ActiveBone();
        cachedSelectedBones_ = session_.Selected().bones;
        cachedEditMode_ = session_.Document().timeline.editMode;
        cachedCoordinateSystem_ = session_.CoordinateSystem();
        cachedToolOperation_ = toolOperation_;
        cachedPlaying_ = session_.Playing();
        frameCached_ = !history;
    }
    reason.clear();
    return true;
}
// Runtime ticks may publish a fresh resource version even when the posed vertices
// are identical. Only reuse radiance if the actual reference inputs still match.
static bool SameReferencePose(const render::SceneRenderList& a, const render::SceneRenderList& b) {
    if (a.draws.size() != b.draws.size() || a.camera.world != b.camera.world ||
        a.camera.view != b.camera.view || a.camera.projection != b.camera.projection ||
        a.light.enabled != b.light.enabled || a.light.direction != b.light.direction ||
        a.light.color != b.light.color)
        return false;
    const auto meshEqual = [](const auto& x, const auto& y) {
        return x == y || (x && y && x->indexFormat == y->indexFormat && x->bytes == y->bytes);
    };
    for (size_t i = 0; i < a.draws.size(); ++i) {
        const auto& x = a.draws[i];
        const auto& y = b.draws[i];
        if (x.world != y.world || x.sceneObject != y.sceneObject ||
            x.vertexLayout != y.vertexLayout || x.firstIndex != y.firstIndex ||
            x.indexCount != y.indexCount || x.material.diffuse != y.material.diffuse ||
            x.material.specular != y.material.specular ||
            x.material.ambient != y.material.ambient ||
            x.material.emissive != y.material.emissive ||
            x.material.shininess != y.material.shininess ||
            x.material.baseTexture != y.material.baseTexture ||
            !meshEqual(x.vertices, y.vertices) || !meshEqual(x.indices, y.indices))
            return false;
    }
    return true;
}
static bool NearlyEqualMatrix(const cpu_math::Matrix& a, const cpu_math::Matrix& b) {
    for (size_t k = 0; k < a.size(); ++k) {
        const float scale = std::max(1.f, std::max(std::abs(a[k]), std::abs(b[k])));
        if (std::abs(a[k] - b[k]) > 1e-4f * scale)
            return false;
    }
    return true;
}
static bool NearlyEqualVector(const cpu_math::Vec3& a, const cpu_math::Vec3& b) {
    for (size_t k = 0; k < a.size(); ++k) {
        const float scale = std::max(1.f, std::max(std::abs(a[k]), std::abs(b[k])));
        if (std::abs(a[k] - b[k]) > 1e-4f * scale)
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
    // MMD folds the camera orbit into the camera world, every object's world
    // and the stored main-light direction. Compare the effective reference
    // transforms so an orbit that cancels out still counts as unchanged.
    cpu_math::Matrix undoA, undoB;
    if (!cpu_math::Inverse(a.camera.world, undoA) || !cpu_math::Inverse(b.camera.world, undoB))
        return false;
    const auto sunA = cpu_math::TransformDirection(
        cpu_math::Vec3{-a.light.direction[0], -a.light.direction[1], -a.light.direction[2]}, undoA);
    const auto sunB = cpu_math::TransformDirection(
        cpu_math::Vec3{-b.light.direction[0], -b.light.direction[1], -b.light.direction[2]}, undoB);
    if (!NearlyEqualVector(sunA, sunB))
        return false;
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
        if (!NearlyEqualMatrix(cpu_math::Multiply(x.world, undoA),
                               cpu_math::Multiply(y.world, undoB)))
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
        if (x.material.baseTexture != y.material.baseTexture)
            return false;
        if (x.material.objectOpacity != y.material.objectOpacity)
            return false;
    }
    return true;
}

bool Viewport::PrepareReference(const render::SceneRenderSettings& settings, std::string& reason) {
    const QSize extent(int(settings.width), int(settings.height));
    const auto frameTime = session_.Runtime().Session()->Pose().frame;
    const auto path = ray::ResolveSceneRenderPath(settings.display);
    const bool compatible = referencePreview_ && referencePath_ == path &&
                            referenceProject_ == session_.Path() && referenceExtent_ == extent &&
                            referenceRayConfig_ == settings.display.rayConfigPath;
    const bool current = compatible && cachedModel_ == session_.Selected().model &&
                         referenceRevision_ == session_.Revision() &&
                         referenceAppearance_ == session_.AppearanceRevision() &&
                         referencePlaying_ == session_.Playing();
    if (referenceJob_.valid()) {
        const bool draggingSameView =
            path == SceneRenderPath::RayTracingGpu && referencePath_ == path &&
            (pressed_ || sceneDragMode_ || headerDragOperation_) && referenceExtent_ == extent &&
            referenceProject_ == session_.Path() &&
            referenceAppearance_ == session_.AppearanceRevision() &&
            referencePlaying_ == session_.Playing() && cachedModel_ == session_.Selected().model;
        bool accept = current || (compatible && draggingSameView);
        if (!accept && compatible && previewPose_ && !referenceCancel_->load()) {
            render::SceneRenderList latest;
            if (!producer_.ExtractScene(session_.Runtime(), settings, latest, reason, false))
                return false;
            accept = SameReferencePose(*previewPose_, latest);
        }
        if (!accept)
            referenceCancel_->store(true);
        if (referenceJob_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            reason = "reference-render-pending";
            return false;
        }
        auto completed = referenceJob_.get();
        referencePoll_.stop();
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
            activePath_ = path;
            ++frameBuilds_;
            reason.clear();
            return true;
        }
    }
    const auto updates = session_.Runtime().Counters().frames;
    bool restart = !compatible || !frameCached_ || !previewPose_;
    bool cameraOnly = false;
    auto pose = previewPose_;
    // A tick (including playback or a seek) can change the posed scene. The
    // frame number itself is metadata and does not invalidate accumulated light.
    if (restart || !current || referenceFrame_.source.frame != frameTime ||
        (!session_.Assets().models.empty() && previewPoseUpdates_ != updates)) {
        auto latest = std::make_shared<render::SceneRenderList>();
        if (!producer_.ExtractScene(session_.Runtime(), settings, *latest, reason, false))
            return false;
        const bool samePose = pose && SameReferencePose(*pose, *latest);
        // A view-only change can keep the packed reference scene and its BVH;
        // only the camera rows need to be rewritten for the next sample. This
        // also applies while the previous async frame has not been presented
        // yet (frameCached_ == false), which is the normal state during a drag.
        if (compatible && pose && !samePose && path == SceneRenderPath::RayTracingGpu &&
            SameSceneGeometry(*pose, *latest))
            cameraOnly = true;
        restart = restart || !samePose;
        pose = std::move(latest);
    }
    if (!compatible)
        referencePreview_ = std::make_shared<rt::ReferencePreview>();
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
    referencePath_ = path;
    referenceRevision_ = session_.Revision();
    referenceAppearance_ = session_.AppearanceRevision();
    referencePlaying_ = session_.Playing();
    frameCached_ = false;
    auto backend = options_;
    backend.surface.reset();
    auto render = [pose, display = settings.display, project = session_.Path(), backend,
                   preview = referencePreview_, restart, cameraOnly, cancel = referenceCancel_] {
        ReferenceResult result;
        try {
            if (!render::TraceSceneFrame(*pose, display, project, render::ReferenceQuality::Preview,
                                         result.frame, result.error, backend, false, cancel.get(),
                                         preview.get(), restart, cameraOnly) &&
                result.error.empty())
                result.error = "reference-render-failed";
            result.samples = preview->samples;
        } catch (const std::exception& error) {
            result.error = error.what();
        }
        return result;
    };
    if (isExposed()) {
        referenceJob_ = std::async(std::launch::async, std::move(render));
        referencePoll_.start();
        reason = "reference-render-pending";
        return false;
    }
    auto completed = render();
    reason = std::move(completed.error);
    if (!reason.empty())
        return false;
    frameCached_ = true;
    referenceSamples_ = completed.samples;
    referenceFrame_ = std::move(completed.frame);
    activePath_ = path;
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
    const auto* renderer = const_cast<rhi::ScenePreviewController&>(controller_).GetRenderer();
    return renderer ? renderer->Stats().submissions : 0;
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
    touchNavigation_ = false;
    touchSpan_ = 0;
    if (active && changed)
        changed(true, {});
}
bool Viewport::event(QEvent* event) {
#ifdef __ANDROID__
    if (event->type() == QEvent::TouchBegin || event->type() == QEvent::TouchUpdate ||
        event->type() == QEvent::TouchEnd || event->type() == QEvent::TouchCancel) {
        auto* touch = static_cast<QTouchEvent*>(event);
        const auto& points = touch->points();
        if (event->type() == QEvent::TouchCancel || event->type() == QEvent::TouchEnd) {
            const bool handled = touchNavigation_;
            touchNavigation_ = false;
            touchSpan_ = 0;
            if (handled) {
                touch->accept();
                return true;
            }
        } else if (!points.isEmpty() &&
                   (touchNavigation_ || points.size() > 1 ||
                    (session_.Selected().model == 255 && ToolAt(points[0].position()) == 0))) {
            const auto center = points.size() > 1
                                    ? (points[0].position() + points[1].position()) / 2
                                    : points[0].position();
            const double span =
                points.size() > 1 ? QLineF(points[0].position(), points[1].position()).length() : 0;
            if (touchNavigation_ && (span > 0) == (touchSpan_ > 0)) {
                const auto delta = DevicePoint(center - touchCenter_);
                if (drag && !delta.isNull())
                    drag(delta, span > 0 ? Qt::MiddleButton : Qt::RightButton, Qt::NoModifier);
                if (zoom && span > 0 && touchSpan_ > 0) {
                    const int wheel = qRound(120 * std::log(span / touchSpan_) / std::log(1.1));
                    if (wheel)
                        zoom(wheel);
                }
            } else {
                CancelInput();
            }
            touchNavigation_ = true;
            touchCenter_ = center;
            touchSpan_ = span;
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
        controller_.Close();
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
}
void Viewport::MarkCameraInteraction() {
    // Keep refinement paused long enough that a slow camera sample plus input
    // dispatch cannot let a long refinement batch slip between two drag moves.
    cameraInteractionUntil_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
}
bool Viewport::CameraInteracting() const {
    return pressed_ || std::chrono::steady_clock::now() < cameraInteractionUntil_;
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
    const bool useRayDefault =
        ray::ResolveSceneRenderPath(settings.display) == SceneRenderPath::RayDefault &&
        effectDocument.assignments.empty() && !settings.display.wireframe &&
        !settings.display.transparentModels && !settings.video && !assets.picture &&
        backend.device->BackendType() != rhi::Backend::Null &&
        backend.device->FormatFeatures(rhi::TextureFormat::Rgba16Float).render;
    bool rayBuilt = false;
    if (useRayDefault) {
        render::SceneRenderList sceneList;
        if (!producer.ExtractScene(scene, settings, sceneList, reason))
            return false;
        // Fall back for MMD material state the Ray path does not express.
        if (ray::SupportsRayDefault(sceneList)) {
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
