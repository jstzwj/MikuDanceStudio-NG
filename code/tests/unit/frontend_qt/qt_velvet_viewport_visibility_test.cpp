// W-591 (0.0.10 P0 "面板取消/返回后视口黑屏" regression), EditorWindow level,
// offscreen. Real-device root cause: after the command palette / panel paths the
// embedded `mmd.viewport` QWindow could stay hidden while its container widget
// was still visible, so the compositor presented an empty stage. The client fix
// (EditorWindow::EnsureViewportWindowShown, called from Refresh()/Tick()) shows
// and raises the QWindow whenever the container is visible and the window is
// hidden — and must not force it when the whole editor is hidden/background.
//
// This test is independent from the client's qt_velvet_mode W591 block and from
// UI增援's palette/modal tests: it asserts the viewport/viewportContainer/Chrome
// visibility invariant across the P0 interaction sequences:
//   - command palette opened by the real EditorWindow::ShowCommandPalette() and
//     closed by Android BACK delivered to the host, 3 rounds (still visible
//     while the modal exec runs too);
//   - dirty project open -> real After-Dark three-way modal -> BACK cancels;
//   - Velvet entry -> ShowStage, and entry -> VelvetOpenProjectPath(base);
//   - Velvet "more" menu (responder seam) and project menu (Esc) interactions;
//   - forced QWindow hide seam: Refresh() and Tick() re-show it; a hidden editor
//     (window.hide()) is never force-shown by Refresh(); re-showing restores it.
// A visible-flag assertion cannot prove the Android surface/compositor content
// (real-device evidence stays with the client); it pins the Qt-side regression.
#include "command_palette.hpp"
#include "editor_settings.hpp"
#include "editor_window.hpp"
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QSet>
#include <QShortcut>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QWidget>

#include <filesystem>
#include <functional>
#include <iostream>
#include <optional>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::qt;

namespace {
int failures = 0;
int checks = 0;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

void SendBackTo(QWidget& target) {
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
    QCoreApplication::sendEvent(&target, &press);
    QApplication::processEvents();
}

CommandPalette* FindPalette() {
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (w && w->isVisible() && w->objectName() == QStringLiteral("editor.commandPalette"))
            return static_cast<CommandPalette*>(w);
    }
    return nullptr;
}

QWidget* FindVisibleByObjectName(const QString& name) {
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (w && w->isVisible() && w->objectName() == name)
            return w;
    }
    return nullptr;
}

int ApplicationBackShortcutCount() {
    QSet<QShortcut*> seen;
    for (QWidget* w : QApplication::allWidgets()) {
        for (QShortcut* shortcut : w->findChildren<QShortcut*>()) {
            if (shortcut->isEnabled() && shortcut->context() == Qt::ApplicationShortcut &&
                shortcut->key() == QKeySequence(Qt::Key_Back))
                seen.insert(shortcut);
        }
    }
    return int(seen.size());
}

struct Snapshot {
    bool dirty = false;
    bool canUndo = false;
    QString path;
    int models = 0;
    int selectedModel = -1;
    QByteArray bytes;
};

Snapshot Take(EditorWindow& window) {
    Snapshot s;
    auto& session = window.Session();
    s.dirty = session.Dirty();
    s.canUndo = session.CanUndo();
    s.path = Path(session.Path());
    s.models = int(session.Document().models.size());
    s.selectedModel = session.Selected().model;
    QFile file(s.path);
    if (file.open(QIODevice::ReadOnly))
        s.bytes = file.readAll();
    return s;
}

