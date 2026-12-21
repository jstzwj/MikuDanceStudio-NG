// W-468: AfterDarkMenu is a single-active popup. Rapid repeated taps used to
// stack menus and nested QEventLoops; re-entrant ExecAt/OpenAt while a menu is
// open/closing must be ignored, a repeated Choose/reject must not crash, and
// the active marker must be cleared on hide, ExecAt completion and destruction.
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTimer>
#include <QWidget>

#include <iostream>

using namespace mikudancestudio;
using namespace mikudancestudio::qt;

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {
QVector<velvet::VelvetMenuEntry> TwoItems() {
    return {{QStringLiteral("命令面板…"), QString(), false, false},
            {QStringLiteral("退出"), QString(), false, false}};
}

void PressItem(velvet::AfterDarkMenu& menu, int index) {
    const QPointF pos = menu.ItemRect(index).center();
    QMouseEvent press(QEvent::MouseButtonPress, pos, menu.mapToGlobal(pos.toPoint()),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&menu, &press);
}

void PressKey(velvet::AfterDarkMenu& menu, int key) {
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
    QCoreApplication::sendEvent(&menu, &press);
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    CHECK(QGuiApplication::platformName() == "offscreen");
    QWidget parent;
    parent.resize(1600, 900);
    parent.show();
    QApplication::processEvents();

    // 1) Only one menu may be open; a second open/exec request is ignored.
    {
        velvet::AfterDarkMenu m1(&parent);
        m1.SetItems(TwoItems());
        velvet::AfterDarkMenu m2(&parent);
        m2.SetItems(TwoItems());
        m1.OpenAt(QPoint(100, 100));
        QApplication::processEvents();
        CHECK(m1.isVisible());
        CHECK(velvet::AfterDarkMenu::AnyOpen());
        m2.OpenAt(QPoint(200, 200));
        QApplication::processEvents();
        CHECK(!m2.isVisible());
        CHECK(m2.ExecAt(QPoint(200, 200)) == -1);
        CHECK(!m2.isVisible());
        CHECK(m1.isVisible() && velvet::AfterDarkMenu::AnyOpen());
        // Re-entrant ExecAt on the already visible menu must not nest a loop.
        CHECK(m1.ExecAt(QPoint(100, 100)) == -1);
        CHECK(m1.isVisible());

        // 2) Repeated Choose / mouse presses: the first choice wins, the
        // popup hides, the active marker clears, further presses are ignored.
        PressItem(m1, 0);
        QApplication::processEvents();
        CHECK(m1.Chosen() == 0);
        CHECK(!m1.isVisible());
        CHECK(!velvet::AfterDarkMenu::AnyOpen());
        PressItem(m1, 1);
        QApplication::processEvents();
        CHECK(m1.Chosen() == 0);
        CHECK(!velvet::AfterDarkMenu::AnyOpen());
        // A closed menu cannot be re-opened or re-executed.
        CHECK(m1.ExecAt(QPoint(100, 100)) == -1);
        m1.OpenAt(QPoint(100, 100));
        CHECK(!m1.isVisible());
    }
    CHECK(!velvet::AfterDarkMenu::AnyOpen());

    // 3) Escape rejects; repeated Escape is harmless; the marker is cleared.
    {
        velvet::AfterDarkMenu m(&parent);
        m.SetItems(TwoItems());
        m.OpenAt(QPoint(300, 300));
        QApplication::processEvents();
        CHECK(m.isVisible() && velvet::AfterDarkMenu::AnyOpen());
        PressKey(m, Qt::Key_Escape);
        QApplication::processEvents();
        CHECK(!m.isVisible());
        CHECK(m.Chosen() == -1);
        CHECK(!velvet::AfterDarkMenu::AnyOpen());
        PressKey(m, Qt::Key_Escape);
        CHECK(!velvet::AfterDarkMenu::AnyOpen());
    }

    // 4) ExecAt runs one nested loop: while it is open a re-entrant ExecAt on
    // another menu returns immediately and does not open a second menu.
    {
        velvet::AfterDarkMenu m(&parent);
        m.SetItems(TwoItems());
        int nestedResult = 0;
        bool nestedVisible = true;
        bool anyOpenDuringNested = false;
        QTimer::singleShot(0, &parent, [&] {
            velvet::AfterDarkMenu other(&parent);
            other.SetItems(TwoItems());
            anyOpenDuringNested = velvet::AfterDarkMenu::AnyOpen();
            nestedResult = other.ExecAt(QPoint(50, 50));
            nestedVisible = other.isVisible();
            PressItem(m, 1);
        });
        const int chosen = m.ExecAt(QPoint(400, 300));
        QApplication::processEvents();
        CHECK(chosen == 1);
        CHECK(nestedResult == -1);
        CHECK(!nestedVisible);
        CHECK(anyOpenDuringNested);
        CHECK(!velvet::AfterDarkMenu::AnyOpen());
        CHECK(!m.isVisible());
    }

    // 5) A menu destroyed while open must clear the active marker (QPointer).
    {
        auto* m = new velvet::AfterDarkMenu(&parent);
        m->SetItems(TwoItems());
        m->OpenAt(QPoint(500, 400));
        QApplication::processEvents();
        CHECK(m->isVisible() && velvet::AfterDarkMenu::AnyOpen());
        delete m;
        QApplication::processEvents();
        CHECK(!velvet::AfterDarkMenu::AnyOpen());
    }

    // 6) Repeated open/choose cycles never leave a menu behind.
    for (int i = 0; i < 5; ++i) {
        velvet::AfterDarkMenu m(&parent);
        m.SetItems(TwoItems());
        QTimer::singleShot(0, &parent, [&m] { PressItem(m, 0); });
        CHECK(m.ExecAt(QPoint(100, 100 + i * 10)) == 0);
        CHECK(!m.isVisible());
        CHECK(!velvet::AfterDarkMenu::AnyOpen());
        QApplication::processEvents();
    }

    std::puts("W-468 AfterDarkMenu single-active + reentry guards passed");
    return 0;
}
