#pragma once
// Velvet Stage widgets, first Qt landing of the web prototype.
//
// Every overlay that sits above the live viewport must decide one of two
// things explicitly:
//   * it is fully interactive (entry screen, sheets), and therefore covers the
//     whole window;
//   * it is a HUD, and therefore must not block the viewport.
//
// The viewport is a native child QWindow container: a Qt sibling overlay cannot
// blend per-pixel above it and a 1-bit window mask (setMask) stair-steps every
// rounded corner at fractional DPI.  Once a native host is attached, the
// partial overlays (ChromeOverlay / CoachOverlay / PerfHud) therefore become
// top-level translucent tool windows owned by the editor: rounded shapes are
// painted with an alpha channel and transparent pixels pass pointer input to
// the viewport underneath.  `AcceptsPointer()` exposes the same routing rule
// for tests and for platforms without layered hit testing.
#include "velvet_style.hpp"
#include <QDialog>
#include <QPixmap>
#include <QPushButton>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>
#include <functional>

class QLineEdit;
class QCheckBox;
class QLabel;

namespace mikudancestudio::qt::velvet {

// TABLET_SPEC v1.2 §6.1 dual-tier hit targets. The pointer tier keeps desktop
// sizes while guaranteeing >= 32 logical px; the touch tier guarantees >= 44
// (main action >= 48) with an 8px gap between distinct targets. The tier is a
// property of the hit layer only: visuals and layout never change with it.
enum class HitTier {
    Pointer,
    Touch
};

// W-578 hero <-> right panel transition band, revision v1.2 (W787):
// HERO_FADE_TRANSITION_SPEC_v1.2.md. Wide (two-column) entry only.
// x0 = max(hero.x + 0.62W, copyLeft - 2 * oldBandWidth) keeps the face core
// (x20-60%W) untouched; the Ink fade rises (smoothstep^2) to full Ink at
// hero.right and falls (C1 trapezoid ease) to 0 at copyLeft.
// `xPeak` is hero.x + hero.width.
struct HeroFadeGeometry {
    qreal x0 = 0.0;
    qreal xPeak = 0.0;
    qreal xEnd = 0.0;
    qreal peakAlpha = 1.0;
};
HeroFadeGeometry ComputeHeroFadeGeometry(const QRectF& hero, qreal copyLeft);
// Ink alpha in [0, 1] at x. 0 outside (x0, xEnd); rise smoothstep^2, fall a
// C1 trapezoid-velocity ease (v1.2).
qreal HeroFadeAlpha(qreal x, const HeroFadeGeometry& geometry);

class StartScreen final : public QWidget {
public:
    explicit StartScreen(QWidget* parent = nullptr);
    // "继续上次" is disabled until a recent project exists. The label carries
    // the project name so the entry screen never lies about having one.
    void SetResumeAvailable(bool available, const QString& label = {});
    bool ResumeAvailable() const { return resumeAvailable_; }
    // Static hero bitmap (After-Dark entry page). A missing file or a broken
    // image hides the hero and keeps the painted background; layout never moves.
    void SetHeroImage(const QString& path);
    bool HeroAvailable() const { return !hero_.isNull(); }
    // W-578 band switch. Production keeps the band on; the wide before/after
    // pixel evidence and tests use this to render the same widget without it.
    void SetHeroFadeEnabled(bool enabled);
    bool HeroFadeEnabled() const { return heroFadeEnabled_; }
    // Interface selection card: 0 = 舞台界面 (stage), 1 = 经典界面 (classic).
    void SetInterfaceChoice(int choice);
    int InterfaceChoice() const { return choice_; }
    bool RememberChoice() const { return rememberChoice_; }
    void SetRememberChoice(bool remember);
    void SetImportWorkspaceVisible(bool visible);
    // Geometry shared by painting and hit testing.
    QRectF StageCardRect() const { return stageCard_; }
    QRectF ClassicCardRect() const { return classicCard_; }
    QRectF OpenProjectRect() const { return openRect_; }
    QRectF RememberRect() const { return rememberRect_; }
    QRectF PrimaryRect() const { return primaryRect_; }
    QRectF SecondaryRect() const { return secondaryRect_; }
    QRectF TutorialRect() const { return tutorialRect_; }
    QRectF HeroRect() const { return heroRect_; }
    // Left edge of the right-hand copy column (wide form) / of the stacked
    // copy column (narrow form). The W-578 band ends here with alpha 0.
    qreal CopyLeft() const { return copyLeft_; }
    QRectF NewProjectRect() const { return newRect_; }
    QRectF RecentRect() const { return recentRect_; }
    // Hit target tier for the entry page (TABLET_SPEC v1.2 §6.1). The last real
    // input switches it: TouchBegin -> touch, real mouse/pen/keyboard ->
    // pointer; Qt's touch-synthesized mouse events never count as pointer
    // evidence. Narrow/portrait windows (w <= 900 or w < h) are always touch.
    void SetLastInputTouch(bool touch);
    bool LastInputTouch() const { return lastInputTouch_; }
    HitTier EffectiveHitTier() const;
    // The single hit rectangle per interactive item (ids match FocusItems());
    // empty when the item is not visible. Hit testing and pointer input use
    // these rectangles, and the painted/button geometry is their visual part.
    QRectF HitRect(const QString& item) const;
    QString PrimaryLabel() const;
    QString TitleText() const;
    // Every visible string the entry page paints (used by the no-18+ gate).
    QStringList VisibleTexts() const;
    // Keyboard focus model (Tab order: primary/links -> cards -> actions ->
    // remember -> footer). Items: open, stage, classic, primary, remember,
    // recent, new, openProject, tutorial; empty when nothing is focused.
    QString FocusedItem() const;
    QRectF FocusRingRect() const;
    std::function<void()> onStart;
    std::function<void()> onContinue;
    std::function<void()> onTutorial;
    std::function<void()> onClassic;
    std::function<void()> onOpenProject;
    std::function<void()> onImportWorkspace;
    std::function<void(bool)> onRememberChoice;
    std::function<void()> onNewProject;

protected:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    bool focusNextPrevChild(bool next) override;

private:
    void Layout();
    QStringList FocusItems() const;
    void ActivateItem(const QString& item);
    void PaintBackground(QPainter& p);
    void PaintScrim(QPainter& p);
    void PaintHero(QPainter& p);
    void PaintHeroFade(QPainter& p);
    void PaintContent(QPainter& p);
    QPushButton* start_ = nullptr;
    QPushButton* resume_ = nullptr;
    QPushButton* tutorial_ = nullptr;
    QPushButton* newProject_ = nullptr;
    QPushButton* openProject_ = nullptr;
    QPushButton* importWorkspace_ = nullptr;
    QCheckBox* remember_ = nullptr;
    bool resumeAvailable_ = false;
    QString resumeLabel_;
    QPixmap hero_;
    bool heroFadeEnabled_ = true;
    int choice_ = 0;
    bool rememberChoice_ = true;
    QRectF stageCard_, classicCard_, openRect_, rememberRect_;
    QRectF primaryRect_, secondaryRect_, tutorialRect_, heroRect_;
    QRectF newRect_, recentRect_;
    qreal copyLeft_ = 0.0;
    int focusIndex_ = -1;
    bool focusVisible_ = false;
    bool lastInputTouch_ = false;
    bool importWorkspaceVisible_ =
#ifdef __ANDROID__
        true;
#else
        false;
#endif
};

class CoachOverlay final : public QWidget {
public:
    explicit CoachOverlay(QWidget* parent = nullptr);
    // `hole` stays fully transparent to input: the painted scrim leaves it
    // empty (alpha 0), and AcceptsPointer() reports false there so platforms
    // without layered hit testing can route the click themselves.
    void SetStep(int index, const QRectF& hole);
    void SetGoalMet(bool met);
    int Step() const { return step_; }
    bool GoalMet() const { return goalMet_; }
    QRectF Hole() const { return hole_; }
    QString Title() const;
    QString NextLabel() const;
    bool NextEnabled() const;
    bool AcceptsPointer(const QPointF& point) const;
    QPointF NextButtonCenter() const;
    QPointF SkipButtonCenter() const;
    // Keeps the card (and its buttons) clickable while the spotlight can grow
    // around the model; the shell steers it to the emptiest window corner.
    void SetCardRect(const QRectF& card);
    QRectF CardRect() const { return card_; }
    std::function<void()> onNext;
    std::function<void()> onSkip;

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    void PlaceButtons();
    int step_ = 0;
    bool goalMet_ = false;
    QRectF hole_;
    QRectF card_;
    QPushButton* next_ = nullptr;
    QPushButton* skip_ = nullptr;
};

class PerfHud final : public QWidget {
public:
    // Live sample. -1 / empty means "not measured yet" and is painted as N/A;
    // the HUD never invents a number for a path that has not rendered.
    struct Stats {
        int fps = -1;
        double frameMs = -1;
        int low = -1;
        double vram = -1;
        QString path;
        QString backend;
        QString resolution;
        QString rt;
        // Set when the last prepared frame fell back from the requested path.
        QString requestedPath;
        QString fallbackReason;
    };
    explicit PerfHud(QWidget* parent = nullptr);
    void SetStats(const Stats& stats);
    const Stats& Current() const { return stats_; }
    int Fps() const { return stats_.fps; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    Stats stats_;
    QVector<int> spark_;
};

class RenderSheet final : public QWidget {
public:
    // One render-path card. `available` comes from the live backend and ray
    // tracing capability; `measured` is false until this path rendered a frame.
    struct PathInfo {
        bool available = true;
        QString reason;
        bool measured = false;
        int fps = -1;
        double ms = -1;
        int low = -1;
    };
    struct ExportInfo {
        unsigned first = 0, last = 0, width = 640, height = 480;
        unsigned rateNumerator = 30, rateDenominator = 1;
        int format = 0; // 0 = PNG sequence, 1 = MP4
        bool running = false, succeeded = false;
        // User-edited values survive UpdateVelvetRenderSheet(); a project change
        // resets them by building a fresh ExportInfo.
        bool edited = false;
        unsigned done = 0, total = 0;
        QString destination, status;
        bool statusError = false;
    };
    explicit RenderSheet(QWidget* parent = nullptr);
    void Open();
    void Close();
    bool IsOpen() const { return open_; }
    int Index() const { return index_; }
    void SetIndex(int index);
    QString PathName() const;
    QString RayLabel() const;

