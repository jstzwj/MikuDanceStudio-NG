// W-538 / W516-A (0.0.10 P0 "AfterDarkModal 上 BACK 退出 Activity"),
// EditorWindow level, offscreen: opening a project while the Velvet session is
// dirty shows the real After-Dark three-way prompt. Android BACK (Qt::Key_Back)
// delivered to the editor host window (or to an unrelated top-level window)
// closes ONLY the modal, cancels the open, is consumed, and leaves the session,
// project file, window and Velvet stage untouched. No application-level
// Key_Back QShortcut is installed (single mechanism: the modal's own qApp
// event filter while it is visible and active); after the modal closes BACK
// reaches the host again, and the command palette's own qApp filter still
// closes the palette the same way. Three rounds of the modal sequence + palette
// control.
#include "command_palette.hpp"
#include "editor_settings.hpp"
#include "editor_window.hpp"
#include "velvet/velvet_widgets.hpp"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPushButton>
#include <QSet>
#include <QShortcut>
#include <QTemporaryDir>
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

// Unrelated top-level window: keys routed here must still be consumed by the
// visible modal's application-wide filter.
class BackSink final : public QWidget {
public:
    int count = 0;

protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Back)
            ++count;
        event->accept();
    }
};

void SendBackTo(QWidget& target) {
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
    QCoreApplication::sendEvent(&target, &press);
    QApplication::processEvents();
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
    QByteArray bytes;
};

Snapshot Take(EditorWindow& window) {
    Snapshot s;
    auto& session = window.Session();
    s.dirty = session.Dirty();
    s.canUndo = session.CanUndo();
    s.path = Path(session.Path());
    s.models = int(session.Document().models.size());
    QFile file(s.path);
    if (file.open(QIODevice::ReadOnly))
        s.bytes = file.readAll();
    return s;
}

