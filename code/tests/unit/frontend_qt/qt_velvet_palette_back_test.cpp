// W-484/W430 (0.0.10 P0 regression), EditorWindow level, offscreen:
// in-process "classic -> Velvet" (ng.switchToVelvet) then open the command
// palette, close it with the visible button, reopen it and deliver Android
// BACK (Qt::Key_Back) to the editor host window. Only the palette may close:
// the EditorWindow stays visible and in Velvet, the key is consumed while the
// palette is open, the editor session (path/dirty/undo/models/selection/file
// bytes) is unchanged, no command runs, no nested/leftover modal remains and
// the palette's single BACK mechanism is the qApp event filter (no extra
// ApplicationShortcut). After the palette closes BACK is no longer swallowed.
// Three rounds, an Esc control and a cold direct-Velvet control are covered.
#include "editor_window.hpp"
#include "editor_settings.hpp"
#include "command_palette.hpp"
#include "velvet/velvet_widgets.hpp"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenuBar>
#include <QPushButton>
#include <QSet>
#include <QShortcut>
#include <QTemporaryDir>
#include <QTest>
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
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

// Counts Back presses that actually reach the EditorWindow. While the palette
// is open its qApp filter must consume them; after it closes they must arrive.
class BackCounter final : public QObject {
public:
    int count = 0;
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::KeyPress &&
            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Back)
            ++count;
        return false;
    }
};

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

// Enabled application-wide Key_Back shortcuts alive right now. The palette must
// not install one (single mechanism = its qApp event filter).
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