    void SetPathInfo(int index, const PathInfo& info);
    const PathInfo& Path(int index) const;
    bool PathAvailable(int index) const;
    void SetActivePath(int index);
    // The path the last frame actually ran (`actualIndex`), plus the reason
    // when the renderer fell back from the selected request. Before the first
    // frame, pass prepared=false and actualIndex == requested.
    void SetPathState(int requested, int actual, bool prepared, const QString& fallbackReason);
    int RequestedIndex() const { return index_; }
    int ActualIndex() const { return actualIndex_; }
    bool PathFallback() const { return prepared_ && actualIndex_ != index_; }
    bool PathStatePrepared() const { return prepared_; }
    QString FallbackReason() const { return fallbackReason_; }
    // Screen-space hit rect of one render-path card (painting + hit testing
    // share this geometry after the uniform sheet fit).
    QRectF PathCardRect(int index) const { return hit_.value(index); }
    void SetLiveStats(const PerfHud::Stats& stats);
    const PerfHud::Stats& LiveStats() const { return live_; }

    void SetExportInfo(const ExportInfo& info);
    const ExportInfo& Export() const { return export_; }
    void SetExportProgress(unsigned done, unsigned total);
    void SetExportRunning(bool running);
    void SetExportStatus(const QString& status, bool error);
    void SetFormat(int format);
    int Format() const { return export_.format; }
    void SetDestination(const QString& destination);
    QString Destination() const { return export_.destination; }
    // Parses the range / size / rate fields into ExportInfo (the export request
    // turns that into ExportSettings). Returns false with a readable reason.
    bool ApplyExportEdits(QString* error = nullptr);
    QString ExportEditError() const { return editError_; }
    // Drops the user-edited flag so project defaults flow back in (new project).
    void ResetExportEdits();