bool Same(const Snapshot& a, const Snapshot& b) {
    return a.dirty == b.dirty && a.canUndo == b.canUndo && a.path == b.path &&
           a.models == b.models && a.bytes == b.bytes && !a.bytes.isEmpty();
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (!(QGuiApplication::platformName() == "offscreen" && argc == 3)) {
        std::cerr << "qt_after_dark_modal_back expects offscreen + <root> <assets>\n";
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
        if (!maker.Save(root / "modal-back-base.pmm") ||
            !maker.Save(root / "modal-back-target.pmm")) {
            std::cerr << "FAIL: save fixture projects\n";
            return 2;
        }
    }
    const QString basePath = Path(root / "modal-back-base.pmm");
    const QString targetPath = Path(root / "modal-back-target.pmm");

    EditorSettingsStore store(QDir(temp.path()).filePath("modal-back.json"));
    EditorWindow window(assets, true, nullptr, std::optional<EditorSettingsStore>(store));
    window.resize(1600, 1000);
    window.show();
    QApplication::processEvents();
    window.EnableVelvetUi();
    QApplication::processEvents();
    auto& session = window.Session();
    CHECK(session.ImportModel(root / "triangle.pmx", reason));
    CHECK(window.Save(root / "modal-back-base.pmm"));
    // Open the saved project once while clean so the Velvet shell lands on the
    // stage (a fresh EnableVelvetUi starts on the entry page).
    {
        QString openError;
        CHECK(window.VelvetOpenProjectPath(basePath, &openError));
        QApplication::processEvents();
        CHECK(window.VelvetUi() && !window.VelvetUi()->Start()->isVisible());
    }
    CHECK(session.SetBone(0, 0, {1, 2, 3}, {0, 0, 0, 1}, reason));
    CHECK(session.Dirty() && session.CanUndo());
    CHECK(Path(session.Path()) == basePath);
    const Snapshot before = Take(window);
    CHECK(before.dirty && before.canUndo && before.models > 0 && !before.bytes.isEmpty());

    // Real modal (no injected modal responder); only the file chooser seam is
    // used to pick the target project without a native dialog.
    window.SetVelvetFileChooser([&](bool, const QString&, const QString&) { return targetPath; });

    BackCounter backCounter;
    window.installEventFilter(&backCounter);

    BackSink sink;
    sink.resize(240, 160);
    sink.show();
    QApplication::processEvents();

    const auto expectUnchanged = [&](const char* tag) {
        CHECK(window.isVisible());
        CHECK(window.VelvetActive());
        CHECK(window.VelvetUi() && !window.VelvetUi()->Start()->isVisible());
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(FindVisibleByObjectName(QStringLiteral("velvet.afterDarkModal")) == nullptr);
        CHECK(Path(session.Path()) == basePath);
        CHECK(Same(before, Take(window)));
        if (!Same(before, Take(window)) || !window.isVisible())
            std::cerr << "  context: " << tag << '\n';
    };

    // 1) Three rounds: dirty open -> real three-way AfterDarkModal -> BACK.
    //    Rounds 0 and 2 route BACK to the editor host; round 1 routes it to an
    //    unrelated top-level window. Only the modal may close.
    for (int round = 0; round < 3; ++round) {
        bool found = false;
        bool visible = false;
        bool activeModal = false;
        int shortcutCount = -1;
        QStringList labels;
        QTimer::singleShot(0, [&] {
            QWidget* raw = FindVisibleByObjectName(QStringLiteral("velvet.afterDarkModal"));
            if (!raw) {
                ++failures;
                std::cerr << "FAIL: AfterDarkModal did not appear (round " << round << ")\n";
                return;
            }
            found = true;
            visible = raw->isVisible();
            activeModal = QApplication::activeModalWidget() == raw;
            shortcutCount = ApplicationBackShortcutCount();
            auto* modal = static_cast<velvet::AfterDarkModal*>(raw);
            for (int i = 0; i < 3; ++i)
                if (QPushButton* b = modal->ActionButton(i))
                    labels << b->text();
            if (round == 1)
                SendBackTo(sink);
            else
                SendBackTo(window);
        });
        QString error;
        const bool opened = window.VelvetOpenProjectPath(targetPath, &error);
        QApplication::processEvents();
        CHECK(!opened);
        CHECK(error.contains(QStringLiteral("已取消打开工程")));
        CHECK(found);
        CHECK(visible);
        CHECK(activeModal);
        CHECK(shortcutCount == 0); // single mechanism: no app-level QShortcut
        CHECK(labels.size() == 3 && labels.value(0) == QStringLiteral("保存并继续") &&
              labels.value(1) == QStringLiteral("不保存，继续打开") &&
              labels.value(2) == QStringLiteral("取消"));
        expectUnchanged("after BACK on modal");
        // BACK was consumed by the modal: neither the host nor the sink saw it.
        CHECK(backCounter.count == 0);
        CHECK(sink.count == 0);
        // Once the modal is gone BACK reaches its target again.
        SendBackTo(window);
        CHECK(backCounter.count == 1);
        backCounter.count = 0;
        if (round == 1) {
            SendBackTo(sink);
            CHECK(sink.count == 1);
            sink.count = 0;
        }
        expectUnchanged("after BACK with modal closed");
    }

    // 2) ESC control: the three-way prompt still cancels on Esc (no BACK).
    {
        bool found = false;
        QTimer::singleShot(0, [&] {
            QWidget* raw = FindVisibleByObjectName(QStringLiteral("velvet.afterDarkModal"));
            if (!raw) {
                ++failures;
                std::cerr << "FAIL: AfterDarkModal did not appear (Esc control)\n";
                return;
            }
            found = true;
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QCoreApplication::sendEvent(raw, &press);
            QApplication::processEvents();
        });
        QString error;
        CHECK(!window.VelvetOpenProjectPath(targetPath, &error));
        QApplication::processEvents();
        CHECK(found);
        CHECK(error.contains(QStringLiteral("已取消打开工程")));
        expectUnchanged("after Esc on modal");
        CHECK(backCounter.count == 0);
    }

    // 3) Command palette control after the modal filters: BACK still closes the
    //    palette (its own qApp filter), no app-level QShortcut, no command run.
    {
        bool found = false;
        int shortcutCount = -1;
        QTimer::singleShot(0, [&] {
            QWidget* palette = FindVisibleByObjectName(QStringLiteral("editor.commandPalette"));
            if (!palette) {
                ++failures;
                std::cerr << "FAIL: command palette did not open\n";
                return;
            }
            found = true;
            shortcutCount = ApplicationBackShortcutCount();
            SendBackTo(window);
        });
        window.ShowCommandPalette();
        QApplication::processEvents();
        CHECK(found);
        CHECK(shortcutCount == 0);
        expectUnchanged("after BACK on palette");
        CHECK(backCounter.count == 0);
        SendBackTo(window);
        CHECK(backCounter.count == 1);
        backCounter.count = 0;
    }

    // 4) The modal sequence still works after the palette round.
    {
        bool found = false;
        QTimer::singleShot(0, [&] {
            QWidget* raw = FindVisibleByObjectName(QStringLiteral("velvet.afterDarkModal"));
            if (!raw) {
                ++failures;
                std::cerr << "FAIL: AfterDarkModal did not appear (final round)\n";
                return;
            }
            found = true;
            SendBackTo(window);
        });
        QString error;
        CHECK(!window.VelvetOpenProjectPath(targetPath, &error));
        QApplication::processEvents();
        CHECK(found);
        expectUnchanged("after final BACK on modal");
        CHECK(backCounter.count == 0);
    }

    window.SetVelvetFileChooser({});
    window.removeEventFilter(&backCounter);
    const int result = failures ? 1 : 0;
    if (failures)
        std::cerr << "qt_after_dark_modal_back FAIL (" << failures << ")\n";
    else
        std::cout << "qt_after_dark_modal_back PASS\n";
    return result;
}