struct Probe {
    bool found = false;
    bool activeModal = false;
    bool closeButtonOk = false;
    int appBackShortcuts = -1;
};
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (!(QGuiApplication::platformName() == "offscreen" && argc == 3)) {
        std::cerr << "qt_velvet_palette_back expects offscreen + <root> <assets>\n";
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
        if (!maker.Save(root / "palette-back-base.pmm")) {
            std::cerr << "FAIL: save fixture project\n";
            return 2;
        }
    }

    EditorSettingsStore store(QDir(temp.path()).filePath("palette-back.json"));
    EditorWindow window(assets, true, nullptr, std::optional<EditorSettingsStore>(store));
    window.resize(1600, 1000);
    window.show();
    QApplication::processEvents();
    window.EnableVelvetUi(); // helper only to reach the classic path below
    window.DisableVelvetUi();
    QApplication::processEvents();
    CHECK(!window.VelvetActive());

    auto& session = window.Session();
    CHECK(session.ImportModel(root / "triangle.pmx", reason));
    CHECK(window.Save(root / "palette-back-base.pmm"));
    const QString basePath = Path(root / "palette-back-base.pmm");
    CHECK(session.SetBone(0, 0, {1, 2, 3}, {0, 0, 0, 1}, reason));
    CHECK(session.Dirty() && session.CanUndo());

    // Every QAction trigger is counted: closing the palette must not run any.
    QSet<QAction*> connected;
    int triggeredActions = 0;
    const auto watchActions = [&] {
        for (QAction* action : window.findChildren<QAction*>()) {
            if (!action || connected.contains(action))
                continue;
            connected.insert(action);
            QObject::connect(action, &QAction::triggered,
                             [&triggeredActions] { ++triggeredActions; });
        }
    };

    // 1) In-process classic -> Velvet through the NG application menu action
    //    (the path that produced the W430 BACK race on the tablet).
    auto* switchAction = window.findChild<QAction*>(QStringLiteral("ng.switchToVelvet"));
    CHECK(switchAction != nullptr);
    if (switchAction)
        switchAction->trigger();
    QApplication::processEvents();
    CHECK(window.VelvetActive());
    CHECK(window.isVisible());
    CHECK(window.menuBar() && !window.menuBar()->isVisible());
    CHECK(window.VelvetUi() && window.VelvetUi()->Chrome() &&
          window.VelvetUi()->Chrome()->isVisible());
    CHECK(window.VelvetUi() && !window.VelvetUi()->Start()->isVisible());
    watchActions();
    Snapshot before = Take(window);
    CHECK(before.dirty && before.canUndo && before.models > 0 && !before.bytes.isEmpty());

    BackCounter backCounter;
    window.installEventFilter(&backCounter);

    const auto expectClean = [&](const char* tag) {
        CHECK(FindPalette() == nullptr);
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(!velvet::AfterDarkMenu::AnyOpen());
        CHECK(window.isVisible());
        CHECK(window.VelvetActive());
        CHECK(window.VelvetUi() && !window.VelvetUi()->Start()->isVisible());
        CHECK(Same(before, Take(window)));
        CHECK(triggeredActions == 0);
        if (FindPalette() || !window.isVisible() || !Same(before, Take(window)))
            std::cerr << "  context: " << tag << '\n';
    };

    // Opens the real EditorWindow::ShowCommandPalette() (nested exec) and runs
    // `act` on the palette from inside that event loop.
    const auto WithPalette = [&](const std::function<void(CommandPalette&)>& act, Probe& probe) {
        QTimer::singleShot(0, [&] {
            CommandPalette* palette = FindPalette();
            if (!palette) {
                ++failures;
                std::cerr << "FAIL: palette did not open\n";
                return;
            }
            probe.found = true;
            probe.activeModal = QApplication::activeModalWidget() == palette;
            probe.appBackShortcuts = ApplicationBackShortcutCount();
            QPushButton* close = palette->CloseButton();
            probe.closeButtonOk = close && close->isVisible() && close->isEnabled() &&
                                  close->objectName() == QStringLiteral("commandPalette.close") &&
                                  close->accessibleName() == QStringLiteral("关闭命令面板") &&
                                  close->width() >= 44 && close->height() >= 44;
            act(*palette);
        });
        window.ShowCommandPalette();
        QApplication::processEvents();
    };

    // 2) Three rounds of the W430 sequence: button-close, reopen, BACK to the host.
    for (int round = 0; round < 3; ++round) {
        Probe closeProbe;
        WithPalette(
            [&](CommandPalette& palette) {
                QTest::mouseClick(palette.CloseButton(), Qt::LeftButton);
                QApplication::processEvents();
            },
            closeProbe);
        CHECK(closeProbe.found);
        CHECK(closeProbe.activeModal);
        CHECK(closeProbe.appBackShortcuts == 0);
        CHECK(closeProbe.closeButtonOk);
        CHECK(backCounter.count == 0);
        expectClean("after close button");

        Probe backProbe;
        WithPalette([&](CommandPalette&) { SendBackTo(window); }, backProbe);
        CHECK(backProbe.found);
        CHECK(backProbe.activeModal);
        CHECK(backProbe.appBackShortcuts == 0);
        // BACK was consumed by the open palette: the EditorWindow never saw it.
        CHECK(backCounter.count == 0);
        expectClean("after BACK to host");

        // Once the palette is gone BACK is no longer swallowed.
        SendBackTo(window);
        CHECK(backCounter.count == 1);
        backCounter.count = 0;
        expectClean("after BACK with palette closed");
    }

    // 3) Esc control closes the palette the same way.
    {
        Probe escProbe;
        WithPalette(
            [&](CommandPalette& palette) {
                QTest::keyClick(&palette, Qt::Key_Escape);
                QApplication::processEvents();
            },
            escProbe);
        CHECK(escProbe.found);
        CHECK(escProbe.activeModal);
        CHECK(escProbe.appBackShortcuts == 0);
        expectClean("after Esc");
        CHECK(backCounter.count == 0);
    }

    // 4) Direct Velvet control (cold Velvet window, no in-process switch):
    //    button-close then reopen + 1.7s-delayed BACK to the host.
    {
        EditorSettingsStore directStore(QDir(temp.path()).filePath("palette-back-direct.json"));
        EditorWindow direct(assets, true, nullptr, std::optional<EditorSettingsStore>(directStore));
        direct.resize(1600, 1000);
        direct.show();
        QApplication::processEvents();
        direct.EnableVelvetUi();
        QApplication::processEvents();
        CHECK(direct.VelvetActive());
        QString openError;
        CHECK(direct.VelvetOpenProjectPath(basePath, &openError));
        QApplication::processEvents();
        CHECK(direct.Session().SetBone(0, 0, {1, 2, 3}, {0, 0, 0, 1}, reason));
        CHECK(direct.Session().Dirty() && direct.Session().CanUndo());
        CHECK(Path(direct.Session().Path()) == basePath);
        CHECK(direct.VelvetUi() && !direct.VelvetUi()->Start()->isVisible());
        CHECK(direct.isVisible());

        BackCounter directBack;
        direct.installEventFilter(&directBack);
        Snapshot directBefore = Take(direct);

        int directTriggered = 0;
        QSet<QAction*> directConnected;
        for (QAction* action : direct.findChildren<QAction*>()) {
            if (!action || directConnected.contains(action))
                continue;
            directConnected.insert(action);
            QObject::connect(action, &QAction::triggered,
                             [&directTriggered] { ++directTriggered; });
        }

        const auto WithDirectPalette = [&](const std::function<void(CommandPalette&)>& act) {
            QTimer::singleShot(0, [&] {
                CommandPalette* palette = FindPalette();
                if (!palette) {
                    ++failures;
                    std::cerr << "FAIL: direct palette did not open\n";
                    return;
                }
                CHECK(QApplication::activeModalWidget() == palette);
                CHECK(ApplicationBackShortcutCount() == 0);
                act(*palette);
            });
            direct.ShowCommandPalette();
            QApplication::processEvents();
        };
        const auto expectDirectClean = [&] {
            CHECK(FindPalette() == nullptr);
            CHECK(QApplication::activeModalWidget() == nullptr);
            CHECK(!velvet::AfterDarkMenu::AnyOpen());
            CHECK(direct.isVisible());
            CHECK(direct.VelvetActive());
            CHECK(Same(directBefore, Take(direct)));
            CHECK(directTriggered == 0);
        };

        WithDirectPalette([&](CommandPalette& palette) {
            CHECK(palette.CloseButton() != nullptr);
            if (palette.CloseButton())
                QTest::mouseClick(palette.CloseButton(), Qt::LeftButton);
            QApplication::processEvents();
        });
        expectDirectClean();

        WithDirectPalette(
            [&](CommandPalette&) { QTimer::singleShot(1700, [&direct] { SendBackTo(direct); }); });
        CHECK(directBack.count == 0);
        expectDirectClean();
    }

    window.removeEventFilter(&backCounter);
    const int result = failures ? 1 : 0;
    if (failures)
        std::cerr << "qt_velvet_palette_back FAIL (" << failures << ")\n";
    else
        std::cout << "qt_velvet_palette_back PASS\n";
    return result;
}
