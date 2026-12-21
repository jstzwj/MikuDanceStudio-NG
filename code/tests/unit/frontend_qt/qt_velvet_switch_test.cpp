// W372/W375: classic <-> Velvet switching keeps the same EditorWindow/session
// (document, dirty, undo stack, selection) and persists uiMode; startup honors
// the saved mode.
#include "editor_window.hpp"
#include "editor_settings.hpp"
#include "velvet/velvet_widgets.hpp"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMenuBar>
#include <QMenu>
#include <QPalette>
#include <QTemporaryDir>
#include <QWidget>

#include <iostream>
#include <string>

using namespace mikudancestudio;

namespace {
bool HasAncestorNamed(QWidget* widget, const char* name) {
    for (QWidget* w = widget; w; w = w->parentWidget())
        if (w->objectName() == QLatin1String(name))
            return true;
    return false;
}
} // namespace

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    CHECK(QGuiApplication::platformName() == "offscreen" && argc == 3);
    const auto root = std::filesystem::absolute(argv[1]);
    const auto assets = std::filesystem::absolute(argv[2]);
    QTemporaryDir temp;
    CHECK(temp.isValid());
    const QString settingsPath = QDir(temp.path()).filePath("editor.json");
    qt::EditorSettingsStore store(settingsPath);

    {
        qt::EditorWindow window(assets, true, nullptr,
                                std::optional<qt::EditorSettingsStore>(store));
        window.resize(1600, 1000);
        window.show();
        QApplication::processEvents();
        std::string reason;
        CHECK(window.Session().ImportModel(root / "triangle.pmx", reason));
        CHECK(window.Save(root / "switch-base.pmm"));
        CHECK(window.Session().SetBone(0, 0, {1, 2, 3}, {0, 0, 0, 1}, reason));
        CHECK(window.Session().Dirty() && window.Session().CanUndo());
        const auto path = window.Session().Path();
        const auto revision = window.Session().Revision();
        const auto models = window.Session().Document().models.size();
        const auto selected = window.Session().Selected().model;
        CHECK(models == 1 && selected != 255);
        CHECK(!window.VelvetActive());
        // W-402 structural baseline of the classic shell before any switch:
        // visible menu bar, visible classic viewport container and palette.
        auto* container = window.findChild<QWidget*>(QStringLiteral("editor.viewportContainer"));
        CHECK(container != nullptr && container->isVisible());
        CHECK(container->width() > 0 && container->height() > 0);
        CHECK(window.menuBar() && window.menuBar()->isVisible());
        CHECK(!HasAncestorNamed(container, "velvet.shell"));
        const QColor classicWindowColor = window.palette().color(QPalette::Window);
        const bool classicAutoFill = window.autoFillBackground();
        CHECK(container->parentWidget() != nullptr);

        // classic -> Velvet: same session, uiMode persisted as velvet.
        window.EnableVelvetUi();
        QApplication::processEvents();
        CHECK(window.VelvetActive());
        CHECK(window.windowTitle().contains(QStringLiteral("Velvet")));
        CHECK(window.menuBar() && !window.menuBar()->isVisible());
        CHECK(window.VelvetUi() && HasAncestorNamed(container, "velvet.shell"));
        CHECK(container->isVisible() && container->width() > 0 && container->height() > 0);
        CHECK(window.RenderWindow() && window.RenderWindow()->isVisible());
        CHECK(window.Session().Path() == path);
        CHECK(window.Session().Revision() == revision);
        CHECK(window.Session().Dirty());
        CHECK(window.Session().CanUndo());
        CHECK(window.Session().Document().models.size() == models);
        CHECK(window.Session().Selected().model == selected);
        QString diagnostic;
        CHECK(store.Load(diagnostic).uiMode == QStringLiteral("velvet"));

        // Velvet -> classic: same session, uiMode persisted as classic.
        window.DisableVelvetUi();
        QApplication::processEvents();
        CHECK(!window.VelvetActive());
        // W-402: classic shell is visible again and owns a visible, non-empty
        // viewport container; the palette/title are restored and no Velvet
        // shell remains (structural regression for the black classic body).
        CHECK(window.VelvetUi() == nullptr);
        CHECK(window.findChild<QWidget*>(QStringLiteral("velvet.shell")) == nullptr);
        CHECK(window.menuBar() && window.menuBar()->isVisible());
        CHECK(container == window.findChild<QWidget*>(QStringLiteral("editor.viewportContainer")));
        CHECK(container->isVisible() && container->width() > 0 && container->height() > 0);
        CHECK(!HasAncestorNamed(container, "velvet.shell"));
        CHECK(container->parentWidget() != nullptr && container->parentWidget()->isVisible());
        CHECK(window.RenderWindow() != nullptr);
        CHECK(window.palette().color(QPalette::Window) == classicWindowColor);
        CHECK(window.autoFillBackground() == classicAutoFill);
        // The title is recomputed from the session on Refresh(); the classic
        // title must no longer advertise Velvet and must keep the project name.
        CHECK(!window.windowTitle().contains(QStringLiteral("Velvet")));
        CHECK(window.windowTitle().contains(QStringLiteral("switch-base.pmm")));
        CHECK(window.Session().Path() == path);
        CHECK(window.Session().Revision() == revision);
        CHECK(window.Session().Dirty());
        CHECK(window.Session().CanUndo());
        CHECK(window.Session().Document().models.size() == models);
        CHECK(window.Session().Selected().model == selected);
        CHECK(store.Load(diagnostic).uiMode == QStringLiteral("classic"));

        // And back again without losing anything.
        window.EnableVelvetUi();
        QApplication::processEvents();
        CHECK(window.VelvetActive());
        CHECK(window.Session().Path() == path && window.Session().Dirty() &&
              window.Session().CanUndo());
        CHECK(store.Load(diagnostic).uiMode == QStringLiteral("velvet"));

        // W-402 in-process round trips: three full cycles must keep the classic
        // shell visible (menu bar + viewport container + restored palette/title)
        // and the same session every time; no leftover Velvet shell.
        for (int cycle = 0; cycle < 3; ++cycle) {
            window.DisableVelvetUi();
            QApplication::processEvents();
            CHECK(!window.VelvetActive());
            CHECK(window.findChild<QWidget*>(QStringLiteral("velvet.shell")) == nullptr);
            CHECK(window.menuBar() && window.menuBar()->isVisible());
            CHECK(container->isVisible() && container->width() > 0 && container->height() > 0);
            CHECK(!HasAncestorNamed(container, "velvet.shell"));
            CHECK(container->parentWidget() != nullptr && container->parentWidget()->isVisible());
            CHECK(window.palette().color(QPalette::Window) == classicWindowColor);
            CHECK(!window.windowTitle().contains(QStringLiteral("Velvet")));
            CHECK(window.windowTitle().contains(QStringLiteral("switch-base.pmm")));
            CHECK(window.Session().Path() == path && window.Session().Dirty() &&
                  window.Session().CanUndo());

            window.EnableVelvetUi();
            QApplication::processEvents();
            CHECK(window.VelvetActive());
            CHECK(window.menuBar() && !window.menuBar()->isVisible());
            CHECK(window.VelvetUi() && HasAncestorNamed(container, "velvet.shell"));
            CHECK(container->isVisible() && container->width() > 0 && container->height() > 0);
            CHECK(window.Session().Path() == path && window.Session().Dirty() &&
                  window.Session().CanUndo());
        }
    }

    // CS-01..CS-06 (W-388): the classic NG application menu's first entry
    // "切换到新界面（Velvet）" is a real QAction that switches to the Velvet
    // STAGE (never the entry page), keeps the same session/undo/dirty, does not
    // write the project or prompt, stops playback and persists uiMode +
    // firstRunSeen. An explicit switch lands on the stage even for an empty
    // classic project.
    {
        qt::EditorWindow legacy(assets, true, nullptr,
                                std::optional<qt::EditorSettingsStore>(store));
        legacy.resize(1600, 1000);
        legacy.show();
        QApplication::processEvents();
        std::string reason;
        CHECK(legacy.Session().ImportModel(root / "triangle.pmx", reason));
        CHECK(legacy.Save(root / "ng-switch.pmm"));
        CHECK(legacy.Session().SetBone(0, 0, {1, 2, 3}, {0, 0, 0, 1}, reason));
        CHECK(legacy.Session().Dirty() && legacy.Session().CanUndo());
        const auto path = legacy.Session().Path();
        const auto models = legacy.Session().Document().models.size();
        const auto selected = legacy.Session().Selected().model;
        QFile before(path);
        CHECK(before.open(QIODevice::ReadOnly));
        const QByteArray bytesBefore = before.readAll();
        before.close();
        std::string playReason;
        const bool playing = legacy.Session().Play(playReason);
        CHECK(playing && legacy.Session().Playing());

        auto* switchAction = legacy.findChild<QAction*>(QStringLiteral("ng.switchToVelvet"));
        CHECK(switchAction != nullptr);
        auto* ngMenu = legacy.findChild<QMenu*>(QStringLiteral("menu.application"));
        CHECK(ngMenu != nullptr);
        if (ngMenu)
            CHECK(!ngMenu->actions().isEmpty() && ngMenu->actions().first() == switchAction);
        if (switchAction) {
            CHECK(switchAction->isVisible());
            CHECK(switchAction->text().contains(QStringLiteral("Velvet")));
            switchAction->trigger();
            QApplication::processEvents();
        }
        CHECK(legacy.VelvetActive());
        CHECK(legacy.UiMode() == QStringLiteral("velvet"));
        auto* velvet = legacy.VelvetUi();
        CHECK(velvet != nullptr);
        if (velvet) {
            CHECK(!velvet->Start()->isVisible()); // explicit switch never lands on entry
            CHECK(velvet->Chrome() && velvet->Chrome()->isVisible());
        }
        CHECK(!legacy.Session().Playing()); // playback stops and is not auto-resumed
        CHECK(legacy.Session().Path() == path);
        CHECK(legacy.Session().Dirty() && legacy.Session().CanUndo());
        CHECK(legacy.Session().Document().models.size() == models);
        CHECK(legacy.Session().Selected().model == selected);
        QFile after(path);
        CHECK(after.open(QIODevice::ReadOnly));
        CHECK(after.readAll() == bytesBefore); // no save prompt / no document write
        after.close();
        QString diagnostic;
        const auto saved = store.Load(diagnostic);
        CHECK(saved.uiMode == QStringLiteral("velvet"));
        CHECK(saved.firstRunSeen);
        // Triggering again while already in Velvet is a no-op.
        if (switchAction) {
            switchAction->trigger();
            QApplication::processEvents();
        }
        CHECK(legacy.VelvetActive());
    }
    {
        // CS-03: an empty classic project (never saved, firstRunSeen=false)
        // still lands on the empty Velvet stage on an explicit switch.
        QTemporaryDir emptyDir;
        CHECK(emptyDir.isValid());
        qt::EditorSettingsStore freshStore(QDir(emptyDir.path()).filePath("editor.json"));
        qt::EditorWindow empty(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(freshStore));
        empty.resize(1600, 1000);
        empty.show();
        QApplication::processEvents();
        CHECK(!empty.VelvetActive() && empty.Session().Path().empty());
        auto* switchAction = empty.findChild<QAction*>(QStringLiteral("ng.switchToVelvet"));
        CHECK(switchAction != nullptr);
        if (switchAction) {
            switchAction->trigger();
            QApplication::processEvents();
        }
        CHECK(empty.VelvetActive());
        auto* velvet = empty.VelvetUi();
        CHECK(velvet != nullptr);
        if (velvet) {
            CHECK(!velvet->Start()->isVisible());
            CHECK(velvet->Chrome() && velvet->Chrome()->isVisible());
        }
        CHECK(empty.Session().Path().empty());
        // Restore the shared store for the startup-honors checks below.
        qt::EditorWindow restore(assets, true, nullptr,
                                 std::optional<qt::EditorSettingsStore>(store));
        restore.ApplyStartupUiMode(false, QString());
        CHECK(restore.VelvetActive());
    }

    // Startup honors the persisted mode; an explicit --ui still overrides it.
    {
        qt::EditorWindow second(assets, true, nullptr,
                                std::optional<qt::EditorSettingsStore>(store));
        second.ApplyStartupUiMode(false, QString());
        CHECK(second.VelvetActive());
        second.DisableVelvetUi();
        QApplication::processEvents();
        QString diagnostic;
        CHECK(store.Load(diagnostic).uiMode == QStringLiteral("classic"));
    }
    {
        qt::EditorWindow third(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(store));
        third.ApplyStartupUiMode(false, QString());
        CHECK(!third.VelvetActive());
        third.ApplyStartupUiMode(true, QStringLiteral("velvet"));
        CHECK(third.VelvetActive());
    }

    std::cout << "qt_velvet_switch PASS\n";
    return 0;
}