    std::function<void(int pathIndex)> onPathSelect;
    std::function<void(int format)> onFormatChanged;
    std::function<void()> onExportStart;
    std::function<void()> onExportCancel;
    std::function<void()> onChooseDestination;
    std::function<void()> onClose;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    void SyncExportEdits();
    struct PathDef {
        QString name;
        QString desc;
        QString tag;
        QString rt;
        double vram;
    };
    QVector<PathDef> paths_;
    QVector<PathInfo> info_;
    QVector<QRectF> hit_;
    QRectF formatPng_;
    QRectF formatMp4_;
    QRectF destinationButton_;
    QLineEdit* rangeEdit_ = nullptr;
    QLineEdit* sizeEdit_ = nullptr;
    QLineEdit* rateEdit_ = nullptr;
    QString editError_;
    PerfHud::Stats live_;
    ExportInfo export_;
    int index_ = 0;
    int actualIndex_ = 0;
    bool prepared_ = false;
    QString fallbackReason_;
    bool open_ = false;
    QPushButton* start_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* choose_ = nullptr;
    QPushButton* close_ = nullptr;
};

class LibrarySheet final : public QWidget {
public:
    explicit LibrarySheet(QWidget* parent = nullptr);
    void Open();
    void Close();
    bool IsOpen() const { return open_; }
    int SiteCount() const { return sites_.size(); }
    int CardCount() const { return 0; }
    // Import result, shown inside the sheet instead of a modal dialog.
    void SetStatus(const QString& status, bool error = false);
    QString Status() const { return status_; }
    bool StatusIsError() const { return statusError_; }
    std::function<void()> onImport;
    std::function<void()> onOpenProject;
    std::function<void()> onImportWorkspace;
    std::function<void()> onClose;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    struct Site {
        QString name;
        QString url;
        QString note;
        QRectF rect;
    };
    QVector<Site> sites_;
    bool open_ = false;
    bool statusError_ = false;
    QString status_;
    QPushButton* import_ = nullptr;
    QPushButton* openProject_ = nullptr;
    QPushButton* importWorkspace_ = nullptr;
    QPushButton* close_ = nullptr;
};

// Stage chrome: LIVE chip, project chip, camera chip, dock and the app menu.
// Only the painted chrome belongs to the overlay window, so a click on empty
// stage area goes straight to the viewport.
class ChromeOverlay final : public QWidget {
public:
    explicit ChromeOverlay(QWidget* parent = nullptr);
    void SetDockActive(int index);
    int DockActive() const { return active_; }
    int DockAt(const QPointF&) const;
    QRectF DockRect() const;
    QRectF MenuRect() const;
    QRectF ProjectRect() const;
    QVector<QRectF> DockHits() const;
    // True only inside the painted chrome (pills, menu button, dock). Empty
    // stage pixels stay transparent so the viewport keeps every pointer event.
    bool AcceptsPointer(const QPointF& point) const;
    void SetProjectLabel(const QString& label);
    void SetProjectDirty(bool dirty);
    std::function<void(int)> onDock;
    std::function<void()> onMenu;
    std::function<void()> onProject;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    int active_ = -1;
    int hover_ = -1;
    QString projectLabel_;
    bool projectDirty_ = false;
};

class VelvetShell final : public QWidget {
public:
    explicit VelvetShell(QWidget* parent = nullptr);
    ~VelvetShell() override;
    // W-538: reject modal QDialogs owned by this editor (for example a project
    // picker left hidden with its modal state still active) and clear focus
    // while the window and its children are still alive. Called before the
    // StartScreen / shell children are destroyed and before ShowEntry.
    static void DismissOwnedModalsAndClearFocus(QWidget* owner);
    void ShowEntry();
    void ShowStage();
    void StartCoach(int step);
    void NextCoach();
    void FinishCoach();
    void OpenRender();
    void OpenLibrary();
    void ToggleHud();
    // Esc: close the topmost layer; at the stage it returns to the entry screen.
    void EscapeLayer();
    // Reparents a live render surface (QWindow container) under the HUD chrome.
    void SetSceneHost(QWidget* host);
    QWidget* SceneHost() const { return host_; }
    // Static hero bitmap path for the entry page (empty / missing hides it).
    void SetHeroImage(const QString& path);
    bool HeroAvailable() const { return start_ && start_->HeroAvailable(); }
    // True once SetSceneHost promoted the partial overlays to translucent
    // top-level tool windows above the native viewport.
    bool OverlaysTopLevel() const { return overlaysTopLevel_; }

