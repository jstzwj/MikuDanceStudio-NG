#include "editor_window.hpp"
#include "editor_window_layout.hpp"

#include "command_palette.hpp"
#include "velvet/velvet_widgets.hpp"

#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"

#include <QAction>
#include <QCursor>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QScreen>
#include <QScrollBar>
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
} // namespace

void EditorWindow::EnableVelvetUi() {
    if (velvet_)
        return;
    uiMode_ = QStringLiteral("velvet");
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
    velvet_->onNewProject = [this] {
        if (!ConfirmUnsaved())
            return;
        std::string reason;
        if (Result(session_.New(reason), reason))
            mediaInterrupted_ = false;
        Refresh();
        if (velvet_)
            velvet_->ShowStage();
    };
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
    SaveSettings();
}

void EditorWindow::DisableVelvetUi() {
    if (!velvet_)
        return;
    if (!fullScreen_)
        velvetSize_ = size();
    if (viewportContainer_) {
        // Hand the native surface back to the classic canvas before the shell
        // (and its shortcut objects) are destroyed.
        viewportContainer_->setParent(canvas_);
        viewportContainer_->show();
        viewportContainer_->lower();
    }
    if (velvetRectTimer_) {
        velvetRectTimer_->stop();
        delete velvetRectTimer_;
        velvetRectTimer_ = nullptr;
    }
    delete velvet_;
    velvet_ = nullptr;
    velvetDock_ = -1;
    if (menuBar())
        menuBar()->show();
    if (canvas_)
        canvas_->show();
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
    if (viewport_ && viewportContainer_)
        viewport_->resize(std::max(1, viewportContainer_->width()),
                          std::max(1, viewportContainer_->height()));
    uiMode_ = QStringLiteral("classic");
    SaveSettings();
}

void EditorWindow::ApplyStartupUiMode(bool explicitUi, const QString& requested) {
    if (explicitUi)
        uiMode_ = requested == QStringLiteral("velvet") ? QStringLiteral("velvet")
                                                        : QStringLiteral("classic");
    if (uiMode_ == QStringLiteral("velvet")) {
        EnableVelvetUi();
        return;
    }
    // An explicit --ui=classic also sticks, so the next start honours the last
    // choice. Without --ui the stored value was already loaded by the ctor.
    if (explicitUi)
        SaveSettings();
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
    if (!velvet_)
        return;
    QMenu menu(this);
    menu.setObjectName("editor.velvetMenu");
    menu.setAttribute(Qt::WA_DeleteOnClose, false);
    QAction* palette = menu.addAction(QStringLiteral("命令面板…"));
    palette->setShortcut(QKeySequence(QStringLiteral("Ctrl+K")));
    QAction* library = menu.addAction(QStringLiteral("模型库…"));
    QAction* render = menu.addAction(QStringLiteral("渲染与导出…"));
    menu.addSeparator();
    QAction* classic = menu.addAction(QStringLiteral("切换经典界面"));
    QAction* exit = menu.addAction(QStringLiteral("退出"));
    QAction* chosen = menu.exec(QCursor::pos());
    if (chosen == palette)
        ShowCommandPalette();
    else if (chosen == library && velvet_)
        velvet_->OpenLibrary();
    else if (chosen == render && velvet_)
        velvet_->OpenRender();
    else if (chosen == classic)
        DisableVelvetUi();
    else if (chosen == exit)
        close();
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
    return QStringLiteral("MMD 模型与工程 (*.pmd *.pmx *.pmm);;MMD 模型 (*.pmd *.pmx);;"
                          "MMD 工程 (*.pmm)");
}

void EditorWindow::VelvetOpenProject() {
    const auto path = ChooseFile(FileKind::Project, false, QStringLiteral("打开工程"),
                                 QStringLiteral("MMD Project (*.pmm)"));
    if (!path.isEmpty())
        ImportLocalPath(path);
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
        if (session_.Dirty() && !ConfirmUnsaved())
            return fail(QStringLiteral("已取消打开工程"));
        if (!Open(Path(path)))
            return fail(QStringLiteral("打开工程失败：%1 · %2").arg(info.fileName(), LastError()));
        if (velvet_) {
            velvet_->SetImportStatus(QStringLiteral("已打开工程 %1").arg(info.fileName()));
            velvet_->ShowStage();
        }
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
    return fail(QStringLiteral("不支持的文件类型：%1（本地导入支持 PMD / PMX 模型与 PMM 工程）")
                    .arg(info.fileName()));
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
