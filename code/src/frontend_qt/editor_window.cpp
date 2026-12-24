#include "editor_window.hpp"
#include "android_back_guard.hpp"
#include <QAbstractButton>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include "editor_canvas.hpp"
#include "combo_items.hpp"
#include "numeric_dialog.hpp"
#include "english_name_dialog.hpp"
#include "model_physics_dialog.hpp"
#include "preferences_dialog.hpp"
#include "effect_dialog.hpp"
#include "export_dialog.hpp"
#include <QStatusBar>
#include "model_labels.hpp"
#include "editor_font.hpp"
#include "editor_style.hpp"
#include "velvet/velvet_widgets.hpp"
#include "mikudancestudio/idle_render_gate.hpp"
#include "mikudancestudio/editor_rotation.hpp"
#include "mikudancestudio/mmd_control_specs.hpp"
#include "mikudancestudio/ray_scene_frame.hpp"
#include "mikudancestudio/text_encoding.hpp"
#include <QApplication>
#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollBar>
#include <QDebug>
#include <QSlider>
#include <QTextStream>
#include <QScreen>
#include <cmath>

namespace mikudancestudio::qt {
using namespace editor;
using namespace panel;
std::filesystem::path Path(const QString& text) {
    return std::filesystem::u8path(text.toUtf8().toStdString());
}
QString Path(const std::filesystem::path& path) {
    return QString::fromUtf8(path.u8string().c_str());
}
namespace {
QString Name(const std::vector<char>& bytes) {
    std::string name;
    text::DecodeCp932({bytes.data(), bytes.size()}, name);
    return QString::fromUtf8(name.c_str());
}

}
EditorWindow::EditorWindow(std::filesystem::path assets, bool testing,
                           std::unique_ptr<AudioOutput> audio,
                           std::optional<EditorSettingsStore> settings)
    : assets_(std::move(assets)), settings_(std::move(settings)), testing_(testing),
      audio_(std::move(audio), testing) {
    InstallEditorStyle(*qApp);
    setObjectName("mmd.editor");
    setAcceptDrops(true);
    installEventFilter(this);
    // W650: persistent Android Back controller (qApp filter for the lifetime of
    // this window): swallows the armed Key_Back KeyRelease and performs the
    // explicit root BACK action.
    backController_ = new AndroidBackController(this);
    qApp->installEventFilter(backController_);
#ifdef __ANDROID__
    setMinimumSize(320, 160);
#else
    setMinimumSize(640, 480);
#endif
    resize(1024, 768);
#ifdef __ANDROID__
    // Android owns the Activity bounds. Follow its available geometry on
    // keyboard resizing and rotation instead of retaining a desktop window size.
    setWindowState(Qt::WindowMaximized);
#endif
    menuBar()->setNativeMenuBar(false);
    setFont(EditorFont(language_.Code()));
    // The original menu retains the system non-client font, independently
    // of the language-specific font applied to panel controls.
    menuBar()->setFont(SystemMenuFont());
    canvas_ = new Canvas(language_, session_, assets_, this);
    canvas_->setAcceptDrops(true);
    canvas_->installEventFilter(this);
    setCentralWidget(canvas_);
    timeline_ = new Timeline(session_, language_, assets_, canvas_);
    timeline_->installEventFilter(this);
    timeline_->changed = [this] { Refresh(); };
    timeline_->seek = [this](unsigned frame, std::string& reason) {
        return SeekFrame(frame, reason);
    };
    interpolation_ = new Interpolation(session_, canvas_);
    interpolation_->installEventFilter(this);
    interpolation_->changed = [this](bool ok, const std::string& reason) {
        Result(ok, reason);
        Refresh();
    };
    for (const auto& spec : ui::kControls) {
        QWidget* widget = nullptr;
        const auto cls =
            spec.wcls ? QString::fromWCharArray(spec.wcls) : QString::fromLatin1(spec.acls);
        if (cls == "BUTTON") {
            const auto style = spec.style & 15;
            if ((spec.style & 0x1000u) && (style == 2 || style == 3 || style == 4 || style == 9)) {
                // BS_PUSHLIKE is still a toggle, painted as a push button.
                auto* button = new QPushButton(canvas_);
                button->setCheckable(true);
                widget = button;
            } else if (style == 2 || style == 3)
                widget = new QCheckBox(canvas_);
            else if (style == 4 || style == 9) {
                auto* b = new QRadioButton(canvas_);
                b->setAutoExclusive(false);
                widget = b;
            } else
                widget = new QPushButton(canvas_);
            connect(static_cast<QAbstractButton*>(widget), &QAbstractButton::clicked, this,
                    [this, id = spec.id] { Dispatch(id); });
        } else if (cls == "EDIT") {
            auto* edit = new QLineEdit(canvas_);
            edit->setFrame((spec.style & 0x00800000u) != 0);
            edit->setProperty("mmdNativeWindowBorder",
                              (spec.style & 0x00800000u) && !(spec.ex & 0x00000200u));
            edit->setAlignment(Qt::AlignCenter);
            widget = edit;
            connect(edit, &QLineEdit::editingFinished, this, [this, edit, id = spec.id] {
                // Focus changes/reparenting also finish untouched fields. Never
                // write rounded display text back into the live scene.
                if (!refreshing_ && edit->isModified()) {
                    edit->setModified(false);
                    EditField(id);
                }
            });
        } else if (cls == "COMBOBOX") {
            auto* combo = new QComboBox(canvas_);
            widget = combo;
            connect(combo, qOverload<int>(&QComboBox::activated), this,
                    [this, id = spec.id](int i) { Combo(id, i); });
        } else if (cls.contains("SCROLLBAR", Qt::CaseInsensitive)) {
            auto* scroll = new QScrollBar(
                spec.id == kTimelineVScroll ? Qt::Vertical : Qt::Horizontal, canvas_);
            widget = scroll;
            connect(scroll, &QScrollBar::valueChanged, this,
                    [this, id = spec.id](int v) { Slider(id, v); });
        } else {
            auto* slider =
                new QSlider(spec.id == kFrameVolumeSlider ? Qt::Vertical : Qt::Horizontal, canvas_);
            widget = slider;
            slider->setProperty("mmdNativeTrackbar", true);
            slider->setTickPosition(spec.style & 0x10u ? QSlider::NoTicks : QSlider::TicksBelow);
            // Original WM_CREATE suppresses intermediate ticks, retaining endpoints.
            slider->setTickInterval(1000);
            slider->setRange(0, 100);
            connect(slider, &QSlider::valueChanged, this, [this, id = spec.id](int v) {
                if (!refreshing_)
                    Slider(id, v);
            });
        }
        widget->setObjectName(QString("control.%1").arg(spec.id));
        widget->setProperty("mmdControlId", spec.id);
        widget->installEventFilter(this);
        controls_[spec.id] = widget;
    }
    if (!settings_ && !testing_)
        settings_.emplace(EditorSettingsStore::ForApplication());
    bool haveSettings = false;
    EditorSettings saved;
    if (settings_) {
        QString diagnostic;
        saved = settings_->Load(diagnostic);
        if (!diagnostic.isEmpty())
            qWarning().noquote() << diagnostic;
        haveSettings = true;
    }
    storedUiMode_ = haveSettings ? saved.uiMode : uiMode_;
    const QString tracePath = qEnvironmentVariable("MDS_FRAME_TIMINGS");
    if (!tracePath.isEmpty()) {
        frameTimings_.setFileName(tracePath);
        if (frameTimings_.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
            frameTimings_.write(
                "backend,path,width,height,screen_hz,fps_limit,playing,cursor_s,"
                "timer_interval_ms,present_interval_ms,scene_update_ms,pose_ms,physics_ms,"
                "frame_build_ms,prepare_ms,submit_ms,present_ms,collect_ms,tick_ms,schedule_hit,reference_executor,reference_spp\n");
        else
            qWarning() << "Frame timings:" << frameTimings_.errorString();
    }
    rhi::BackendOptions options;
    options.backend = rhi::DefaultBackend();
    options.vulkanLibrary = qEnvironmentVariable("MDS_TEST_VULKAN_LIBRARY").toStdString();
    if (qEnvironmentVariable("MDS_GPU_DRIVER") == "software")
        options.driver = rhi::BackendDriver::Software;
    if (haveSettings && saved.backend >= 0 && rhi::BackendAvailable(rhi::Backend(saved.backend)))
        options.backend = rhi::Backend(saved.backend);
    CreateViewport(options);
    bool startSeparate = false;
    if (haveSettings) {
        lowPower_ = saved.lowPower;
        session_.SetMipmaps(saved.mipmaps);
        session_.SetAntialiasing(saved.antialiasing);
        session_.SetWireframe(saved.wireframe);
        // -1 keeps the platform default (mobile stays on the original
        // fixed-function renderer); only an explicit choice overrides it.
        if (saved.renderPath >= 0)
            session_.SetRenderPath(static_cast<SceneRenderPath>(saved.renderPath));
        session_.SetRayConfigPath(saved.rayConfigPath.toStdString());
        HybridRtDisplayOptions hybridRt;
        hybridRt.overrideActive = saved.hybridRtOverride;
        hybridRt.enabled = saved.hybridRtEnabled;
        hybridRt.rtShadows = saved.hybridRtShadows;
        if (saved.aoMode >= int(AmbientOcclusionMode::Off) &&
            saved.aoMode <= int(AmbientOcclusionMode::Cortao))
            hybridRt.ao = static_cast<AmbientOcclusionMode>(saved.aoMode);
        hybridRt.surfelGi = saved.hybridSurfelGi;
        hybridRt.ssrPtFallback = saved.hybridSsrPtFallback;
        hybridRt.svgf = saved.hybridSvgf;
        if (saved.hybridRtQuality == int(HybridRtQuality::Balanced) ||
            saved.hybridRtQuality == int(HybridRtQuality::Performance))
            hybridRt.quality = static_cast<HybridRtQuality>(saved.hybridRtQuality);
        session_.SetHybridRtOptions(hybridRt);
        fileHistory_.enabled = saved.rememberFolders;
        fileHistory_.Restore(saved.directories);
        language_.Set(saved.language);
        separateGeometry_ = saved.separateGeometry;
        separateSize_ = saved.separateSize;
        separateOnTop_ = saved.alwaysOnTop;
        startSeparate = saved.separate;
        firstRunSeen_ = saved.firstRunSeen;
        recentProject_ = saved.recentProject;
        uiMode_ = saved.uiMode;
        velvetSize_ = saved.velvetSize;
    }
    BuildMenus();
    Texts();
    Refresh();
    if (startSeparate)
        SetSeparateWindow(true);
    timer_.setParent(this);
    timer_.setObjectName("editor.frameTimer");
    timer_.setTimerType(Qt::PreciseTimer);
    RefreshFrameTimer();
    connect(&timer_, &QChronoTimer::timeout, this, [this] {
        const auto nanoseconds = clock_.nsecsElapsed();
        clock_.restart();
        Tick(double(nanoseconds) / 1000000000.);
    });
    clock_.start();
    if (!testing_)
        timer_.start();
    TranslateStandardDialogs();
}
void EditorWindow::Tick(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0)
        return;
    EnsureViewportWindowShown();
    if (velvet_) {
        // 4 Hz is enough for a readable HUD and keeps the scene timer free.
        if (!velvetStatsClock_.isValid())
            velvetStatsClock_.start();
        if (velvetStatsClock_.elapsed() - velvetLastStatsMs_ >= 250)
            UpdateVelvetStats();
    }
    AdvanceIdleRenderGate(idleRenderState_, session_.Playing(), lowPower_,
                          (englishDialog_ && englishDialog_->Active()) ||
                              (physicsDialog_ && physicsDialog_->Active()));
    if (!idleRenderState_)
        return;
    if (viewRefreshPending_) {
        // Coalesced camera readout update: one set of control writes per frame,
        // regardless of how many mouse/wheel events arrived since the last tick.
        viewRefreshPending_ = false;
        RefreshViewReadouts();
    }
    const bool playing = session_.Playing();
    const double intervalMs = seconds * 1000.;
    QElapsedTimer tick, update;
    CpuSimulationTimings simulation;
    const bool trace = frameTimings_.isOpen();
    const auto submissions = trace ? viewport_->Submissions() : 0;
    double updateMs = 0;
    if (trace)
        tick.start();
    if (playing) {
        const auto position = audio_.ClockPosition();
        const auto audioError = audio_.Error();
        const auto videoError = viewport_->VideoFailure();
        if (!audioError.empty() || !videoError.empty()) {
            StopForMediaFailure(audioError.empty() ? videoError : audioError);
            Refresh();
            return;
        }
        if (position)
            seconds = std::max(0., *position - session_.CursorSeconds());
        std::string reason;
        const auto epoch = session_.PlaybackEpoch();
        if (trace)
            update.start();
        if (seconds > 0 &&
            !Result(session_.Advance(std::min(1., seconds), reason, trace ? &simulation : nullptr),
                    reason))
            session_.Pause();
        if (trace)
            updateMs = update.nsecsElapsed() / 1e6;
        if (session_.Playing() && session_.PlaybackEpoch() != epoch &&
            session_.Document().wave.enabled && !session_.Assets().wave.empty()) {
            if (session_.PlaybackAudioDisabled())
                audio_.ReleaseClock();
            else if (!StartPlaybackAudio(false, reason))
                StopForMediaFailure(reason);
        }
        // Animation advances values and the timeline cursor. The widgets keep
        // their geometry and stacking until an edit, resize or mode transition.
        RefreshWidgets(!session_.Playing());
    } else {
        std::string reason;
        if (trace)
            update.start();
        if (!mediaInterrupted_ &&
            !session_.TickIdle(std::min(1., seconds), reason, trace ? &simulation : nullptr)) {
            // As with a failed render, retain the diagnostic without reopening
            // a modal dialog on every timer tick of a failed runtime.
            lastError_ = QString::fromUtf8(reason.c_str());
            return;
        }
        if (trace)
            updateMs = update.nsecsElapsed() / 1e6;
        UpdateFrame();
    }
    if (trace && viewport_->Submissions() > submissions &&
        viewport_->CpuTimings().draw.presentCompletedNs)
        RecordFrameTimings(intervalMs, updateMs, tick.nsecsElapsed() / 1e6, simulation, playing);
}

void EditorWindow::RecordFrameTimings(double intervalMs, double updateMs, double tickMs,
                                      const CpuSimulationTimings& simulation, bool playing) {
    const auto& t = viewport_->CpuTimings();
    const double presentInterval =
        lastPresentNs_ ? (t.draw.presentCompletedNs - lastPresentNs_) / 1e6 : 0.;
    lastPresentNs_ = t.draw.presentCompletedNs;
    const auto& frame = viewport_->PreparedFrame();
    const auto target = std::find_if(frame.targets.begin(), frame.targets.end(),
                                     [&](const auto& item) { return item.id == frame.finalColor; });
    QTextStream csv(&frameTimings_);
    csv.setRealNumberNotation(QTextStream::FixedNotation);
    csv.setRealNumberPrecision(4);
    const auto path = viewport_->ActivePath();
    const char* pathName = viewport_->RayPathActive() ? "ray" : "legacy";
    if (IsRayTracing(path))
        pathName = path == SceneRenderPath::RayTracingGpu ? "raytracing-gpu" : "raytracing";
    csv << int(viewport_->Options().backend) << ',' << pathName << ','
        << (target == frame.targets.end() ? 0 : target->description.width) << ','
        << (target == frame.targets.end() ? 0 : target->description.height) << ','
        << (viewport_->screen() ? viewport_->screen()->refreshRate() : 0.) << ',' << FrameLimit()
        << ',' << int(playing) << ',' << session_.CursorSeconds() << ',' << intervalMs << ','
        << presentInterval << ',' << updateMs << ',' << simulation.poseMs << ','
        << simulation.physicsMs << ',' << t.build << ',' << t.draw.prepareMs << ','
        << t.draw.submitMs << ',' << t.draw.presentMs << ',' << t.draw.collectMs << ',' << tickMs
        << ',' << int(t.reusedSchedule) << ',';
    if (IsRayTracing(path) && !frame.passes.empty())
        csv << '"' << QString::fromStdString(frame.passes.front().name) << '"';
    csv << ',';
    if (IsRayTracing(path))
        csv << viewport_->ReferenceSamples();
    csv << '\n';
}
bool EditorWindow::StartPlaybackAudio(bool reopen, std::string& reason) {
    if (session_.PlaybackAudioDisabled() || !session_.Document().wave.enabled ||
        session_.Assets().wave.empty())
        return true;
    const auto& path = session_.Assets().wave;
    if ((reopen || audio_.Path() != path) && !audio_.Load(path, reason))
        return false;
    return audio_.Play(session_.CursorSeconds(), reason);
}
void EditorWindow::StopForMediaFailure(const std::string& reason) {
    session_.Pause(false);
    audio_.Stop();
    mediaInterrupted_ = true;
    lastError_ = QString::fromStdString(reason);
    if (!testing_) {
        statusBar()->showMessage(lastError_);
        statusBar()->show();
    }
}
EditorWindow::~EditorWindow() {
    timer_.stop();
    if (backController_) {
        if (qApp)
            qApp->removeEventFilter(backController_);
        delete backController_;
        backController_ = nullptr;
    }
    audio_.Stop();
    delete edgeDialog_.data();
    delete groundShadowDialog_.data();
    delete gravityDialog_.data();
    if (englishDialog_)
        disconnect(englishDialog_, nullptr, this, nullptr);
    delete englishDialog_.data();
    if (physicsDialog_)
        disconnect(physicsDialog_, nullptr, this, nullptr);
    delete physicsDialog_.data();
    delete effectDialog_.data();
    delete exportDialog_.data();
    SaveSettings();
    // The shell owns the viewport container while Velvet is active; hand the
    // surface back before the shell (and its native overlays) are destroyed.
    if (velvet_) {
        if (viewportContainer_)
            viewportContainer_->setParent(canvas_);
        delete velvet_;
        velvet_ = nullptr;
    }
    if (viewportContainer_)
        delete viewportContainer_;
    viewport_ = nullptr;
    viewportContainer_ = nullptr;
    delete separate_;
    separate_ = nullptr;
}
QWidget* EditorWindow::Control(int id) const {
    auto it = controls_.find(id);
    return it == controls_.end() ? nullptr : it->second;
}
bool EditorWindow::Result(bool ok, const std::string& reason) {
    if (ok) {
        lastError_.clear();
        return true;
    }
    lastError_ = QString::fromUtf8(reason.c_str());
    if (!testing_) {
        if (reason == "gravity-key-capacity") {
            QMessageBox message(QMessageBox::NoIcon, language_.Text("dialog.key_capacity.title"),
                                language_.Text("dialog.key_capacity.message").arg(10000),
                                QMessageBox::Ok, this);
            message.exec();
        } else
            QMessageBox::warning(this, language_.Text("dialog.error"), lastError_);
    }
    return false;
}
void EditorWindow::SaveSettings() {
    if (!settings_)
        return;
    EditorSettings settings;
    settings.language = language_.Selection();
    settings.lowPower = lowPower_;
    settings.mipmaps = session_.DisplayOptions().mipmaps;
    settings.antialiasing = session_.DisplayOptions().antialiasing;
    settings.wireframe = session_.DisplayOptions().wireframe;
    settings.rememberFolders = fileHistory_.enabled;
    settings.directories = fileHistory_.Save();
    settings.separate = separate_ != nullptr || restoreSeparate_;
    settings.alwaysOnTop = separateOnTop_;
    settings.separateGeometry = separate_ ? separate_->saveGeometry() : separateGeometry_;
    settings.separateSize =
        separate_ && !separate_->isMaximized() ? separate_->size() : separateSize_;
    settings.backend = viewport_ ? int(viewport_->Options().backend) : -1;
    settings.renderPath = int(session_.DisplayOptions().renderPath);
    settings.rayConfigPath = QString::fromStdString(session_.DisplayOptions().rayConfigPath);
    const auto& hybridRt = session_.DisplayOptions().hybridRt;
    settings.hybridRtOverride = hybridRt.overrideActive;
    settings.hybridRtEnabled = hybridRt.enabled;
    settings.hybridRtShadows = hybridRt.rtShadows;
    settings.aoMode = int(hybridRt.ao);
    settings.hybridSurfelGi = hybridRt.surfelGi;
    settings.hybridSsrPtFallback = hybridRt.ssrPtFallback;
    settings.hybridSvgf = hybridRt.svgf;
    settings.hybridRtQuality = int(hybridRt.quality);
    settings.firstRunSeen = firstRunSeen_;
    settings.recentProject = recentProject_.isEmpty() ? Path(session_.Path()) : recentProject_;
    settings.uiMode = storedUiMode_;
    if (velvet_ && !fullScreen_)
        velvetSize_ = size();
    settings.velvetSize = velvetSize_;
    QString diagnostic;
    if (!settings_->Save(settings, diagnostic))
        qWarning().noquote() << diagnostic;
}
bool EditorWindow::SetLanguage(const QString& language) {
    if (!language_.Set(language))
        return false;
    TranslateStandardDialogs();
    SaveSettings();
    RetranslateMenus();
    Texts();
    Refresh();
    if (preferencesDialog_) {
        preferencesDialog_->Retranslate();
        preferencesDialog_->Reset();
    }
    if (effectDialog_)
        effectDialog_->Retranslate();
    if (exportDialog_)
        exportDialog_->Retranslate();
    return true;
}
void EditorWindow::Effects() {
    if (!effectDialog_)
        effectDialog_ = new EffectDialog(
            session_, language_,
            [this](auto address) { return viewport_->EffectDefinition(address); },
            [this] { return viewport_->EffectReport(); }, [this] { Refresh(); }, this);
    effectDialog_->Refresh();
    effectDialog_->show();
    effectDialog_->raise();
}
void EditorWindow::Export(bool video) {
    if (!exportDialog_)
        exportDialog_ = new ExportDialog(
            session_, language_, assets_, [this] { return viewport_->Options(); }, this);
    exportDialog_->SelectVideo(video);
    if (!testing_ && isVisible()) {
        exportDialog_->show();
        exportDialog_->raise();
    }
}
void EditorWindow::TranslateStandardDialogs() {
    language_.Activate();
}
void EditorWindow::Preferences() {
    if (!preferencesDialog_)
        preferencesDialog_ = new PreferencesDialog(
            language_, [this] { return ReadPreferences(); },
            [this](const PreferencesValues& values) { return ApplyPreferences(values); },
            [this] { OpenSettingsFolder(); }, this);
    preferencesDialog_->Reset();
    if (!testing_ && isVisible()) {
        preferencesDialog_->show();
        preferencesDialog_->raise();
        preferencesDialog_->activateWindow();
    }
}
PreferencesValues EditorWindow::ReadPreferences() const {
    PreferencesValues values;
    values.language = language_.Selection();
    const auto& display = session_.DisplayOptions();
    values.antialiasing = display.antialiasing;
    values.mipmaps = display.mipmaps;
    values.wireframe = display.wireframe;
    values.lowPower = lowPower_;
    values.rememberFolders = fileHistory_.enabled;
    return values;
}
bool EditorWindow::ApplyPreferences(const PreferencesValues& values) {
    lowPower_ = values.lowPower;
    idleRenderState_ = 1;
    if (auto* check = qobject_cast<QAbstractButton*>(Control(panel::kFrameVolumeCheckbox)))
        check->setChecked(lowPower_);
    session_.SetAntialiasing(values.antialiasing);
    session_.SetMipmaps(values.mipmaps);
    session_.SetWireframe(values.wireframe);
    fileHistory_.enabled = values.rememberFolders;
    SaveSettings();
    RefreshMenus();
    UpdateFrame();
    // Language goes last: SetLanguage retranslates and resets this dialog from
    // the live state, which now already contains the other applied values.
    return SetLanguage(values.language);
}
void EditorWindow::ApplyRenderPath(SceneRenderPath path) {
    SelectRenderPath(path, true);
}
void EditorWindow::SelectRenderPath(SceneRenderPath path, bool persist) {
    session_.SetRenderPath(path);
    if (persist)
        SaveSettings();
    RefreshMenus();
    UpdateFrame();
    if (velvet_) {
        UpdateVelvetRenderSheet();
        UpdateVelvetStats();
    }
}
SceneRenderPath EditorWindow::RequestedRenderPath() const {
    // Before the first prepared frame there is no viewport state yet; the
    // resolved session request (MDS_RENDER_PATH included) is the description.
    // Afterwards the viewport's recorded request is authoritative.
    if (viewport_ && viewport_->CurrentPathState().prepared)
        return viewport_->CurrentPathState().requested;
    return ray::ResolveSceneRenderPath(session_.DisplayOptions());
}
SceneRenderPath EditorWindow::EffectiveRenderPath() const {
    if (viewport_ && viewport_->CurrentPathState().prepared)
        return viewport_->CurrentPathState().active;
    return RequestedRenderPath();
}
QString EditorWindow::RenderPathFallbackReason() const {
    if (!viewport_)
        return {};
    const auto& state = viewport_->CurrentPathState();
    if (!state.prepared || state.active == state.requested)
        return {};
    const std::string& code = state.fallbackReason;
    if (code == "wireframe")
        return QStringLiteral("线框显示");
    if (code == "mme-effects")
        return QStringLiteral("MME 效果");
    if (code == "transparent-models")
        return QStringLiteral("半透明模型");
    if (code == "background-video")
        return QStringLiteral("背景视频");
    if (code == "background-picture")
        return QStringLiteral("背景图片");
    if (code == "ray-pipeline-unsupported")
        return QStringLiteral("当前图形后端不支持 Ray-MMD");
    if (code == "scene-materials-unsupported")
        return QStringLiteral("场景材质超出 Ray-MMD 支持范围");
    return code.empty() ? QStringLiteral("场景特性当前路径不支持") : QString::fromStdString(code);
}
void EditorWindow::ApplyBackend(rhi::Backend backend) {
    if (!viewport_ || !rhi::BackendAvailable(backend))
        return;
    if (viewport_->Options().backend == backend) {
        RefreshMenus();
        return;
    }
    auto options = viewport_->Options();
    options.backend = backend;
    options.surface.reset();
    CreateViewport(options);
    SaveSettings();
    RefreshMenus();
    Refresh();
}
void EditorWindow::ApplyHybridRtOptions(const HybridRtDisplayOptions& options) {
    session_.SetHybridRtOptions(options);
    if (options.overrideActive && options.enabled &&
        session_.DisplayOptions().renderPath != SceneRenderPath::RayDefault) {
        SelectRenderPath(SceneRenderPath::RayDefault);
        return;
    }
    SaveSettings();
    RefreshMenus();
    UpdateFrame();
}
void EditorWindow::ResetHybridRtOptions() {
    ApplyHybridRtOptions(HybridRtDisplayOptions{});
}
void EditorWindow::SetRayConfigPath(const QString& path) {
    session_.SetRayConfigPath(path.toStdString());
    SaveSettings();
    RefreshMenus();
    UpdateFrame();
}
void EditorWindow::ChooseRayConfig() {
    if (testing_)
        return;
    const auto current = QString::fromStdString(session_.DisplayOptions().rayConfigPath);
    const auto initial = current.isEmpty() ? QString() : QFileInfo(current).absolutePath();
    const auto path =
        QFileDialog::getOpenFileName(this, language_.Text("preferences.rayconfig.title"), initial,
                                     language_.Text("preferences.rayconfig.filter"));
    if (!path.isEmpty())
        SetRayConfigPath(QDir::toNativeSeparators(path));
}
void EditorWindow::OpenSettingsFolder() {
    if (!settings_)
        return;
    const auto folder = QFileInfo(settings_->path()).absolutePath();
    QDir().mkpath(folder);
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}
void EditorWindow::Texts() {
    setFont(EditorFont(language_.Code()));
    for (const int id :
         {panel::kCurrentFrameEdit, panel::kPreviousFrameButton, panel::kNextFrameButton,
          panel::kNextKeyframeButton, panel::kPreviousKeyframeButton, panel::kFirstFrameButton,
          panel::kLastFrameButton})
        if (auto* control = Control(id))
            control->setFont(FrameNavigationFont());
    for (const auto& pair : controls_)
        if (auto* button = qobject_cast<QAbstractButton*>(pair.second)) {
            button->setText(language_.Text(QString("control.%1").arg(pair.first)));
            button->setProperty("mmdAdaptiveCaption", language_.AdaptiveCaptions());
            button->setToolTip(language_.AdaptiveCaptions() ? button->text() : QString());
        }
}
void EditorWindow::RefreshFrameTimer() {
    const double requested = session_.Document().view.fpsLimit;
    const double rate =
        std::isfinite(requested) && requested >= 1 && requested <= 1000 ? requested : 60.;
    const auto interval = std::chrono::nanoseconds(qint64(1000000000. / rate));
    if (timer_.interval() != interval)
        timer_.setInterval(interval);
}
void EditorWindow::RequestViewRefresh() {
    // Keep the idle gate awake for the same reason a window message would, but
    // do not rebuild the editor UI or present synchronously from the input
    // event: the frame timer performs one readout refresh and one draw.
    idleRenderState_ = 1;
    viewRefreshPending_ = true;
}
void EditorWindow::RefreshViewReadouts() {
    // Camera manipulation (viewport orbit/pan/zoom) only changes these seven
    // readouts.  Updating them directly avoids the combo/menu/timeline/layout
    // work in RefreshWidgets(), which used to run on every mouse move.
    if (session_.Selected().model != 255)
        return;
    const auto camera = session_.Runtime().Session()->Pose().camera;
    const auto readout = [&](int id, float value, bool angle = false) {
        if (auto* field = qobject_cast<QLineEdit*>(Control(id)); field && !field->hasFocus())
            field->setText(QString::asprintf(angle ? "%1.1f" : "%1.2f", double(value)));
    };
    const int pos[]{kReadoutPosXEdit, kReadoutPosYEdit, kReadoutPosZEdit};
    const int rot[]{kReadoutRotXEdit, kReadoutRotYEdit, kReadoutRotZEdit};
    for (int i = 0; i < 3; ++i) {
        readout(pos[i],
                i == 2 && camera.parentModel >= 0 ? -camera.position[i] : camera.position[i]);
        float degrees = float(camera.rotation[i] / (i == 0 ? -3.141592f : 3.141592f)) * 180.f;
        if (i == 0 && std::abs(degrees) < 1e-7f)
            degrees = 0;
        readout(rot[i], degrees, true);
    }
    float displayedDistance = camera.parentModel < 0 ? -camera.distance : 0;
    if (std::abs(displayedDistance) < 1e-7f)
        displayedDistance = 0;
    readout(kReadoutDistEdit, displayedDistance);
}
void EditorWindow::EnsureViewportWindowShown() {
    // W591: the embedded viewport QWindow can be left hidden while its
    // container widget (editor.viewportContainer) is still visible — observed
    // on Android after a modal dialog closed or after BACK with the viewport
    // focused (the platform surface is destroyed and the pipeline closes, so
    // the stage turns black and stays black through ShowEntry/ShowStage).
    // Nothing in the editor hides that window on purpose, so re-show it while
    // the container is visible; the next frame rebuilds the surface.
    if (!viewport_ || !viewportContainer_ || !viewportContainer_->isVisible())
        return;
    if (viewport_->isVisible())
        return;
    viewport_->show();
    viewport_->raise();
}
void EditorWindow::Refresh() {
    EnsureViewportWindowShown();
    RefreshWidgets(true);
    if (velvet_) {
        // W-429: the project capsule shows the real project name ("未命名工程"
        // for an unnamed session) instead of a hardcoded placeholder.
        const QString projectPath = Path(session_.Path());
        velvet_->SetProjectLabel(projectPath.isEmpty() ? QStringLiteral("未命名工程")
                                                       : QFileInfo(projectPath).fileName());
        velvet_->SetProjectDirty(session_.Dirty());
    }
}
void EditorWindow::RefreshWidgets(bool updateLayout) {
    viewRefreshPending_ = false;
    idleRenderState_ = 1;
    refreshing_ = true;
    RefreshFrameTimer();
    if (!session_.Playing() && (!audio_.Previewing() || audio_.Path() != session_.Assets().wave ||
                                !session_.Document().wave.enabled))
        audio_.Stop();
    const auto& doc = session_.Document();
    if (physicsDialog_ && !physicsDialog_->Valid())
        physicsDialog_->Invalidate();
    if (englishDialog_ && !englishDialog_->Valid())
        englishDialog_->Invalidate();
    if (edgeDialog_) {
        const auto slot = session_.Selected().model;
        const auto resource = session_.Runtime().Resource(slot);
        if (slot == 255 || !resource)
            edgeDialog_->close();
        else if (slot != edgeModel_ || resource != edgeResource_.lock()) {
            // Native model-combo refresh replaces pending text for the new
            // model. Camera mode destroys this modeless window instead.
            for (const auto& model : doc.models)
                if (model.slot == slot)
                    edgeDialog_->Reset(model.edgeScale);
            edgeModel_ = slot;
            edgeResource_ = resource;
        }
    }
    if (gravityDialog_ && gravityEpoch_ != session_.GravityEpoch()) {
        gravityDialog_->Mirror([this] { return session_.Runtime().Session()->Pose().gravity; });
        gravityEpoch_ = session_.GravityEpoch();
    }
    const QString fileLabel =
        (session_.Path().empty() ? QString("untitled.pmm") : Path(session_.Path().filename())) +
        (session_.Dirty() ? " *" : "");
    setWindowTitle(velvet_ ? QStringLiteral("MikuDanceStudio-NG · Velvet Stage - ") + fileLabel
                           : language_.Text("app.title") + " - " + fileLabel);
    const auto edit = [&](int id, auto value) {
        if (auto* e = qobject_cast<QLineEdit*>(Control(id)))
            if (!e->hasFocus())
                e->setText(QString::number(value));
    };
    const auto check = [&](int id, bool value) {
        if (auto* c = qobject_cast<QAbstractButton*>(Control(id)))
            c->setChecked(value);
    };
    Control(kUndoButton)->setEnabled(session_.CanUndo());
    Control(kRedoButton)->setEnabled(session_.CanRedo());
    Control(kCopyFramesButton)->setEnabled(!session_.Playing());
    Control(kPasteButton)->setEnabled(session_.CanPasteFrames());
    Control(kReversePasteButton)->setEnabled(session_.CanPasteFrames(true));
    actions_["undo"]->setEnabled(session_.CanUndo());
    actions_["redo"]->setEnabled(session_.CanRedo());
    const bool posePaste = session_.Selected().model != 255 && session_.HasBonePoseClipboard();
    Control(kBonePasteButton)->setEnabled(posePaste);
    Control(kBoneReversePasteButton)->setEnabled(posePaste);
    edit(kCurrentFrameEdit, doc.timeline.currentFrame);
    edit(kGotoFrameEdit, doc.timeline.currentFrame);
    edit(kPlayStartFrameEdit, doc.timeline.playStartFrame);
    edit(kPlayStopFrameEdit, doc.timeline.playStopFrame);
    check(kPlaybackLoopCheckbox, doc.timeline.playbackLoop);
    check(kPlaybackReturnCheckbox, doc.timeline.returnToStart);
    check(kPhysicsFrameCheckbox, session_.AutoInterpolation());
    check(kPhysicsCheckbox, session_.RegistrationPhysics());
    check(kPlaybackFromCurrentCheckbox, doc.timeline.startAtCurrent);
    Control(kPlayButton)->setEnabled(!(physicsDialog_ && physicsDialog_->Active()));
    if (auto* b = qobject_cast<QAbstractButton*>(Control(kPlayButton)))
        b->setText(language_.Text(session_.Playing() ? "stop" : "control.408"));
    auto* models = qobject_cast<QComboBox*>(Control(kMainComboModel));
    SyncComboItems(models, [&](auto add) {
        add(language_.Text("camera_mode"), 255);
        for (auto slot : format::PmmModelOrder(doc, format::ModelOrderKind::Draw))
            add(ModelLabel(slot), slot);
    });
    models->setCurrentIndex(models->findData(session_.Selected().model));
    const auto camera = session_.Runtime().Session()->Pose().camera;
    edit(kFovEdit, camera.fov);
    check(kPerspectiveCheckbox, !camera.perspective);
    if (auto* s = qobject_cast<QSlider*>(Control(kFovSlider))) {
        s->setRange(1, 125);
        s->setValue(int(camera.fov));
    }
    const int pos[]{kReadoutPosXEdit, kReadoutPosYEdit, kReadoutPosZEdit};
    const int rot[]{kReadoutRotXEdit, kReadoutRotYEdit, kReadoutRotZEdit};
    const auto readout = [&](int id, float value, bool angle = false) {
        if (auto* field = qobject_cast<QLineEdit*>(Control(id)); field && !field->hasFocus())
            field->setText(QString::asprintf(angle ? "%1.1f" : "%1.2f", double(value)));
    };
    for (int i = 0; i < 3; ++i) {
        readout(pos[i],
                i == 2 && camera.parentModel >= 0 ? -camera.position[i] : camera.position[i]);
        float degrees = float(camera.rotation[i] / (i == 0 ? -3.141592f : 3.141592f)) * 180.f;
        if (i == 0 && std::abs(degrees) < 1e-7f)
            degrees = 0;
        readout(rot[i], degrees, true);
    }
    float displayedDistance = camera.parentModel < 0 ? -camera.distance : 0;
    if (std::abs(displayedDistance) < 1e-7f)
        displayedDistance = 0;
    readout(kReadoutDistEdit, displayedDistance);
    if (session_.Selected().model != 255)
        for (int id = kReadoutPosXEdit; id <= kReadoutDistEdit; ++id)
            if (auto* e = qobject_cast<QLineEdit*>(Control(id)); e && !e->hasFocus())
                e->setText("-----");
    for (const auto& m : doc.models)
        if (m.slot == session_.Selected().model) {
            check(kModelVisibleCheckbox, m.selection.loadComplete);
            check(kShadowCheckbox, m.toonFlag != 0);
            check(kAddBlendCheckbox, m.postLoadFlag != 0);
            for (int panel = 0; panel < 4; ++panel) {
                const int combos[]{kMorphCombo0, kMorphCombo1, kMorphCombo2, kMorphCombo3};
                const int edits[]{kMorphEdit0, kMorphEdit1, kMorphEdit2, kMorphEdit3};
                const int sliders[]{kMorphSlider0, kMorphSlider1, kMorphSlider2, kMorphSlider3};
                auto* c = qobject_cast<QComboBox*>(Control(combos[panel]));
                const auto old = c->currentData();
                const auto resource = session_.Runtime().Resource(m.slot);
                SyncComboItems(c, [&](auto add) {
                    for (std::size_t i = 0; i < resource->Document().morphs.size(); ++i)
                        if (resource->Document().morphs[i].header.panel == panel + 1) {
                            int channel;
                            std::string reason;
                            if (session_.Runtime().ResourceMorphIndex(m.slot, int(i), channel,
                                                                      reason))
                                add(ModelTrackLabel(session_, m.slot, unsigned(i), true,
                                                    language_.EnglishLayout()),
                                    unsigned(channel));
                        }
                });
                int index = c->findData(old);
                c->setCurrentIndex(index < 0 ? 0 : index);
                const auto morph = c->currentData().toUInt();
                const float value = c->count() ? m.morphPose.at(morph) : 0;
                edit(edits[panel], value);
                static_cast<QSlider*>(Control(sliders[panel]))->setValue(qRound(value * 100));
            }
            if (session_.ActiveBone() >= 0 &&
                std::size_t(session_.ActiveBone()) < m.bonePose.size()) {
                const auto& p = m.bonePose[std::size_t(session_.ActiveBone())];
                const auto degrees = BoneRotationDegrees(
                    {p.components[3], p.components[4], p.components[5], p.components[6]});
                for (int i = 0; i < 3; ++i)
                    readout(pos[i], p.components[i]);
                for (int i = 0; i < 3; ++i)
                    readout(rot[i], std::abs(degrees[i]) < 1e-7f ? 0 : degrees[i], true);
            }
        }
    RefreshMenus();
    auto* accessories = qobject_cast<QComboBox*>(Control(kAccessoryCombo));
    SyncComboItems(accessories, [&](auto add) {
        for (const auto& a : format::PmmAccessoryOrder(doc)) {
            std::vector<char> name(a.name.begin(), std::find(a.name.begin(), a.name.end(), 0));
            add(Name(name), a.slot);
        }
    });
    if (session_.Selected().accessory == 255 && !doc.accessories.empty())
        session_.Selected().accessory = doc.accessories[0].slot;
    accessories->setCurrentIndex(accessories->findData(session_.Selected().accessory));
    RefreshPanels();
    RefreshScopes();
    if (updateLayout)
        timeline_->Refresh();
    else
        timeline_->update();
    auto* curves = static_cast<QComboBox*>(Control(kInterpCurveCombo));
    const unsigned curveCount = session_.Selected().model == 255 ? 6 : 4;
    const int curveChannel = curves->count() == int(curveCount + 1) ? curves->currentIndex() : 3;
    SyncComboItems(curves, [&](auto add) {
        for (unsigned i = 0; i < curveCount; ++i)
            add(language_.Text(QString("interpolation.%1").arg(i)));
        add(language_.Text("interpolation.all"));
    });
    curves->setCurrentIndex(curveChannel);
    interpolation_->SetChannel(unsigned(curveChannel));
    const auto selectedCurves = session_.Interpolation(unsigned(curveChannel));
    Control(kCurveCopyButton)->setEnabled(selectedCurves.canCopy);
    Control(kCurvePasteButton)
        ->setEnabled(selectedCurves.found && session_.HasInterpolationClipboard() &&
                     !session_.Playing());
    Control(kCurveLinearButton)->setEnabled(selectedCurves.found && !session_.Playing());
    auto* hs = qobject_cast<QScrollBar*>(Control(kTimelineHScroll));
    hs->setRange(0, std::max(doc.appearance.maxFrame, doc.timeline.currentFrame) + 100);
    hs->setPageStep(std::max(1, (side_ - 100) / 13));
    auto* vs = qobject_cast<QScrollBar*>(Control(kTimelineVScroll));
    vs->setRange(0, std::max(0, timeline_->RowCount() - 1));
    if (updateLayout)
        Layout();
    if (velvet_) {
        velvet_->NotifyModelSelected(session_.Selected().model != 255);
        if (session_.Selected().model != velvetModelRectSlot_) {
            velvetModelRectSlot_ = session_.Selected().model;
            UpdateVelvetModelRect();
        }
    }
    refreshing_ = false;
    UpdateFrame();
}
void EditorWindow::UpdateFrame() {
    if (!testing_ && !windowTransition_) {
        std::string reason;
        if (!viewport_->QueueFrame(reason)) {
            lastError_ = QString::fromStdString(reason);
            statusBar()->showMessage(lastError_);
            statusBar()->show();
        } else if (auto* bar = findChild<QStatusBar*>(); bar && !mediaInterrupted_) {
            bar->clearMessage();
            bar->hide();
        }
        RefreshMenus();
    }
}
bool EditorWindow::SeekFrame(unsigned frame, std::string& reason) {
    if (!session_.Seek(frame, reason))
        return false;
    if (!session_.Playing() && session_.FrameAudioPreview() && !session_.PlaybackAudioDisabled() &&
        session_.Document().wave.enabled && !session_.Assets().wave.empty()) {
        if (audio_.Path() != session_.Assets().wave && !audio_.Load(session_.Assets().wave, reason))
            return false;
        return audio_.PreviewFrame(frame, reason);
    }
    return true;
}

}