    // Tutorial gating: the engine reports what the user actually did.
    void NotifyCameraTurned();
    void NotifyModelSelected(bool selected);
    void NotifyBoneDragged();
    bool GoalMet(int step) const;

    // Model silhouette in window coordinates (normalized 0..1), used for the
    // step 2/3 spotlight. An invalid rect falls back to the centre region.
    void SetModelRect(const QRectF& normalized);
    QRectF ModelRect() const { return modelRect_; }

    void SetDockActive(int index);
    void SetProjectLabel(const QString& label);
    void SetProjectDirty(bool dirty);
    void ShowToast(const QString& text, bool error = false);
    void SetResumeAvailable(bool available, const QString& label = {});
    void SetImportStatus(const QString& status, bool error = false);
    bool CoachActive() const { return coach_->isVisible(); }
    int CoachStep() const { return coach_->Step(); }

    std::function<void(int pathIndex)> onRenderPath;
    std::function<void()> onExport;
    std::function<void()> onExportCancel;
    std::function<void()> onChooseDestination;
    std::function<void(int format)> onExportFormat;
    // Raised when the render sheet is about to become visible, so the editor
    // can refresh availability and live settings first.
    std::function<void()> onRenderOpen;
    std::function<void(int)> onDock;
    std::function<void()> onMenu;
    std::function<void()> onClassic;
    std::function<void()> onOpenProject;
    std::function<void()> onImportWorkspace;
    std::function<void()> onProject;
    std::function<void()> onNewProject;
    std::function<void()> onExit;
    std::function<void()> onCommandPalette;
    std::function<void()> onResume;
    std::function<void()> onImport;
    std::function<void()> onCoachFinished;
    // Lets the editor refresh the model silhouette before the hole is placed.
    std::function<void(int step)> onCoachStep;

