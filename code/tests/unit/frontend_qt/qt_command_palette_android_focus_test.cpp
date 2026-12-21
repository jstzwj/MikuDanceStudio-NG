// W-569: offscreen regression for the Android command-palette initial-focus
// policy. On Android the palette must not programmatically focus its filter
// line edit on open: that requests the IME while it is still not visible, and
// BACK during that window can finish the Activity before Qt receives Key_Back.
// This test constructs the palette with autoFocusFilter=false (the Android
// policy) on Windows, so the behaviour is covered on every platform, while the
// default (desktop) policy is checked to still focus the filter.
#include "command_palette.hpp"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTest>
#include <QTimer>
#include <functional>
#include <iostream>
#include <memory>
#include <vector>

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

void SendBackTo(QWidget& target) {
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
    QCoreApplication::sendEvent(&target, &press);
    QApplication::processEvents();
}

QLineEdit* Filter(CommandPalette& palette) {
    return palette.findChild<QLineEdit*>(QStringLiteral("commandPalette.filter"));
}

QListWidget* List(CommandPalette& palette) {
    return palette.findChild<QListWidget*>(QStringLiteral("commandPalette.list"));
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QWidget host;
    host.resize(1000, 700);
    auto* hostInput = new QLineEdit(&host);
    hostInput->setObjectName(QStringLiteral("host.input"));
    hostInput->setGeometry(10, 10, 220, 32);
    host.show();
    QApplication::processEvents();
    BackCounter backToHost;
    hostInput->installEventFilter(&backToHost);
    int triggered = 0;
    auto* save = new QAction(QStringLiteral("Save"), &host);
    QObject::connect(save, &QAction::triggered, [&triggered] { ++triggered; });
    auto* physics = new QAction(QStringLiteral("Physics"), &host);
    QObject::connect(physics, &QAction::triggered, [&triggered] { ++triggered; });
    std::vector<QAction*> actions = {save, physics};

    // --- Android policy: first show does not move keyboard focus to the
    // filter; BACK delivered to the filter child, the dialog or the host only
    // closes the palette and never triggers a command. ------------------------
    {
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        auto* filter = Filter(palette);
        CHECK(filter != nullptr);
        CHECK(palette.isVisible());
        CHECK(filter && !filter->hasFocus());
        CHECK(QApplication::focusWidget() != filter);
        // The dialog itself (not the line edit) holds focus so Esc/Back keep
        // reaching this dialog's Qt key handling even without the qApp filter.
        CHECK(QApplication::focusWidget() == &palette);
        const int before = backToHost.count;
        if (filter)
            SendBackTo(*filter);
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Rejected));
        CHECK(palette.Chosen() == nullptr);
        CHECK(triggered == 0);
        CHECK(backToHost.count == before);
    }
    {
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        const int before = backToHost.count;
        SendBackTo(palette);
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Rejected));
        CHECK(triggered == 0);
        CHECK(backToHost.count == before);
    }
    {
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        const int before = backToHost.count;
        SendBackTo(*hostInput);
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Rejected));
        CHECK(palette.Chosen() == nullptr);
        CHECK(triggered == 0);
        CHECK(backToHost.count == before); // consumed by the visible palette
    }

    // --- Android policy: a real mouse/touch click on the filter moves focus
    // there; typing, filtering, clearing and BACK/Esc from the text field are
    // unchanged. This is the verified IME-visible path. -----------------------
    {
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        auto* filter = Filter(palette);
        auto* list = List(palette);
        CHECK(filter && list);
        if (filter && list) {
            QTest::mouseClick(filter, Qt::LeftButton);
            QApplication::processEvents();
            CHECK(filter->hasFocus());
            CHECK(QApplication::focusWidget() == filter);
            CHECK(list->count() == 2);
            QTest::keyClicks(filter, QStringLiteral("phy"));
            QApplication::processEvents();
            CHECK(filter->text() == QStringLiteral("phy"));
            CHECK(list->count() == 1);
            QTest::keyClick(filter, Qt::Key_Back);
            QApplication::processEvents();
        }
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Rejected));
        CHECK(palette.Chosen() == nullptr);
        CHECK(triggered == 0);
    }
    {
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        auto* filter = Filter(palette);
        CHECK(filter != nullptr);
        if (filter) {
            filter->setFocus();
            QTest::keyClick(filter, Qt::Key_Escape);
            QApplication::processEvents();
        }
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Rejected));
        CHECK(triggered == 0);
    }
    {
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        QTest::mouseClick(palette.CloseButton(), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Rejected));
        CHECK(palette.Chosen() == nullptr);
        CHECK(triggered == 0);
    }

    // --- F1 (W-590): Android policy keeps the initial focus on the dialog,
    // not the filter. Up/Down must still move the visible-list selection and
    // Return/Enter must accept the current entry (or the first one when no
    // row is current); the caller triggers the chosen action after exec(). ----
    {
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        auto* list = List(palette);
        CHECK(list != nullptr);
        CHECK(QApplication::focusWidget() == &palette);
        if (list) {
            CHECK(list->count() == 2);
            CHECK(list->currentRow() == 0);
            QTest::keyClick(&palette, Qt::Key_Down);
            QApplication::processEvents();
            CHECK(list->currentRow() == 1);
            QTest::keyClick(&palette, Qt::Key_Down);
            QApplication::processEvents();
            CHECK(list->currentRow() == 1); // clamped at the last row
            QTest::keyClick(&palette, Qt::Key_Up);
            QApplication::processEvents();
            CHECK(list->currentRow() == 0);
            QTest::keyClick(&palette, Qt::Key_Up);
            QApplication::processEvents();
            CHECK(list->currentRow() == 0); // clamped at the first row
            CHECK(palette.isVisible());
            QTest::keyClick(&palette, Qt::Key_Down);
            QApplication::processEvents();
            CHECK(list->currentRow() == 1);
            QTest::keyClick(&palette, Qt::Key_Return);
            QApplication::processEvents();
        }
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Accepted));
        CHECK(palette.Chosen() == physics);
        CHECK(triggered == 0); // CommandPalette accepts; the caller triggers it
        if (palette.Chosen())
            palette.Chosen()->trigger();
        CHECK(triggered == 1);
        triggered = 0;
    }
    {
        // No current row: Return falls back to the first visible entry. ------
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        auto* list = List(palette);
        CHECK(list != nullptr);
        if (list) {
            list->setCurrentRow(-1);
            CHECK(list->currentRow() == -1);
            QTest::keyClick(&palette, Qt::Key_Return);
            QApplication::processEvents();
        }
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Accepted));
        CHECK(palette.Chosen() == save);
        CHECK(triggered == 0);
    }
    {
        // Enter on an empty result list does nothing (palette stays open).
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        auto* filter = Filter(palette);
        auto* list = List(palette);
        CHECK(filter && list);
        if (filter && list) {
            filter->setText(QStringLiteral("zzz"));
            QApplication::processEvents();
            CHECK(list->count() == 0);
            palette.setFocus(Qt::OtherFocusReason);
            QApplication::processEvents();
            CHECK(QApplication::focusWidget() == &palette);
            QTest::keyClick(&palette, Qt::Key_Down);
            QTest::keyClick(&palette, Qt::Key_Up);
            QTest::keyClick(&palette, Qt::Key_Return);
            QApplication::processEvents();
            CHECK(palette.isVisible());
            CHECK(palette.Chosen() == nullptr);
            CHECK(triggered == 0);
        }
    }
    {
        // Tab reaches the filter from the dialog-focused state; typing there
        // still filters and Enter runs the first match through QLineEdit's
        // returnPressed path (not the new dialog keyPressEvent). -------------
        CommandPalette palette(&host, actions, false);
        palette.show();
        QApplication::processEvents();
        auto* filter = Filter(palette);
        auto* list = List(palette);
        CHECK(filter && list);
        CHECK(QApplication::focusWidget() == &palette);
        int tabs = 0;
        while (filter && QApplication::focusWidget() != filter && tabs < 6) {
            auto* focused = QApplication::focusWidget();
            QTest::keyClick(focused ? focused : static_cast<QWidget*>(&palette), Qt::Key_Tab);
            QApplication::processEvents();
            ++tabs;
        }
        if (filter && QApplication::focusWidget() != filter)
            std::cerr << "Tab did not reach the filter (focus="
                      << (QApplication::focusWidget()
                              ? QApplication::focusWidget()->objectName().toStdString()
                              : "null")
                      << ", tabs=" << tabs << ")\n";
        CHECK(QApplication::focusWidget() == filter);
        if (filter && list && QApplication::focusWidget() == filter) {
            QTest::keyClicks(filter, QStringLiteral("sav"));
            QApplication::processEvents();
            CHECK(filter->text() == QStringLiteral("sav"));
            CHECK(list->count() == 1);
            QTest::keyClick(filter, Qt::Key_Down);
            QTest::keyClick(filter, Qt::Key_Up);
            QApplication::processEvents();
            CHECK(list->currentRow() == 0); // filter eventFilter owns arrows
            QTest::keyClick(filter, Qt::Key_Return);
            QApplication::processEvents();
        }
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Accepted));
        CHECK(palette.Chosen() == save);
        CHECK(triggered == 0);
    }

    // --- Android policy under exec(): BACK routed to the host window closes
    // the modal palette, clears the modal stack, is consumed, and no longer
    // leaks to the host after the palette object is gone. ---------------------
    {
        auto palette = std::make_unique<CommandPalette>(&host, actions, false);
        const int before = backToHost.count;
        QTimer::singleShot(0, [&] {
            QApplication::processEvents();
            SendBackTo(*hostInput);
        });
        CHECK(palette->exec() == int(QDialog::Rejected));
        QApplication::processEvents();
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(triggered == 0);
        CHECK(backToHost.count == before); // consumed while open
        palette.reset();
        QApplication::processEvents();
        SendBackTo(*hostInput);
        CHECK(backToHost.count == before + 1); // no leak after destruction
    }

    // --- Desktop default unchanged: constructor without the policy argument
    // still focuses the filter on open, and BACK from there closes. -------------
    {
        CommandPalette palette(&host, actions);
        palette.show();
        QApplication::processEvents();
        auto* filter = Filter(palette);
        CHECK(filter != nullptr);
        if (filter) {
            CHECK(filter->hasFocus());
            QTest::keyClick(filter, Qt::Key_Back);
            QApplication::processEvents();
        }
        CHECK(!palette.isVisible());
        CHECK(palette.result() == int(QDialog::Rejected));
        CHECK(palette.Chosen() == nullptr);
        CHECK(triggered == 0);
    }

    if (failures) {
        std::cerr << "qt_command_palette_android_focus FAIL (" << failures << ")\n";
        return 1;
    }
    std::cout << "qt_command_palette_android_focus PASS\n";
    return 0;
}