bool Same(const Snapshot& a, const Snapshot& b) {
    return a.dirty == b.dirty && a.canUndo == b.canUndo && a.path == b.path &&
           a.models == b.models && a.selectedModel == b.selectedModel && a.bytes == b.bytes &&
           !a.bytes.isEmpty();
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (!(QGuiApplication::platformName() == "offscreen" && argc == 3)) {
        std::cerr << "qt_velvet_viewport_visibility expects offscreen + <root> <assets>\n";
        return 2;
    }
    const auto root = std::filesystem::absolute(argv[1]);
    const auto assets = std::filesystem::absolute(argv[2]);
    std::string reason;
    QTemporaryDir temp;
    if (!temp.isValid()) {
        std::cerr << "FAIL: temporary dir\n";
        return 2;
    }

    {
        EditorWindow maker(assets, true);
        if (!maker.Session().ImportModel(root / "triangle.pmx", reason)) {
            std::cerr << "FAIL: import triangle.pmx: " << reason << '\n';
            return 2;
        }
        if (!maker.Save(root / "viewport-base.pmm") || !maker.Save(root / "viewport-target.pmm")) {
            std::cerr << "FAIL: save fixture projects\n";
            return 2;
        }
    }
    const QString basePath = Path(root / "viewport-base.pmm");
    const QString targetPath = Path(root / "viewport-target.pmm");

    EditorSettingsStore store(QDir(temp.path()).filePath("viewport-visibility.json"));
    EditorWindow window(assets, true, nullptr, std::optional<EditorSettingsStore>(store));
    window.resize(1600, 1000);
    window.show();
    QApplication::processEvents();
    window.EnableVelvetUi();
    QApplication::processEvents();
    auto& session = window.Session();
    CHECK(session.ImportModel(root / "triangle.pmx", reason));
    CHECK(window.Save(root / "viewport-base.pmm"));
    // Open the saved project once while clean so the Velvet shell lands on the
    // stage (a fresh EnableVelvetUi starts on the entry page).
    {
        QString openError;
        CHECK(window.VelvetOpenProjectPath(basePath, &openError));
        QApplication::processEvents();
        CHECK(window.VelvetUi() && !window.VelvetUi()->Start()->isVisible());
    }
    CHECK(window.VelvetActive());
    const Snapshot clean = Take(window);
    CHECK(clean.models > 0 && !clean.dirty && !clean.bytes.isEmpty());

    // Every stage-state assertion goes through this probe: the window, the
    // embedded QWindow (RenderWindow), its container widget and the Velvet
    // Chrome/Start state must agree, and the viewport must have a real size.
    auto assertStageViewport = [&](const char* tag) {
        CHECK(window.isVisible());
        CHECK(window.VelvetActive());
        auto* vp = window.RenderWindow();
        CHECK(vp != nullptr);
        if (!vp)
            return;
        const bool vpVisible = vp->isVisible();
        const QSize vpSize = vp->size();
        CHECK(vpVisible);
        CHECK(vpSize.width() > 0 && vpSize.height() > 0);
        auto* container = window.findChild<QWidget*>(QStringLiteral("editor.viewportContainer"));
        CHECK(container != nullptr);
        bool containerVisible = false;
        QSize containerSize;
        if (container) {
            containerVisible = container->isVisible();
            containerSize = container->size();
            CHECK(containerVisible);
            CHECK(containerSize.width() > 0 && containerSize.height() > 0);
            CHECK(container->parentWidget() != nullptr && container->parentWidget()->isVisible());
        }
        CHECK(window.VelvetUi() != nullptr);
        bool chromeVisible = false;
        bool startVisible = true;
        if (window.VelvetUi()) {
            if (auto* chrome = window.VelvetUi()->Chrome()) {
                chromeVisible = chrome->isVisible();
                CHECK(chromeVisible);
            } else {
                CHECK(false);
            }
            CHECK(window.VelvetUi()->Start() != nullptr);
            if (window.VelvetUi()->Start()) {
                startVisible = window.VelvetUi()->Start()->isVisible();
                CHECK(!startVisible);
            }
        }
        QTextStream(stdout) << "viewport-check " << tag
                            << " windowVisible=" << (window.isVisible() ? "yes" : "no")
                            << " vpVisible=" << (vpVisible ? "yes" : "no")
                            << " vpSize=" << vpSize.width() << "x" << vpSize.height()
                            << " vpExposed=" << (vp->isExposed() ? "yes" : "no")
                            << " containerVisible=" << (containerVisible ? "yes" : "no")
                            << " containerSize=" << containerSize.width() << "x"
                            << containerSize.height()
                            << " chromeVisible=" << (chromeVisible ? "yes" : "no")
                            << " startVisible=" << (startVisible ? "yes" : "no") << "\n";
        if (!vpVisible || vpSize.isEmpty())
            QTextStream(stdout) << "VIEWPORT-HIDDEN after " << tag << "\n";
    };

    // Baseline: the stage after the clean open must already show a live viewport.
    assertStageViewport("baseline stage after clean open");

    // 1) Command palette: real ShowCommandPalette() (nested exec), Android BACK
    //    delivered to the editor host closes only the palette. 3 rounds; the
    //    viewport must stay visible while the palette is open and afterwards.
    for (int round = 0; round < 3; ++round) {
        bool found = false;
        bool vpVisibleDuringPalette = false;
        QSize vpSizeDuringPalette;
        QTimer::singleShot(0, [&] {
            CommandPalette* palette = FindPalette();
            if (!palette) {
                ++failures;
                std::cerr << "FAIL: palette did not open (round " << round << ")\n";
                return;
            }
            found = true;
            if (auto* vp = window.RenderWindow()) {
                vpVisibleDuringPalette = vp->isVisible();
                vpSizeDuringPalette = vp->size();
            }
            SendBackTo(window);
        });
        window.ShowCommandPalette();
        QApplication::processEvents();
        CHECK(found);
        CHECK(vpVisibleDuringPalette && !vpSizeDuringPalette.isEmpty());
        CHECK(FindPalette() == nullptr);
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(ApplicationBackShortcutCount() == 0);
        CHECK(Same(clean, Take(window)));
        assertStageViewport("after palette BACK");
    }

    // 2) Entry -> stage: the viewport must come back visible and non-empty.
    window.VelvetUi()->ShowEntry();
    QApplication::processEvents();
    CHECK(window.VelvetUi()->Start()->isVisible());
    window.VelvetUi()->ShowStage();
    QApplication::processEvents();
    assertStageViewport("ShowEntry -> ShowStage");

    // 3) Entry -> open a clean project through the Velvet path.
    window.VelvetUi()->ShowEntry();
    QApplication::processEvents();
    CHECK(window.VelvetUi()->Start()->isVisible());
    {
        QString openError;
        CHECK(window.VelvetOpenProjectPath(basePath, &openError));
        QApplication::processEvents();
        CHECK(openError.isEmpty());
    }
    CHECK(Same(clean, Take(window)));
    assertStageViewport("ShowEntry -> VelvetOpenProjectPath(base)");

    // 4) Velvet "more" menu through the test responder (cancel) keeps the stage.
    window.SetVelvetMenuResponder([](const QStringList&) { return -1; });
    window.ShowVelvetMenu();
    QApplication::processEvents();
    CHECK(!velvet::AfterDarkMenu::AnyOpen());
    CHECK(Same(clean, Take(window)));
    assertStageViewport("ShowVelvetMenu responder cancel");

    // 5) Project menu (real AfterDarkMenu, closed with Esc) keeps the stage.
    {
        // ShowVelvetMenu above arms a 200 ms anti re-entry guard.
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < 240)
            QApplication::processEvents(QEventLoop::AllEvents, 10);
        bool menuSeen = false;
        QTimer::singleShot(0, [&] {
            QWidget* menu = FindVisibleByObjectName(QStringLiteral("velvet.afterDarkMenu"));
            if (!menu)
                return;
            menuSeen = true;
            QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QCoreApplication::sendEvent(menu, &esc);
            QApplication::processEvents();
        });
        window.ShowVelvetProjectMenu();
        QApplication::processEvents();
        CHECK(menuSeen);
        CHECK(!velvet::AfterDarkMenu::AnyOpen());
        CHECK(Same(clean, Take(window)));
        assertStageViewport("ShowVelvetProjectMenu -> Esc");
    }

    // 6) Forced-hide seam (client W606): the viewport QWindow hidden while its
    //    container stays visible is restored by Refresh() and by Tick().
    {
        auto* vp = window.RenderWindow();
        CHECK(vp != nullptr);
        if (vp) {
            vp->hide();
            QApplication::processEvents();
            CHECK(!vp->isVisible());
            window.Refresh();
            QApplication::processEvents();
            CHECK(vp->isVisible());
            assertStageViewport("forced hide -> Refresh");

            vp->hide();
            QApplication::processEvents();
            CHECK(!vp->isVisible());
            window.Tick(0.016);
            QApplication::processEvents();
            CHECK(vp->isVisible());
            assertStageViewport("forced hide -> Tick");

            vp->hide();
            QApplication::processEvents();
            window.EnsureViewportWindowShown();
            QApplication::processEvents();
            CHECK(vp->isVisible());
            assertStageViewport("forced hide -> EnsureViewportWindowShown");
        }
    }

    // 7) Hidden editor (background): Refresh() must NOT force the viewport back
    //    while the container/parent is hidden; re-showing the window restores it.
    {
        auto* vp = window.RenderWindow();
        CHECK(vp != nullptr);
        window.hide();
        QApplication::processEvents();
        const bool hiddenAfterHide = !vp->isVisible();
        QTextStream(stdout) << "hidden-editor: vpVisibleAfterWindowHide="
                            << (vp->isVisible() ? "yes" : "no") << "\n";
        CHECK(hiddenAfterHide);
        window.Refresh();
        QApplication::processEvents();
        CHECK(!vp->isVisible());
        CHECK(!window.isVisible());
        window.show();
        QApplication::processEvents();
        window.Refresh();
        QApplication::processEvents();
        CHECK(window.isVisible());
        assertStageViewport("hide editor -> Refresh (no force) -> show + Refresh");
    }

    // 8) Dirty three-way modal (real AfterDarkModal, only the file chooser seam
    //    is injected) -> BACK cancels: the viewport must still be visible.
    CHECK(session.SetBone(0, 0, {1, 2, 3}, {0, 0, 0, 1}, reason));
    CHECK(session.Dirty() && session.CanUndo());
    const Snapshot dirtyBefore = Take(window);
    CHECK(dirtyBefore.dirty && dirtyBefore.path == basePath);
    window.SetVelvetFileChooser([&](bool, const QString&, const QString&) { return targetPath; });
    for (int round = 0; round < 2; ++round) {
        bool found = false;
        QTimer::singleShot(0, [&] {
            QWidget* raw = FindVisibleByObjectName(QStringLiteral("velvet.afterDarkModal"));
            if (!raw) {
                ++failures;
                std::cerr << "FAIL: AfterDarkModal did not appear (round " << round << ")\n";
                return;
            }
            found = true;
            SendBackTo(window);
        });
        QString error;
        const bool opened = window.VelvetOpenProjectPath(targetPath, &error);
        QApplication::processEvents();
        CHECK(!opened);
        CHECK(error.contains(QStringLiteral("已取消打开工程")));
        CHECK(found);
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(FindVisibleByObjectName(QStringLiteral("velvet.afterDarkModal")) == nullptr);
        CHECK(Same(dirtyBefore, Take(window)));
        assertStageViewport("dirty three-way modal BACK (cancel)");
    }

    QTextStream(stdout) << "qt_velvet_viewport_visibility checks=" << checks << " fail=" << failures
                        << "\n";
    return failures == 0 ? 0 : 1;
}