    StartScreen* Start() const { return start_; }
    CoachOverlay* Coach() const { return coach_; }
    PerfHud* Hud() const { return hud_; }
    RenderSheet* Render() const { return render_; }
    LibrarySheet* Library() const { return library_; }
    ChromeOverlay* Chrome() const { return chrome_; }

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

private:
    void LayoutChildren();
    void ApplyCoachHole();
    void UpdateCoachGoal();
    void PromoteOverlays();
    void AttachOverlayOwnership();
    void SyncOverlayGeometry();
    void UpdateOverlayVisibility();
    StartScreen* start_ = nullptr;
    CoachOverlay* coach_ = nullptr;
    PerfHud* hud_ = nullptr;
    RenderSheet* render_ = nullptr;
    LibrarySheet* library_ = nullptr;
    ChromeOverlay* chrome_ = nullptr;
    QRectF modelRect_;
    QRectF modelNormalized_;
    bool goals_[3] = {false, false, false};
    QWidget* host_ = nullptr;
    bool overlaysTopLevel_ = false;
    bool stageShown_ = false;
    bool coachWanted_ = false;
    bool hudWanted_ = true;
    QLabel* toast_ = nullptr;
};

// U-3 (W-281): After-Dark replacements for the OS-light QMenu / QMessageBox.
// Used only by the Velvet shell; the classic shell keeps the system widgets
// unchanged. W-29's unsaved / error / save-failed dialogs reuse AfterDarkModal.
struct VelvetMenuEntry {
    QString label;
    QString shortcut;
    bool separatorBefore = false;
    bool danger = false;
};

class AfterDarkMenu final : public QDialog {
public:
    explicit AfterDarkMenu(QWidget* parent = nullptr);
    ~AfterDarkMenu() override;
    void SetItems(const QVector<VelvetMenuEntry>& items);
    QVector<VelvetMenuEntry> Items() const { return items_; }
    // OpenAt is non-blocking (tests/automation); ExecAt runs a local event loop
    // and returns the chosen index, or -1 when dismissed (Esc / outside click).
    void OpenAt(const QPoint& globalPos);
    int ExecAt(const QPoint& globalPos);
    int Chosen() const { return chosen_; }
    QRectF ItemRect(int index) const;
    // W-468: at most one AfterDarkMenu may be open at a time (re-entrant
    // ExecAt/OpenAt requests while a menu is open or closing are ignored).
    static bool AnyOpen();

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void leaveEvent(QEvent*) override;
    void hideEvent(QHideEvent*) override;

private:
    int ItemAt(const QPointF& pos) const;
    void Choose(int index);
    QVector<VelvetMenuEntry> items_;
    int chosen_ = -1;
    int hover_ = -1;
    bool arrowsSkipped_ = false;
    bool closing_ = false;
};

enum class AfterDarkRole {
    Normal,
    Primary,
    Danger
};

struct AfterDarkAction {
    QString label;
    AfterDarkRole role = AfterDarkRole::Normal;
    bool defaultFocus = false;
};

class AfterDarkModal final : public QDialog {
public:
    explicit AfterDarkModal(QWidget* parent = nullptr);
    ~AfterDarkModal() override;
    void SetTitle(const QString& title);
    void SetMessage(const QString& message);
    void SetDetail(const QString& detail);
    void SetInlineError(const QString& error);
    void SetActions(const QVector<AfterDarkAction>& actions);
    // Blocking: returns the chosen action index, or -1 on Esc / close.
    int ExecModal();
    int Chosen() const { return chosen_; }
    QString Title() const { return title_; }
    QString Message() const { return message_; }
    QString InlineError() const { return inlineError_; }
    QPushButton* ActionButton(int index) const;
    QVector<QPushButton*> actionButtons() const { return buttons_; }

protected:
    void paintEvent(QPaintEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

private:
    void RebuildButtons();
    void LayoutDialog();
    QString title_, message_, detail_, inlineError_;
    QVector<AfterDarkAction> actions_;
    QVector<QPushButton*> buttons_;
    int chosen_ = -1;
};

} // namespace mikudancestudio::qt::velvet
