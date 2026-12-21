#include "editor_window.hpp"
#include "editor_window_layout.hpp"

#include "command_palette.hpp"
#include "velvet/velvet_widgets.hpp"

#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"

#include <QAction>
#include <QCursor>
#include <QDateTime>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QScreen>
#include <QScrollBar>
#include <QScopeGuard>
#include <QShortcut>
#include <QTimer>
#include <algorithm>
#include <limits>
#include <set>

namespace mikudancestudio::qt {
using namespace editor;
using namespace panel;

namespace {
QString JoinReason(const std::string& reason) {
    return reason.empty() ? QStringLiteral("操作失败") : QString::fromStdString(reason);
}

QString VelvetProjectName(const EditorSession& session) {
    const std::filesystem::path path = session.Path();
    if (path.empty())
        return QStringLiteral("未命名工程");
    const QString name = QFileInfo(Path(path)).fileName();
    return name.isEmpty() ? QStringLiteral("未命名工程") : name;
}

// W-429: production seams (empty in production). Tests inject these to drive
// the W-29 prompts without a real modal / file dialog; the production path
// always uses the After-Dark modal and the real chooser.
EditorWindow::VelvetModalResponder& ModalResponder() {
    static EditorWindow::VelvetModalResponder responder;
    return responder;
}

EditorWindow::VelvetFileChooser& FileChooser() {
    static EditorWindow::VelvetFileChooser chooser;
    return chooser;
}

EditorWindow::VelvetMenuResponder& VelvetMenuResponderSlot() {
    static EditorWindow::VelvetMenuResponder responder;
    return responder;
}

int AskVelvetModal(QWidget* parent, const QString& title, const QString& message,
                   const QString& detail, const QString& inlineError,
                   const QVector<velvet::AfterDarkAction>& actions) {
    if (ModalResponder()) {
        QStringList labels;
        labels.reserve(actions.size());
        for (const auto& action : actions)
            labels.push_back(action.label);
        return ModalResponder()(title, message, detail, inlineError, labels);
    }
    velvet::AfterDarkModal modal(parent);
    modal.SetTitle(title);
    modal.SetMessage(message);
    if (!detail.isEmpty())
        modal.SetDetail(detail);
    if (!inlineError.isEmpty())
        modal.SetInlineError(inlineError);
    modal.SetActions(actions);
    // W-538: AfterDarkModal handles Android BACK itself with an application
    // event filter while it is the visible active modal (qApp QShortcut did
    // not fire inside the modal exec loop, and a second mechanism would
    // double-handle the key). Esc stays in the dialog's keyPressEvent.
    return modal.ExecModal();
}

// U-3 (W-281): Velvet's own After-Dark unsaved prompt. The classic shell keeps
// the system QMessageBox path in EditorWindow::ConfirmUnsaved unchanged.
enum class VelvetUnsavedChoice {
    Save,
    Discard,
    Cancel
};

VelvetUnsavedChoice AskVelvetUnsaved(QWidget* parent, bool dirty) {
    if (!dirty)
        return VelvetUnsavedChoice::Save;
    const int chosen = AskVelvetModal(
        parent, QStringLiteral("未保存的更改"),
        QStringLiteral("当前工程有未保存的更改。继续前可以先保存这部分修改。"), QString(), {},
        {{QStringLiteral("保存并继续"), velvet::AfterDarkRole::Primary, true},
         {QStringLiteral("不保存，继续打开"), velvet::AfterDarkRole::Danger, false},
         {QStringLiteral("取消"), velvet::AfterDarkRole::Normal, false}});
    if (chosen == 0)
        return VelvetUnsavedChoice::Save;
    if (chosen == 1)
        return VelvetUnsavedChoice::Discard;
    return VelvetUnsavedChoice::Cancel;
}
} // namespace

void EditorWindow::EnableVelvetUi() {
    if (velvet_)
        return;
    uiMode_ = QStringLiteral("velvet");
    // U-2 (W-281): never flash the system-light window surface on first frame
    // or during resize. Velvet only; the classic palette is restored on exit.
    if (!property("velvet.classicPalette").isValid()) {
        setProperty("velvet.classicPalette", palette());
        setProperty("velvet.classicAutoFill", autoFillBackground());
    }
    QPalette velvetPalette = palette();
    velvetPalette.setColor(QPalette::Window, velvet::tokens::Ink());
    setPalette(velvetPalette);
    setAutoFillBackground(true);
    classicTitle_ = windowTitle();
    // The classic editor keeps its own default size/minimum. Remember it so
    // switching back restores exactly what the user had.
    if (!classicWindowSaved_) {
        classicWindowSize_ = size();
        classicMinSize_ = minimumSize();
        classicWindowSaved_ = true;
    }
#ifndef __ANDROID__
    // After-Dark stage/entry sizing (docs/design/system/WINDOW_AND_ASPECT.md):
    // 16:9 default (1280x720, or 1600x900 on >=1920x1080 work areas), clamped
    // to the work area, minimum 1024x576. A remembered user size wins unless
    // it no longer fits the current screen.
    if (const QScreen* screen = QGuiApplication::primaryScreen()) {
        const QRect work = screen->availableGeometry();
        const QSize available = work.size();
        QSize target = velvetSize_;
        if (target.width() < 1024 || target.height() < 576 || target.width() > available.width() ||
            target.height() > available.height() ||
            (target.width() > int(available.width() * 0.95) && target.width() > 1280))
            target = layout::VelvetWindowSize(available);
        setMinimumSize(1024, 576);
        resize(target);
        const QPoint topLeft(work.center().x() - target.width() / 2,
                             work.center().y() - target.height() / 2);
        move(topLeft);
    } else {
        setMinimumSize(1024, 576);
        const QSize target = layout::VelvetWindowSize(QSize(1600, 900));
        if (size() == QSize(1024, 768))
            resize(target);
    }
#endif
    velvet_ = new velvet::VelvetShell(this);
    velvet_->setObjectName("velvet.shell");
    velvet_->setAcceptDrops(true);
    velvet_->installEventFilter(this);
    velvet_->setGeometry(rect());
    if (menuBar())
        menuBar()->hide();
    if (canvas_)
        canvas_->hide();
    if (viewportContainer_) {
        // The container is already parented to the canvas; move it under the
        // shell and keep it as the only full-window native child.
        velvet_->SetSceneHost(viewportContainer_);
        if (viewport_)
            viewport_->resize(std::max(1, velvet_->width()), std::max(1, velvet_->height()));
    }

    velvet_->onDock = [this](int index) { VelvetDockCommand(index); };
    velvet_->onMenu = [this] { ShowVelvetMenu(); };
    velvet_->onClassic = [this] { DisableVelvetUi(); };
    velvet_->onExit = [this] { close(); };
    velvet_->onCommandPalette = [this] { ShowCommandPalette(); };
    velvet_->onImport = [this] { VelvetImportModel(); };
    velvet_->onOpenProject = [this] { VelvetOpenProject(); };
    velvet_->onImportWorkspace = [this] { VelvetImportWorkspace(); };
    velvet_->onProject = [this] { ShowVelvetProjectMenu(); };
    velvet_->onNewProject = [this] {
        const VelvetUnsavedChoice choice = AskVelvetUnsaved(this, session_.Dirty());
        if (choice == VelvetUnsavedChoice::Cancel)
            return;
        if (choice == VelvetUnsavedChoice::Save) {
            FileAction(QStringLiteral("file.save"));
            if (session_.Dirty())
                return;
        }
        std::string reason;
        if (Result(session_.New(reason), reason))
            mediaInterrupted_ = false;
        Refresh();
        if (velvet_)
            velvet_->ShowStage();
    };
    // AUD-06 (Chief W372/W373): the entry screen's "用示例开始" / "经典界面"
    // choice is persisted only when "记住我的选择" is checked. The buttons are
    // wired inside VelvetShell, so wrap the public StartScreen callbacks here.
    if (auto* start = velvet_->Start()) {
        auto innerStart = start->onStart;
        start->onStart = [this, innerStart] {
            const bool remember = velvet_ && velvet_->Start() && velvet_->Start()->RememberChoice();
            if (remember) {
                firstRunSeen_ = true;
                uiMode_ = QStringLiteral("velvet");
                storedUiMode_ = QStringLiteral("velvet");
                SaveSettings();
            }
            if (innerStart)
                innerStart();
        };
        auto innerClassic = start->onClassic;
        start->onClassic = [this, innerClassic] {
            const bool remember = velvet_ && velvet_->Start() && velvet_->Start()->RememberChoice();
            if (remember)
                firstRunSeen_ = true;
            // Unchecked: this session switches to classic, but the stored
            // uiMode/firstRunSeen stay untouched so the next cold start still
            // shows the entry page.
            skipPersistOnce_ = !remember;
            if (innerClassic)
                innerClassic();
            skipPersistOnce_ = false;
        };
    }
    velvet_->onResume = [this] {
        const QString path = recentProject_.isEmpty() ? Path(session_.Path()) : recentProject_;
        if (path.isEmpty()) {
            velvet_->SetImportStatus(QStringLiteral("没有可继续的工程"), true);
            return;
        }
        if (!Open(Path(path))) {
            recentProject_.clear();
            velvet_->SetResumeAvailable(false, {});
            velvet_->SetImportStatus(QStringLiteral("无法打开 %1：%2").arg(path, LastError()),
                                     true);
            return;
        }
        velvet_->ShowStage();
    };
    velvet_->onCoachFinished = [this] {
        if (firstRunSeen_)
            return;
        firstRunSeen_ = true;
        SaveSettings();
    };
    velvet_->onCoachStep = [this](int step) {
        if (step > 0)
            UpdateVelvetModelRect();
    };
    velvet_->onRenderPath = [this](int index) {
        const SceneRenderPath paths[4] = {SceneRenderPath::RayDefault, SceneRenderPath::Legacy,
                                          SceneRenderPath::RayTracing,
                                          SceneRenderPath::RayTracingGpu};
        ApplyRenderPath(paths[std::clamp(index, 0, 3)]);
    };
    velvet_->onExport = [this] { StartVelvetExportFromSheet(); };
    velvet_->onExportCancel = [this] { CancelVelvetExport(); };
    velvet_->onChooseDestination = [this] { VelvetChooseExportDestination(); };
    velvet_->onExportFormat = [this](int format) {
        if (!velvet_)
            return;
        auto* sheet = velvet_->Render();
        auto info = sheet->Export();
        info.format = format;
        // Keep an explicit destination, but derive a fresh default when the
        // current one is still the generated "<stem>_frames" / "<stem>.mp4".
        if (info.destination.isEmpty() || info.destination.endsWith(QStringLiteral("_frames")) ||
            info.destination.endsWith(QStringLiteral(".mp4"))) {
            info.destination.clear();
            sheet->SetExportInfo(info);
            UpdateVelvetRenderSheet();
        } else {
            sheet->SetExportInfo(info);
        }
    };
    velvet_->onRenderOpen = [this] {
        UpdateVelvetRenderSheet();
        UpdateVelvetStats();
    };

    // Window-level shortcuts: the shell does not own focus once the native
    // viewport is under the cursor, so keyPressEvent alone would lose them.
    auto bind = [this](const QKeySequence& key, auto handler) {
        auto* shortcut = new QShortcut(key, velvet_);
        shortcut->setContext(Qt::WindowShortcut);
        connect(shortcut, &QShortcut::activated, this, handler);
    };
    bind(QKeySequence(Qt::Key_F1), [this] {
        if (velvet_)
            velvet_->ToggleHud();
    });
    bind(QKeySequence(Qt::Key_Escape), [this] {
        if (velvet_)
            velvet_->EscapeLayer();
    });
    bind(QKeySequence(QStringLiteral("Ctrl+K")), [this] { ShowCommandPalette(); });
    // W-29 (P0 optional): Ctrl+O is a Velvet-only desktop accelerator; the
    // shortcut lives on the shell and dies with it, so classic is untouched.
    bind(QKeySequence(QStringLiteral("Ctrl+O")), [this] { VelvetOpenProject(); });

    const QString recent = !session_.Path().empty() ? Path(session_.Path()) : recentProject_;
    velvet_->SetResumeAvailable(!recent.isEmpty(), QFileInfo(recent).fileName());
    // Entry hero bitmap: missing file simply hides the hero and keeps the
    // painted background (ENTRY_SPEC §3). The art is a runtime asset, never the
    // design-time SVG.
    QString hero;
    for (const QString& name :
         {QStringLiteral("entry/character.png"), QStringLiteral("entry/character.webp"),
          QStringLiteral("entry/character.jpg")}) {
        const QString candidate = Path(assets_ / Path(name));
        if (QFileInfo::exists(candidate)) {
            hero = candidate;
            break;
        }
    }
    velvet_->SetHeroImage(hero);
    velvet_->show();
    velvet_->raise();
    const bool firstRun = !firstRunSeen_ && session_.Path().empty();
    if (firstRun)
        velvet_->ShowEntry();
    else
        velvet_->ShowStage();
    Refresh();
    if (skipPersistOnce_) {
        skipPersistOnce_ = false;
    } else {
        storedUiMode_ = QStringLiteral("velvet");
        SaveSettings();
    }
}

void EditorWindow::DisableVelvetUi() {
    if (!velvet_)
        return;
    if (!fullScreen_)
        velvetSize_ = size();
    // W-401: the classic shell must be visible BEFORE the native viewport
    // container is reparented back to it. Reparenting onto the still-hidden
    // classic canvas left the Android QWindow surface without a visible parent
    // (black classic body / empty accessibility tree after an in-process
    // Velvet -> classic switch).
    if (menuBar())
        menuBar()->show();
    if (canvas_)
        canvas_->show();
#ifdef __ANDROID__
    // W-402: rebuild the viewport container on canvas_ instead of reparenting
    // the native Velvet container (which turns the classic widget tree native
    // and leaves the classic shell black). Client-owned helper creates the
    // viewport + container exactly like a cold-start classic window.
    ReattachViewportForClassic();
#else
    if (viewportContainer_) {
        // Hand the native surface back to the classic canvas before the shell
        // (and its shortcut objects) are destroyed.
        viewportContainer_->setParent(canvas_);
        viewportContainer_->show();
        viewportContainer_->lower();
    }
#endif
    if (velvetRectTimer_) {
        velvetRectTimer_->stop();
        delete velvetRectTimer_;
        velvetRectTimer_ = nullptr;
    }
    delete velvet_;
    velvet_ = nullptr;
    velvetDock_ = -1;
    setWindowTitle(classicTitle_);
    // Classic editor keeps its own default size and minimum.
#ifndef __ANDROID__
    if (classicWindowSaved_) {
        setMinimumSize(classicMinSize_);
        resize(classicWindowSize_);
    }
#endif
    Layout();
    Refresh();
    if (viewport_ && viewportContainer_) {
        viewport_->resize(std::max(1, viewportContainer_->width()),
                          std::max(1, viewportContainer_->height()));
        // Make sure the re-parented viewport surface is shown again on every
        // platform (on Android the native surface is recreated on reparent).
        viewport_->show();
        viewport_->raise();
        viewportContainer_->update();
    }
    // U-2: give the classic shell back the exact palette it had before Velvet.
    if (property("velvet.classicPalette").isValid()) {
        setPalette(property("velvet.classicPalette").value<QPalette>());
        setAutoFillBackground(property("velvet.classicAutoFill").toBool());
    }
    uiMode_ = QStringLiteral("classic");
    if (skipPersistOnce_) {
        skipPersistOnce_ = false;
    } else {
        storedUiMode_ = QStringLiteral("classic");
        SaveSettings();
    }
}

void EditorWindow::ApplyStartupUiMode(bool explicitUi, const QString& requested) {
    if (explicitUi) {
        uiMode_ = requested == QStringLiteral("velvet") ? QStringLiteral("velvet")
                                                        : QStringLiteral("classic");
        if (uiMode_ == QStringLiteral("velvet")) {
            EnableVelvetUi();
            return;
        }
        // An explicit --ui=classic also sticks, so the next start honours the
        // last choice. Without --ui the stored value was already loaded.
        storedUiMode_ = QStringLiteral("classic");
        SaveSettings();
        return;
    }
#ifdef __ANDROID__
    // AUD-06 (Chief W372/W373): an unfinished first run always returns to the
    // Velvet entry page, even when the previous session was classic without
    // the remembered choice. This forced visit must not overwrite uiMode.
    if (VelvetStartupForcesEntry(firstRunSeen_, !session_.Path().empty(), uiMode_)) {
        skipPersistOnce_ = true;
        EnableVelvetUi();
        return;
    }
#endif
    if (uiMode_ == QStringLiteral("velvet"))
        EnableVelvetUi();
}

void EditorWindow::VelvetDockCommand(int index) {
    if (!velvet_)
        return;
    velvetDock_ = index;
    velvet_->SetDockActive(index);
    switch (index) {
    case 0: // 姿势: model mode + bone panel
        if (session_.Selected().model == 255)
            Dispatch(kModelEditToggle);
        Dispatch(kExpandBonePanelButton);
        break;
    case 1: // 表情: morph panel
        Dispatch(kExpandMorphPanelButton);
        break;
    case 2: // 播放: playback (not recording; see NEXT_STEPS decision 7)
        Dispatch(kPlayButton);
        break;
    case 3: // 镜头: camera mode + camera panel
        if (session_.Selected().model != 255)
            Dispatch(kModelEditToggle);
        Dispatch(kExpandCameraPanelButton);
        break;
    case 4: // 灯光
        Dispatch(kExpandLightPanelButton);
        break;
    default:
        break;
    }
    Refresh();
}

void EditorWindow::ShowVelvetMenu() {
    if (!velvet_ || velvetMenuOpen_)
        return;
    // W-469: a just-closed menu must not be re-opened by the same tap's
    // release / duplicated click (close-through); 200 ms is below a normal
    // second tap.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (velvetMenuClosedAtMs_ != 0 && now - velvetMenuClosedAtMs_ < 200)
        return;
    velvetMenuOpen_ = true;
    const auto menuGuard = qScopeGuard([this] {
        velvetMenuOpen_ = false;
        velvetMenuClosedAtMs_ = QDateTime::currentMSecsSinceEpoch();
    });
    // U-3 (W-281) + W-429 (W-29): After-Dark shell menu; "打开工程…" is the
    // first entry and Android also offers the workspace import next to it.
    QVector<velvet::VelvetMenuEntry> items;
    items.push_back({QStringLiteral("打开工程…"), QStringLiteral("Ctrl+O"), false, false});
#ifdef __ANDROID__
    items.push_back({QStringLiteral("导入工作区文件夹…"), QString(), false, false});
#endif
    items.push_back({QStringLiteral("命令面板…"), QStringLiteral("Ctrl+K"), false, false});
    items.push_back({QStringLiteral("模型库…"), QString(), false, false});
    items.push_back({QStringLiteral("渲染与导出…"), QString(), false, false});
    items.push_back({QStringLiteral("切换经典界面"), QString(), true, false});
    // W-474 (W477): return to the Velvet entry screen above 退出. The project,
    // session, undo stack and dirty flag are kept; nothing is saved or written.
    items.push_back({QStringLiteral("返回引导页面"), QString(), false, false});
    items.push_back({QStringLiteral("退出"), QString(), false, false});
    int chosen = -1;
    if (const auto& responder = VelvetMenuResponderSlot()) {
        QStringList labels;
        labels.reserve(items.size());
        for (const auto& entry : items)
            labels << entry.label;
        chosen = responder(labels);
    } else {
        velvet::AfterDarkMenu menu(this);
        menu.SetItems(items);
        // W-469: anchor under the more button instead of the lagging cursor.
        QPoint anchor = QCursor::pos();
        if (auto* chrome = velvet_->Chrome()) {
            const QRectF more = chrome->MenuRect();
            if (!more.isEmpty())
                anchor = chrome->mapToGlobal(
                    QPoint(int(more.right()) - menu.width() + 1, int(more.bottom()) + 8));
        }
        chosen = menu.ExecAt(anchor);
    }
    if (chosen < 0)
        return;
    int index = 0;
    if (chosen == index++)
        VelvetOpenProject();
#ifdef __ANDROID__
    else if (chosen == index++)
        VelvetImportWorkspace();
#endif
    else if (chosen == index++)
        ShowCommandPalette();
    else if (chosen == index++) {
        if (velvet_)
            velvet_->OpenLibrary();
    } else if (chosen == index++) {
        if (velvet_)
            velvet_->OpenRender();
    } else if (chosen == index++)
        DisableVelvetUi();
    else if (chosen == index++) {
        // W-474 (W477): back to the entry screen; keep the project, session,
        // undo stack and dirty flag (no save prompt, no write, no close).
        if (velvet_)
            velvet_->ShowEntry();
    } else if (chosen == index++)
        close();
}

void EditorWindow::ShowVelvetProjectMenu() {
    if (!velvet_ || velvetMenuOpen_)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (velvetMenuClosedAtMs_ != 0 && now - velvetMenuClosedAtMs_ < 200)
        return;
    velvetMenuOpen_ = true;
    const auto menuGuard = qScopeGuard([this] {
        velvetMenuOpen_ = false;
        velvetMenuClosedAtMs_ = QDateTime::currentMSecsSinceEpoch();
    });
    // W-429 (W-29 P0): the project menu carries only the single "打开工程…"
    // row; the current project name/status is painted on the capsule itself.
    velvet::AfterDarkMenu menu(this);
    menu.SetItems({{QStringLiteral("打开工程…"), QStringLiteral("Ctrl+O"), false, false}});
    // W-473: anchor the project menu under the project capsule (W-438 API)
    // instead of the last cursor position, which can lag behind the tap.
    QPoint anchor = QCursor::pos();
    if (auto* chrome = velvet_->Chrome()) {
        const QRectF capsule = chrome->ProjectRect();
        if (!capsule.isEmpty())
            anchor = chrome->mapToGlobal(QPoint(int(capsule.left()), int(capsule.bottom()) + 8));
    }
    const int chosen = menu.ExecAt(anchor);
    if (chosen == 0)
        VelvetOpenProject();
}

QString EditorWindow::VelvetChooseProjectFile(bool save, const QString& title,
                                              const QString& filter) {
    if (FileChooser())
        return FileChooser()(save, title, filter);
    return ChooseFile(FileKind::Project, save, title, filter);
}

void EditorWindow::SetVelvetModalResponder(VelvetModalResponder responder) {
    ModalResponder() = std::move(responder);
}

void EditorWindow::SetVelvetFileChooser(VelvetFileChooser chooser) {
    FileChooser() = std::move(chooser);
}

void EditorWindow::SetVelvetMenuResponder(VelvetMenuResponder responder) {
    VelvetMenuResponderSlot() = std::move(responder);
}

void EditorWindow::VelvetNotifyProjectOpened(const OpenProjectResult& result) {
    if (!velvet_)
        return;
    const QString toast = QStringLiteral("已打开工程 %1").arg(result.fileName);
    velvet_->SetImportStatus(toast);
    velvet_->ShowToast(toast);
    velvet_->ShowStage();
    Refresh();
}

bool EditorWindow::VelvetConfirmUnsavedForOpen(const QString& targetName) {
    if (!session_.Dirty())
        return true;
    const QString current = VelvetProjectName(session_);
    QString inlineError;
    for (;;) {
        const int chosen = AskVelvetModal(
            this, QStringLiteral("未保存的修改"),
            QStringLiteral("保存对「%1」的修改吗？").arg(current),
            QStringLiteral(
                "即将打开：%1\n不保存将丢弃当前工程未保存的修改。选择「取消」可留在当前舞台。")
                .arg(targetName),
            inlineError,
            {{QStringLiteral("保存并继续"), velvet::AfterDarkRole::Primary, true},
             {QStringLiteral("不保存，继续打开"), velvet::AfterDarkRole::Danger, false},
             {QStringLiteral("取消"), velvet::AfterDarkRole::Normal, false}});
        if (chosen == 0) {
            QString error;
            if (SaveForProjectOpen(&error))
                return true;
            inlineError =
                error.isEmpty()
                    ? QStringLiteral("未保存，未打开新工程。当前工程保留。")
                    : QStringLiteral("保存失败，未打开新工程：%1\n当前工程与未保存修改仍保留。")
                          .arg(error);
            continue;
        }
        if (chosen == 1)
            return true;
        return false;
    }
}

bool EditorWindow::VelvetOpenProjectPath(const QString& initialPath, QString* error) {
    if (error)
        error->clear();
    if (!velvet_ || velvetProjectBusy_)
        return false;
    velvetProjectBusy_ = true;
    const QScopeGuard guard([this] { velvetProjectBusy_ = false; });
    QString path = initialPath;
    bool unsavedResolved = false;
    for (;;) {
        if (path.isEmpty()) {
            path = VelvetChooseProjectFile(false, QStringLiteral("打开工程"),
                                           QStringLiteral("MMD Project (*.pmm)"));
            if (path.isEmpty())
                return false; // chooser cancelled: silent
        }
        if (!unsavedResolved) {
            if (!VelvetConfirmUnsavedForOpen(QFileInfo(path).fileName())) {
                if (error)
                    *error = QStringLiteral("已取消打开工程");
                return false;
            }
            // The user's Save/Discard decision covers the rest of this switch:
            // retrying or choosing another project after a failed open must not
            // ask again (a discard leaves the current dirty project untouched
            // until the new project actually opens).
            unsavedResolved = true;
        }
        const OpenProjectResult result = OpenProjectStructured(Path(path));
        if (result.ok) {
            VelvetNotifyProjectOpened(result);
            return true;
        }
        if (error)
            *error = result.message;
        // After-Dark error modal (never a system QMessageBox); the current
        // project stays untouched on failure, and a running export is refused
        // with its human-readable explanation.
        const int chosen = AskVelvetModal(
            this, QStringLiteral("无法打开工程"),
            QStringLiteral("%1\n%2").arg(result.fileName, result.reasonText), QString(), {},
            {{QStringLiteral("选择其他工程…"), velvet::AfterDarkRole::Primary, true},
             {QStringLiteral("重试"), velvet::AfterDarkRole::Normal, false},
             {QStringLiteral("取消"), velvet::AfterDarkRole::Normal, false}});
        if (chosen == 0) {
            path = VelvetChooseProjectFile(false, QStringLiteral("打开工程"),
                                           QStringLiteral("MMD Project (*.pmm)"));
            if (path.isEmpty())
                return false;
            continue;
        }
        if (chosen == 1)
            continue; // retry the same path
        return false;
    }
}

void EditorWindow::ShowCommandPalette() {
    if (!velvet_)
        return;
    std::vector<QAction*> list;
    std::set<QAction*> seen;
    for (const auto& [command, action] : menuActions_)
        if (action && action->isVisible() && seen.insert(action).second)
            list.push_back(action);
    for (const auto& [name, action] : actions_)
        if (action && action->isVisible() && seen.insert(action).second)
            list.push_back(action);
    std::sort(list.begin(), list.end(), [](const QAction* a, const QAction* b) {
        return QString::localeAwareCompare(a->text(), b->text()) < 0;
    });
    CommandPalette palette(this, list);
    // W-471/W-474/W-538: CommandPalette and AfterDarkModal each handle Android
    // BACK themselves with a qApp event filter while visible (command_palette.cpp
    // / velvet_widgets.cpp); no application-level QShortcut is installed here.
    if (palette.exec() != QDialog::Accepted || !palette.Chosen())
        return;
    palette.Chosen()->trigger();
}

void EditorWindow::VelvetImportModel() {
    if (!velvet_)
        return;
    const auto path =
        ChooseFile(FileKind::Model, false, QStringLiteral("本地导入"), LocalImportFilter());
    if (path.isEmpty())
        return;
    ImportLocalPath(path);
}

QString EditorWindow::LocalImportFilter() {
    // W-429/S13: the library's local import is models only; projects are
    // opened through "打开工程（.pmm）…" / "打开工程…" (W-29).
    return QStringLiteral("MMD 模型 (*.pmd *.pmx)");
}

void EditorWindow::VelvetOpenProject() {
    if (!velvet_ || velvetProjectBusy_)
        return;
#ifdef __ANDROID__
    // W-429/S12e: an empty workspace shows the After-Dark empty state instead
    // of an empty file dialog; "导入工作区文件夹…" is the primary action.
    if (WorkspaceProjects().isEmpty()) {
        const int chosen = AskVelvetModal(
            // W-489 (W476): unified empty-workspace copy.
            this, QStringLiteral("工作区还没有工程"),
            QStringLiteral("工作区暂无工程，请先导入包含 .pmm 与模型/附件的文件夹。"),
            QStringLiteral(
                "选择包含 .pmm 与模型、附件、贴图的文件夹，导入到应用工作区后再打开工程。"),
            {},
            {{QStringLiteral("导入工作区文件夹…"), velvet::AfterDarkRole::Primary, true},
             {QStringLiteral("取消"), velvet::AfterDarkRole::Normal, false}});
        if (chosen == 0)
            VelvetImportWorkspace();
        return;
    }
#endif
    const QString path = VelvetChooseProjectFile(false, QStringLiteral("打开工程"),
                                                 QStringLiteral("MMD Project (*.pmm)"));
    if (path.isEmpty())
        return;
    VelvetOpenProjectPath(path);
}

void EditorWindow::VelvetImportWorkspace() {
    if (!velvet_ || velvetProjectBusy_)
        return;
    velvetProjectBusy_ = true;
    const QScopeGuard guard([this] { velvetProjectBusy_ = false; });
    QString workspace;
    for (;;) {
        QString error;
        workspace = ImportAndroidWorkspaceFolder(&error);
        if (!workspace.isEmpty())
            break;
        if (error.isEmpty())
            return; // cancelled: silent
        // W356 §3.2: failure -> After-Dark error with retry/cancel.
        const int chosen =
            AskVelvetModal(this, QStringLiteral("导入工作区失败"),
                           QStringLiteral("导入工作区失败：%1").arg(error), QString(), {},
                           {{QStringLiteral("重试"), velvet::AfterDarkRole::Primary, true},
                            {QStringLiteral("取消"), velvet::AfterDarkRole::Normal, false}});
        if (chosen != 0)
            return;
    }
    const QStringList projects = WorkspaceProjects();
    if (projects.isEmpty()) {
        // W356 §3.2: no .pmm in the imported folder.
        AskVelvetModal(this, QStringLiteral("该文件夹没有 .pmm 工程"),
                       QStringLiteral("该文件夹没有 .pmm 工程"), QString(), {},
                       {{QStringLiteral("取消"), velvet::AfterDarkRole::Primary, true}});
        return;
    }
    const QString toast = QStringLiteral("已导入工作区文件夹：%1（%2 个 .pmm）")
                              .arg(QFileInfo(workspace).fileName())
                              .arg(projects.size());
    velvet_->SetImportStatus(toast);
    velvet_->ShowToast(toast);
    // Locate the imported workspace and list its .pmm (do not auto-open).
    velvetProjectBusy_ = false;
    const QString path = VelvetChooseProjectFile(false, QStringLiteral("打开工程"),
                                                 QStringLiteral("MMD Project (*.pmm)"));
    if (!path.isEmpty())
        VelvetOpenProjectPath(path);
}

bool EditorWindow::ImportLocalPath(const QString& path, QString* error) {
    const QFileInfo info(path);
    const QString ext = info.suffix().toLower();
    const auto fail = [&](const QString& message) {
        if (error)
            *error = message;
        if (velvet_)
            velvet_->SetImportStatus(message, true);
        return false;
    };
    if (ext == QStringLiteral("pmm")) {
        // W-429: PMM goes through the same confirmed structured open path (no
        // testing_ bypass); failures are reported by the caller's flow.
        if (!VelvetConfirmUnsavedForOpen(info.fileName()))
            return fail(QStringLiteral("已取消打开工程"));
        const OpenProjectResult result = OpenProjectStructured(Path(path));
        if (!result.ok)
            return fail(result.message);
        VelvetNotifyProjectOpened(result);
        return true;
    }
    if (ext == QStringLiteral("pmd") || ext == QStringLiteral("pmx")) {
        std::string reason;
        const bool ok = Result(session_.ImportModel(Path(path), reason), reason);
        if (!ok)
            return fail(
                QStringLiteral("导入失败：%1 · %2").arg(info.fileName(), JoinReason(reason)));
        if (velvet_) {
            velvet_->SetImportStatus(QStringLiteral("已导入 %1").arg(info.fileName()));
            velvet_->NotifyModelSelected(true);
        }
        velvetModelRectSlot_ = 254;
        Refresh();
        return true;
    }
    return fail(
        QStringLiteral("不支持的文件类型：%1（本地导入支持 PMD / PMX 模型）").arg(info.fileName()));
}

void EditorWindow::RequestVelvetModelRect() {
    if (!velvet_)
        return;
    if (!velvetRectTimer_) {
        velvetRectTimer_ = new QTimer(this);
        velvetRectTimer_->setSingleShot(true);
        velvetRectTimer_->setInterval(120);
        connect(velvetRectTimer_, &QTimer::timeout, this, [this] { UpdateVelvetModelRect(); });
    }
    velvetRectTimer_->start();
}

void EditorWindow::UpdateVelvetModelRect() {
    if (!velvet_ || !viewport_ || !viewportContainer_)
        return;
    const auto slot = session_.Selected().model;
    const QSize hostSize = viewportContainer_->size();
    if (slot == 255 || hostSize.width() < 8 || hostSize.height() < 8) {
        velvet_->SetModelRect(QRectF());
        return;
    }
    std::vector<cpu_bone::ScreenPoint> points;
    std::string reason;
    if (!render::SceneBoneScreenPoints(session_.Runtime(), slot, unsigned(hostSize.width()),
                                       unsigned(hostSize.height()), points, reason, slot)) {
        velvet_->SetModelRect(QRectF());
        return;
    }
    int left = std::numeric_limits<int>::max(), top = left;
    int right = std::numeric_limits<int>::min(), bottom = right;
    for (const auto& point : points) {
        // 393939 is the projection sentinel for "behind the camera".
        if (point.clipW <= 0 || point.x >= 393939 || point.y >= 393939)
            continue;
        left = std::min(left, point.x);
        right = std::max(right, point.x);
        top = std::min(top, point.y);
        bottom = std::max(bottom, point.y);
    }
    if (right <= left || bottom <= top) {
        velvet_->SetModelRect(QRectF());
        return;
    }
    // Bones cover the skeleton; hair, skirt and feet extend past it.
    const qreal padX = std::max<qreal>(28, (right - left) * 0.18);
    const qreal padY = std::max<qreal>(34, (bottom - top) * 0.12);
    const QRectF inHost(left - padX, top - padY, (right - left) + padX * 2,
                        (bottom - top) + padY * 2);
    const QRectF hostRect = viewportContainer_->geometry();
    const qreal sx = hostRect.width() / std::max(1, hostSize.width());
    const qreal sy = hostRect.height() / std::max(1, hostSize.height());
    const QRectF inWindow(hostRect.left() + inHost.left() * sx, hostRect.top() + inHost.top() * sy,
                          inHost.width() * sx, inHost.height() * sy);
    const qreal w = std::max(1, width()), h = std::max(1, height());
    QRectF normalized(inWindow.x() / w, inWindow.y() / h, inWindow.width() / w,
                      inWindow.height() / h);
    normalized = normalized.intersected(QRectF(0, 0, 1, 1));
    if (normalized.width() < 0.04 || normalized.height() < 0.04)
        velvet_->SetModelRect(QRectF());
    else
        velvet_->SetModelRect(normalized);
}

} // namespace mikudancestudio::qt
