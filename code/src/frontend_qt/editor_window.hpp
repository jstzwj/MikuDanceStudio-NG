#pragma once
#include "timeline.hpp"
#include "interpolation.hpp"
#include "viewport.hpp"
#include "audio.hpp"
#include "file_dialog_history.hpp"
#include "editor_settings.hpp"
#include "preferences_dialog.hpp"
#include "mikudancestudio/mmd_editor_layout.hpp"
#include <QMainWindow>
#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QChronoTimer>
#include <QAction>
#include <QPointer>
#include <QStringList>
#include <QTranslator>
#include <QUrl>
#include <QPointF>
#include <functional>
#include <map>
class QTimer;
namespace mikudancestudio::qt {
namespace velvet {
class VelvetShell;
}
struct ExportTask;
// W-29: structured outcome of opening a project without UI dialogs. The Velvet
// stage consumes it to paint its own After-Dark error modal; the classic
// EditorWindow::Open keeps its original raw-reason QMessageBox behavior.
enum class OpenFailure {
    None,
    NotFound,
    NoPermission,
    InvalidProject,
    MissingModel,
    MissingAccessory,
    AccessoryLoadFailed,
    InvalidMediaPath,
    PictureFailed,
    Other,
};
struct OpenProjectResult {
    bool ok = false;
    OpenFailure error = OpenFailure::None;
    QString path;
    QString fileName;
    QString category;
    QString reason;
    // Full mapped sentence including the "无法打开工程：" lead (product
    // OPEN_PMM_UX v1.1 §4.2); reasonText is the same text without that lead.
    QString message;
    QString reasonText;
    // Resource path / raw internal reason for diagnostics or an optional
    // details area; never the primary user-facing text.
    QString detail;
    int slot = -1;
};
// AUD-06 (Chief W372/W373): an unfinished first run returns to the Velvet
// entry page even when the stored uiMode is classic; the forced visit must not
// overwrite the stored uiMode. Platform check (Android) lives at the call site.
inline bool VelvetStartupForcesEntry(bool firstRunSeen, bool hasProject, const QString& uiMode) {
    return !firstRunSeen && !hasProject && uiMode != QStringLiteral("velvet");
}
// Pure mapping of an EditorSession::Open failure reason (or of a path that
// failed precheck) to the structured result above.
OpenProjectResult MapOpenProjectFailure(const std::filesystem::path& path,
                                        const std::string& reason);
// One Velvet export request. Range/resolution come from the panel; the request
// is also the seam used by the offscreen export test.
struct VelvetExportRequest {
    std::filesystem::path destination;
    int format = 0; // 0 = PNG sequence, 1 = MP4
    unsigned first = 0, last = 0, width = 640, height = 480;
    unsigned rateNumerator = 30, rateDenominator = 1;
};
class EdgeThicknessDialog;
class GroundShadowDialog;
class GravityDialog;
class EnglishNameDialog;
class ModelPhysicsDialog;
class EffectDialog;
class ExportDialog;
class MobileEditor;
class AndroidBackController;
class EditorWindow final : public QMainWindow {
public:
    explicit EditorWindow(std::filesystem::path assets, bool testing = false,
                          std::unique_ptr<AudioOutput> audio = {},
                          std::optional<EditorSettingsStore> settings = {});
    ~EditorWindow() override;
    editor::EditorSession& Session() { return session_; }
    QWidget* Control(int id) const;
    Timeline* TimelineWidget() const { return timeline_; }
    Interpolation* InterpolationWidget() const { return interpolation_; }
    Viewport* RenderWindow() const { return viewport_; }
    QWidget* SeparateWindow() const { return separate_; }
    bool FullScreenViewport() const { return fullScreen_; }
    // W402 (Android): hand the viewport back to the classic canvas. Rebuilds the
    // viewport QWindow + container on canvas_ instead of reparenting the native
    // container that lived in the Velvet shell (reparenting a native
    // QWindowContainer into the non-native classic canvas makes Qt convert the
    // whole classic widget tree to native windows on Android, leaving the
    // classic shell black). Call from DisableVelvetUi before deleting velvet_.
    void ReattachViewportForClassic();
    float FrameLimit() const { return session_.Document().view.fpsLimit; }
    bool LowPower() const { return lowPower_; }
    bool SetLanguage(const QString&);
    QString CurrentLanguage() const { return language_.Code(); }
    QString LanguageSelection() const { return language_.Selection(); }
    bool Open(const std::filesystem::path&);
    // W-29/W317: stops playback, audio output/frame preview, drops viewport
    // touch/drag/box input bound to the old project and clears the Velvet
    // frame-preview timing window before a project switch. Playback stays
    // stopped even if the following open fails; document/dirty state is untouched.
    // Safe to call repeatedly; the UI calls it only after the user confirmed the
    // switch (a cancel before that must not touch playback).
    void StopPlaybackForProjectOpen();
    // W-29/W317: silent, structured open used by Velvet. Call it only after the
    // user's final confirmation (unsaved prompt/file choice); it is synchronous.
    // Stops playback/audio/preview and old viewport input first, then prechecks
    // the path and calls EditorSession::Open. Never shows a QMessageBox. On
    // failure the current project (dirty content, undo stack, recent project)
    // is preserved and playback stays stopped. Refuses while a Velvet export is
    // running (category "export-running") so its destination/status cannot cross
    // projects. On success it applies Open()'s state updates, resets the Velvet
    // model-rect cache and clears the previous project's export destination.
    OpenProjectResult OpenProjectStructured(const std::filesystem::path&);
    // W372 (Android): system SAF directory picker -> Java DocumentsContract /
    // ContentResolver copy into the app-private workspace. Returns the imported
    // workspace directory; empty when cancelled (error cleared) or failed
    // (error is a human-readable message). Never reads content:// with Qt.
    QString ImportAndroidWorkspaceFolder(QString* error = nullptr);
    // .pmm files inside the private workspace (newest first; empty if none).
    QStringList WorkspaceProjects() const;
    // .pmd/.pmx files inside the private workspace.
    QStringList WorkspaceModels() const;
    // Opens a workspace .pmm through the W-29 structured path (no QMessageBox).
    OpenProjectResult OpenWorkspaceProject(const QString& path);
    bool Save(const std::filesystem::path&);
    // Velvet Stage takeover: reparents the live viewport under the new shell.
    // `firstRun` shows the entry screen + tutorial; otherwise the stage is
    // shown directly (the classic window layout is never touched).
    void EnableVelvetUi();
    void DisableVelvetUi();
    bool VelvetActive() const { return velvet_ != nullptr; }
    // ui.mode (classic/velvet) persists in editor settings; an explicit --ui on
    // the command line outranks the saved value.
    void ApplyStartupUiMode(bool explicitUi, const QString& requested);
    QString UiMode() const { return uiMode_; }
    velvet::VelvetShell* VelvetUi() const { return velvet_; }
    int VelvetDock() const { return velvetDock_; }
    void VelvetDockCommand(int index);
    void ShowVelvetMenu();
    void ShowCommandPalette();
    void VelvetImportModel();
    // Local import: PMM opens as a project, PMD/PMX import as a model.
    bool ImportLocalPath(const QString& path, QString* error = nullptr);
    // File-dialog filter shared by local import (models + projects).
    static QString LocalImportFilter();
    void VelvetOpenProject();
    // W-429 (W-29): opens a chosen .pmm through the Velvet flow (unsaved
    // prompt, structured open, After-Dark error modal with choose another /
    // retry / cancel, success toast). Returns true when the project opened.
    bool VelvetOpenProjectPath(const QString& path, QString* error = nullptr);
    // W-429 (W-29): Android SAF workspace import, then list the imported
    // workspace's .pmm files through the file chooser and open the pick.
    void VelvetImportWorkspace();
    // W-429 (W-29): minimal project menu (only the "打开工程…" row).
    void ShowVelvetProjectMenu();
    // W-429 (S3b): silent save used by the Velvet unsaved prompt. Returns false
    // with error empty when the save dialog was cancelled.
    bool SaveForProjectOpen(QString* error = nullptr);
    // W-429 test seams: production leaves these empty. When set, the Velvet
    // project flow asks these instead of the real After-Dark modal / file
    // chooser (tests must not rely on the testing_ bypass).
    using VelvetModalResponder =
        std::function<int(const QString& title, const QString& message, const QString& detail,
                          const QString& inlineError, const QStringList& actionLabels)>;
    using VelvetFileChooser =
        std::function<QString(bool save, const QString& title, const QString& filter)>;
    void SetVelvetModalResponder(VelvetModalResponder responder);
    void SetVelvetFileChooser(VelvetFileChooser chooser);
    // W-474 (W477) test seam: when set, ShowVelvetMenu asks the responder for
    // the chosen index given the visible item labels instead of opening the
    // real AfterDarkMenu popup. Production leaves it empty.
    using VelvetMenuResponder = std::function<int(const QStringList& labels)>;
    void SetVelvetMenuResponder(VelvetMenuResponder responder);
    // Writes the render-path choice into the session, refreshes every UI
    // surface (menus, HUD, render sheet) and optionally persists it. CLI and
    // MDS_RENDER_PATH overrides call this with persist=false.
    void SelectRenderPath(SceneRenderPath path, bool persist = true);
    // The path the UI should describe: the resolved request (env override
    // included) once a frame has been prepared, otherwise the session choice.
    SceneRenderPath RequestedRenderPath() const;
    // The path the last prepared frame actually ran (`Viewport::CurrentPathState().active`);
    // before the first prepared frame it falls back to the resolved request.
    SceneRenderPath EffectiveRenderPath() const;
    // Optional fallback reason for the last prepared frame (empty when none).
    QString RenderPathFallbackReason() const;
    // Selects the model whose projected skeleton bounds contain the click.
    bool PickModelAt(const QPointF& viewportPosition);
    // P0-9: real frame statistics into the HUD and the render sheet.
    void UpdateVelvetStats();
    // P0-11/P0-10: path availability and live export settings for the sheet.
    void UpdateVelvetRenderSheet();
    // P0-10: real background export with progress, cancel and failure reasons.
    bool StartVelvetExport(const VelvetExportRequest& request, QString* error = nullptr);
    void CancelVelvetExport();
    void PollVelvetExport();
    bool VelvetExportRunning() const;
    bool VelvetExportSucceeded() const { return velvetExportOk_; }
    QString VelvetExportStatus() const { return velvetExportStatus_; }
    void VelvetChooseExportDestination();
    void Dispatch(int id);
    void Refresh();
    // W591: restore the embedded viewport QWindow when its container widget is
    // still visible but the window itself was hidden (Android BACK/focus path).
    void EnsureViewportWindowShown();
    void Tick(double elapsedSeconds);
    QString LastError() const { return lastError_; }

protected:
    void resizeEvent(QResizeEvent*) override;
    void closeEvent(QCloseEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

private:
    editor::EditorSession session_;
    Language language_;
    void TranslateStandardDialogs();
    void SaveSettings();
    void Preferences();
    PreferencesValues ReadPreferences() const;
    bool ApplyPreferences(const PreferencesValues&);
    void ApplyRenderPath(SceneRenderPath);
    QSize classicWindowSize_{1024, 768};
    QSize classicMinSize_{640, 480};
    bool classicWindowSaved_ = false;
    QSize velvetSize_{-1, -1};
    void ApplyBackend(rhi::Backend);
    void ApplyHybridRtOptions(const HybridRtDisplayOptions&);
    void ResetHybridRtOptions();
    void ChooseRayConfig();
    void SetRayConfigPath(const QString&);
    void OpenSettingsFolder();
    void Effects();
    void Export(bool video);
    std::filesystem::path assets_;
    std::optional<EditorSettingsStore> settings_;
    QWidget* canvas_ = nullptr;
    // W650: persistent qApp filter that guards the Android Key_Back KeyRelease
    // default close and performs the root BACK action (lives with the window).
    AndroidBackController* backController_ = nullptr;
    Timeline* timeline_ = nullptr;
    Interpolation* interpolation_ = nullptr;
    Viewport* viewport_ = nullptr;
    QWidget* viewportContainer_ = nullptr;
    velvet::VelvetShell* velvet_ = nullptr;
    QTimer* velvetRectTimer_ = nullptr;
    int velvetDock_ = -1;
    QString classicTitle_;
    bool firstRunSeen_ = false;
    QString recentProject_;
    QString uiMode_ = QStringLiteral("classic");
    // AUD-06: the uiMode that is persisted. An unremembered entry-screen
    // choice changes uiMode_ for this session only and never overwrites this.
    QString storedUiMode_ = QStringLiteral("classic");
    std::uint8_t velvetModelRectSlot_ = 254;
    std::unique_ptr<ExportTask> velvetExport_;
    QTimer* velvetExportTimer_ = nullptr;
    QElapsedTimer velvetStatsClock_;
    qint64 velvetLastStatsMs_ = 0;
    std::uint64_t velvetLastSubmissions_ = 0;
    double velvetFrameMs_[240]{};
    int velvetFrameIndex_ = 0, velvetFrameCount_ = 0;
    bool velvetExportOk_ = false;
    QString velvetExportStatus_;
    QWidget* separate_ = nullptr;
    MobileEditor* mobile_ = nullptr;
    QPointer<EdgeThicknessDialog> edgeDialog_;
    QPointer<GroundShadowDialog> groundShadowDialog_;
    QPointer<GravityDialog> gravityDialog_;
    QPointer<EnglishNameDialog> englishDialog_;
    QPointer<ModelPhysicsDialog> physicsDialog_;
    QPointer<PreferencesDialog> preferencesDialog_;
    QPointer<EffectDialog> effectDialog_;
    QPointer<ExportDialog> exportDialog_;
    int presentationPauses_ = 0;
    std::uint64_t gravityEpoch_ = 0;
    std::uint8_t edgeModel_ = 255;
    std::weak_ptr<const runtime::ModelResource> edgeResource_;
    QByteArray separateGeometry_;
    QSize separateSize_{800, 657};
    int dockedSidebarWidth_ = 250;
    bool separateOnTop_ = false;
    bool fullScreen_ = false, restoreSeparate_ = false;
    bool classicViewportRebuild_ = false;
    QByteArray normalGeometry_;
    QSize normalSize_;
    Qt::WindowStates normalWindowState_;
    int normalSidebarWidth_ = 250;
    std::map<int, QWidget*> controls_;
    std::map<QString, QAction*> actions_;
    std::map<int, QAction*> menuActions_;
    ui::EditorLayoutOptions layout_;
    QChronoTimer timer_;
    QFile frameTimings_;
    qint64 lastPresentNs_ = 0;
    void RecordFrameTimings(double intervalMs, double updateMs, double tickMs,
                            const CpuSimulationTimings&, bool playing);
    QElapsedTimer clock_;
    bool testing_ = false, refreshing_ = false;
    bool velvetProjectBusy_ = false;
    bool skipPersistOnce_ = false;
    // W-469: single active Velvet shell menu + short close-through debounce.
    bool velvetMenuOpen_ = false;
    qint64 velvetMenuClosedAtMs_ = 0;
    bool lowPower_ = false;
    FileDialogHistory fileHistory_;
    std::uint32_t idleRenderState_ = 1;
    bool windowTransition_ = false;
    int side_ = 250;
    int sidebarClientWidth_ = 0, sidebarStoredWidth_ = 250;
    float sidebarRatio_ = 0;
    bool sidebarDragging_ = false;
    QCursor sidebarCursor_;
    int frameNormalization_ = 100;
    std::map<std::uint8_t, int> scopeSelections_;
    std::map<std::uint8_t, std::weak_ptr<const runtime::ModelResource>> scopeResources_;
    std::uint8_t accessoryScopeModel_ = 255;
    std::weak_ptr<const runtime::ModelResource> accessoryScopeResource_;
    std::vector<editor::KeyScope> scopes_;
    QString lastError_;
    AudioTransport audio_;
    bool mediaInterrupted_ = false;
    void Layout();
    void FinishSidebarDrag();
    void BuildMenus();
    void RetranslateMenus();
    void RefreshMenus();
    void RefreshFrameTimer();
    void RefreshWidgets(bool updateLayout);
    void MenuCommand(int);
    void Texts();
    void EditField(int);
    void Slider(int, int);
    void Combo(int, int);
    void RefreshPanels();
    void RefreshScopes();
    bool PanelCommand(int);
    bool PanelEdit(int, double);
    bool PanelSlider(int, int);
    bool PanelCombo(int, int);
    void FileAction(const QString&, const QString& inputPath = {});
    void LoadLipSync(const QString& path);
    void DropFiles(const QList<QUrl>&);
    QString ChooseFile(FileKind, bool save, const QString& title, const QString& filter,
                       const QString& suggestedName = {}, bool confirmOverwrite = true);
    void Numeric();
    void ScreenSize();
    void EdgeThickness();
    void EnglishNames();
    void ModelPhysics();
    void ToonTextures();
    void GroundShadowColor();
    void CenterBias();
    void OutlineColor();
    void GravitySettings();
    void MorphScale();
    void ShiftMouthFrames();
    void RegisterBlinks();
    void MorphOverflow(unsigned failedKeys);
    void KeyOverflow(unsigned failedKeys, unsigned capacity, bool model);
    bool PasteKeys(bool mirrored, bool selectedTrack, std::string&);
    void CameraScale();
    void BoneScale();
    void PhysicsKeys();
    void ModelOrder(bool calculation);
    void AccessoryOrder();
    QString ModelLabel(std::uint8_t) const;
    bool Result(bool, const std::string&);
    void CompleteProjectOpen(const std::filesystem::path&);
    bool StartPlaybackAudio(bool reopen, std::string&);
    void StopForMediaFailure(const std::string&);
    bool ConfirmUnsaved();
    bool VelvetConfirmUnsavedForOpen(const QString& targetName);
    QString VelvetChooseProjectFile(bool save, const QString& title, const QString& filter);
    void VelvetNotifyProjectOpened(const OpenProjectResult& result);
    void CreateViewport(const rhi::BackendOptions&);
    void SetSeparateWindow(bool enabled);
    void ToggleSeparateOnTop();
    void SetFullScreenViewport(bool enabled);
    void UpdateFrame();
    void UpdateVelvetModelRect();
    void RequestVelvetModelRect();
    void StartVelvetExportFromSheet();
    // Camera-only input (viewport drag/wheel) marks the readouts dirty and lets
    // the frame timer refresh them once per frame.  The full Refresh() path is
    // reserved for structural changes.
    void RequestViewRefresh();
    void RefreshViewReadouts();
    bool viewRefreshPending_ = false;
    bool SeekFrame(unsigned, std::string&);
};
std::filesystem::path Path(const QString&);
QString Path(const std::filesystem::path&);
}
