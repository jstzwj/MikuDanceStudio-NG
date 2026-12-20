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
#include <QTranslator>
#include <QUrl>
#include <QPointF>
#include <map>
class QTimer;
namespace mikudancestudio::qt {
namespace velvet {
class VelvetShell;
}
struct ExportTask;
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
    float FrameLimit() const { return session_.Document().view.fpsLimit; }
    bool LowPower() const { return lowPower_; }
    bool SetLanguage(const QString&);
    QString CurrentLanguage() const { return language_.Code(); }
    QString LanguageSelection() const { return language_.Selection(); }
    bool Open(const std::filesystem::path&);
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
    void ChooseRayConfig();
    void SetRayConfigPath(const QString&);
    void OpenSettingsFolder();
    void Effects();
    void Export(bool video);
    std::filesystem::path assets_;
    std::optional<EditorSettingsStore> settings_;
    QWidget* canvas_ = nullptr;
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
    bool StartPlaybackAudio(bool reopen, std::string&);
    void StopForMediaFailure(const std::string&);
    bool ConfirmUnsaved();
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
