// W403 command palette close regression (offscreen, no Android runtime).
// Covers: visible accessible close button (>=44), click/Esc/Back close without
// executing a command, no residual modal/window, keyboard input not swallowed,
// filter/arrow/Enter execution unchanged, reopen cycles and small/tablet sizes.
// W-430: Back routed to another window while the palette is open (Android
// after an in-process classic -> Velvet switch) still closes the palette and is
// consumed; after the palette closes Back reaches the host again.
// NOTE: clicking outside the palette (scrim) is NOT implemented yet (UI W411);
// no assertion for it here until product/UI lands that behaviour.
#include "command_palette.hpp"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTest>
#include <QTimer>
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

struct Fixture {
    QAction* save = nullptr;
    QAction* physics = nullptr;
    QAction* physicsReset = nullptr;
    QAction* ray = nullptr;
    QAction* toon = nullptr;
    std::vector<QAction*> actions;
    int saveCount = 0;
    int physicsCount = 0;
    int physicsResetCount = 0;
    int rayCount = 0;
    int toonCount = 0;

    QAction* Make(QWidget* parent, const QString& text, int* counter) {
        auto* action = new QAction(text, parent);
        QObject::connect(action, &QAction::triggered, [counter] { ++*counter; });
        return action;
    }
    explicit Fixture(QWidget* parent) {
        save = Make(parent, QStringLiteral("保存"), &saveCount);
        physics = Make(parent, QStringLiteral("物理演算"), &physicsCount);
        physicsReset = Make(parent, QStringLiteral("物理重置"), &physicsResetCount);
        ray = Make(parent, QStringLiteral("渲染路径"), &rayCount);
        toon = Make(parent, QStringLiteral("卡通着色"), &toonCount);
        actions = {save, physics, physicsReset, ray, toon};
    }
    bool NoActionTriggered() const {
        return saveCount == 0 && physicsCount == 0 && physicsResetCount == 0 && rayCount == 0 &&
               toonCount == 0;
    }
};

std::unique_ptr<CommandPalette> Open(QWidget* parent, Fixture& fixture) {
    auto palette = std::make_unique<CommandPalette>(parent, fixture.actions);
    palette->show();
    QApplication::processEvents();
    return palette;
}

QLineEdit* Filter(CommandPalette& palette) {
    return palette.findChild<QLineEdit*>(QStringLiteral("commandPalette.filter"));
}

QListWidget* List(CommandPalette& palette) {
    return palette.findChild<QListWidget*>(QStringLiteral("commandPalette.list"));
}

// Counts Back presses that actually reach the host widget. A palette that
// consumes Back while open must keep this count unchanged; once it closes the
// count must advance again (no global leak).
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

// A real top-level window (unrelated to the palette/host) that counts Back key
// presses that actually reach it. Used to check app-wide Back consumption only
// happens while the palette is visible.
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

bool Inside(const QWidget& child, const QWidget& ancestor) {
    const QRect rect(child.mapTo(&ancestor, QPoint(0, 0)), child.size());
    return ancestor.rect().contains(rect);
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QWidget host;
    host.resize(1600, 900);
    auto* hostInput = new QLineEdit(&host);
    hostInput->setObjectName("host.input");
    hostInput->setGeometry(24, 24, 240, 36);
    host.show();
    QApplication::processEvents();
    Fixture fixture(&host);
    BackCounter backCounter;
    hostInput->installEventFilter(&backCounter);
    // Sanity: with no palette open, Back reaches the host widget.
    SendBackTo(*hostInput);
    CHECK(backCounter.count == 1);

    // --- CP-01: visible, enabled, accessible close button >= 44 logical px. ---
    {
        auto palette = Open(&host, fixture);
        auto* close = palette->CloseButton();
        CHECK(close != nullptr);
        if (!close) {
            std::cerr << "cp_close FAIL (no close button)\n";
            return 1;
        }
        CHECK(close->objectName() == QStringLiteral("commandPalette.close"));
        CHECK(close->accessibleName() == QStringLiteral("关闭命令面板"));
        CHECK(close->text().contains(QStringLiteral("关闭")));
        CHECK(close->minimumWidth() >= 44 && close->minimumHeight() >= 44);
        CHECK(close->focusPolicy() == Qt::StrongFocus);
        CHECK(close->isVisible() && close->isEnabled());
        CHECK(close->width() >= 44 && close->height() >= 44);
        CHECK(Inside(*close, *palette));
        auto* filter = Filter(*palette);
        auto* list = List(*palette);
        CHECK(filter != nullptr && list != nullptr);
        if (filter) {
            const QRect filterRect(filter->mapTo(palette.get(), QPoint(0, 0)), filter->size());
            const QRect closeRect(close->mapTo(palette.get(), QPoint(0, 0)), close->size());
            CHECK(!closeRect.intersects(filterRect));
            // The close button lives in the top header row, above the filter
            // and list, so a soft keyboard covering the lower area cannot hide it.
            CHECK(closeRect.bottom() <= filterRect.top());
        }
        QTest::mouseClick(close, Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(palette->result() == int(QDialog::Rejected));
        CHECK(fixture.NoActionTriggered());
        CHECK(QApplication::activeModalWidget() == nullptr);
    }

    // --- CP-03: Esc closes without executing anything. ---
    {
        auto palette = Open(&host, fixture);
        auto* filter = Filter(*palette);
        CHECK(filter != nullptr);
        if (filter) {
            filter->setFocus();
            QTest::keyClick(filter, Qt::Key_Escape);
            QApplication::processEvents();
        }
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(fixture.NoActionTriggered());
        CHECK(QApplication::activeModalWidget() == nullptr);
    }

    // --- CP-04: Android Back (Qt::Key_Back) closes via reject, no command. ---
    {
        auto palette = Open(&host, fixture);
        QTest::keyClick(palette.get(), Qt::Key_Back);
        QApplication::processEvents();
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(palette->result() == int(QDialog::Rejected));
        CHECK(fixture.NoActionTriggered());
    }
    {
        // Back arriving at the focused filter line edit must also close.
        auto palette = Open(&host, fixture);
        auto* filter = Filter(*palette);
        CHECK(filter != nullptr);
        if (filter) {
            filter->setFocus();
            QTest::keyClick(filter, Qt::Key_Back);
            QApplication::processEvents();
        }
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(fixture.NoActionTriggered());
    }

    // --- CP-07/CP-08: typing goes to the filter; filter + arrows + Enter are
    // unchanged; a closing gesture never executes a command. ------------------
    {
        auto palette = Open(&host, fixture);
        auto* filter = Filter(*palette);
        auto* list = List(*palette);
        CHECK(filter && list);
        if (filter && list) {
            filter->setFocus();
            // QTest::keyClicks only maps ASCII keys; set the CJK filter through
            // the same textChanged path a real IME commit uses.
            palette->SetFilter(QStringLiteral("物理"));
            QApplication::processEvents();
            CHECK(filter->text() == QStringLiteral("物理"));
            CHECK(palette->VisibleCount() == 2);
            const QStringList visible = palette->VisibleTexts();
            CHECK(visible.size() == 2 && visible[0].contains(QStringLiteral("物理演算")) &&
                  visible[1].contains(QStringLiteral("物理重置")));
            CHECK(list->currentRow() == 0);
            QTest::keyClick(filter, Qt::Key_Down);
            QApplication::processEvents();
            CHECK(list->currentRow() == 1);
            QTest::keyClick(filter, Qt::Key_Up);
            QApplication::processEvents();
            CHECK(list->currentRow() == 0);
            CHECK(fixture.NoActionTriggered());
            // Enter executes the selected visible entry once (Chosen set, accepted).
            QTest::keyClick(filter, Qt::Key_Return);
            QApplication::processEvents();
            CHECK(palette->Chosen() == fixture.physics);
            CHECK(!palette->isVisible());
            CHECK(palette->result() == int(QDialog::Accepted));
            CHECK(
                fixture
                    .NoActionTriggered()); // the window shell triggers Chosen(); the palette does not
        }
    }
    {
        // Filtering then closing with the close button never picks the item.
        auto palette = Open(&host, fixture);
        auto* filter = Filter(*palette);
        CHECK(filter != nullptr);
        if (filter) {
            filter->setFocus();
            palette->SetFilter(QStringLiteral("保存"));
            QApplication::processEvents();
            CHECK(palette->VisibleCount() == 1);
        }
        QTest::mouseClick(palette->CloseButton(), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(fixture.NoActionTriggered());
    }

    // --- CP-06/CP-10: three open/close cycles (button, Esc, Back), no residue,
    // no stuck modal state, and the host still receives keyboard input. --------
    {
        for (int cycle = 0; cycle < 3; ++cycle) {
            auto palette = Open(&host, fixture);
            auto* filter = Filter(*palette);
            CHECK(filter != nullptr);
            if (!filter)
                continue;
            filter->setFocus();
            QTest::keyClicks(filter, QStringLiteral("abc"));
            QApplication::processEvents();
            CHECK(filter->text() == QStringLiteral("abc"));
            if (cycle == 0)
                QTest::mouseClick(palette->CloseButton(), Qt::LeftButton);
            else if (cycle == 1)
                QTest::keyClick(palette.get(), Qt::Key_Escape);
            else
                QTest::keyClick(palette.get(), Qt::Key_Back);
            QApplication::processEvents();
            CHECK(!palette->isVisible());
            CHECK(palette->Chosen() == nullptr);
            CHECK(QApplication::activeModalWidget() == nullptr);
            CHECK(fixture.NoActionTriggered());
        }
        hostInput->clear();
        hostInput->setFocus();
        QTest::keyClicks(hostInput, QStringLiteral("xy"));
        QApplication::processEvents();
        CHECK(hostInput->text().contains(QStringLiteral("xy")));
        CHECK(fixture.NoActionTriggered());
    }

    // --- W-430: Back routed to the host window while the palette is open still
    // closes the palette and is consumed, not left for the Activity. ----------
    {
        auto palette = Open(&host, fixture);
        const int before = backCounter.count;
        SendBackTo(*hostInput);
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(palette->result() == int(QDialog::Rejected));
        CHECK(fixture.NoActionTriggered());
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(backCounter.count == before); // consumed by the palette

        // Hidden but still alive (the stack object between reject() and
        // destruction): Back must already pass through to the host again.
        SendBackTo(*hostInput);
        CHECK(backCounter.count == before + 1);
    }

    // --- W-430: nested exec() sequence as on the device: open palette, close
    // with the visible button, reopen, then Back arrives ~1.5s later at the
    // host window (not the palette window). Must close the palette and be
    // consumed; after close Back reaches the host. -----------------------------
    {
        auto palette = std::make_unique<CommandPalette>(&host, fixture.actions);
        QTimer::singleShot(0, palette.get(), [p = palette.get()] {
            QTest::mouseClick(p->CloseButton(), Qt::LeftButton);
        });
        CHECK(palette->exec() == int(QDialog::Rejected));
        QApplication::processEvents();
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(fixture.NoActionTriggered());
        CHECK(QApplication::activeModalWidget() == nullptr);
        palette.reset();
        const int afterFirstClose = backCounter.count;
        SendBackTo(*hostInput);
        CHECK(backCounter.count == afterFirstClose + 1);

        auto reopened = std::make_unique<CommandPalette>(&host, fixture.actions);
        const int before = backCounter.count;
        QTimer::singleShot(0, [hostInput] {
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
            QCoreApplication::sendEvent(hostInput, &press);
        });
        CHECK(reopened->exec() == int(QDialog::Rejected));
        QApplication::processEvents();
        CHECK(!reopened->isVisible());
        CHECK(reopened->Chosen() == nullptr);
        CHECK(fixture.NoActionTriggered());
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(backCounter.count == before); // Back consumed, palette closed
        reopened.reset();
        SendBackTo(*hostInput);
        CHECK(backCounter.count == before + 1); // no leak after close
    }

    // --- W430 follow-ups: Back to the top-level host or an unrelated window,
    // filter text preserved, hidden/destroyed palette never swallows Back. ----
    {
        BackSink unrelated;
        unrelated.resize(200, 80);
        unrelated.show();
        QApplication::processEvents();
        auto palette = Open(&host, fixture);
        auto* filter = Filter(*palette);
        CHECK(filter != nullptr);
        if (filter) {
            filter->setFocus();
            QTest::keyClicks(filter, QStringLiteral("abc"));
            QApplication::processEvents();
            CHECK(filter->text() == QStringLiteral("abc"));
        }
        const int before = unrelated.count;
        SendBackTo(unrelated);
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(unrelated.count == before); // consumed while the palette was visible
        CHECK(fixture.NoActionTriggered());
        if (filter)
            CHECK(filter->text() == QStringLiteral("abc")); // Back did not edit the filter
        palette.reset();
        SendBackTo(unrelated);
        CHECK(unrelated.count == before + 1); // not swallowed after destruction
        SendBackTo(unrelated);
        CHECK(unrelated.count == before + 2);

        // Hidden but not yet destroyed: Back is no longer intercepted.
        auto hidden = Open(&host, fixture);
        hidden->hide();
        QApplication::processEvents();
        const int hiddenBefore = unrelated.count;
        SendBackTo(unrelated);
        CHECK(unrelated.count == hiddenBefore + 1);
        CHECK(hidden->Chosen() == nullptr);
        hidden.reset();

        // Back delivered to the top-level host window itself (not the focused
        // line edit): palette closes, host receives nothing, command not run.
        BackCounter hostCounter;
        host.installEventFilter(&hostCounter);
        auto hostPalette = Open(&host, fixture);
        const int hostBefore = hostCounter.count;
        SendBackTo(host);
        CHECK(!hostPalette->isVisible());
        CHECK(hostPalette->Chosen() == nullptr);
        CHECK(hostCounter.count == hostBefore);
        CHECK(fixture.NoActionTriggered());
        hostPalette.reset();
        host.removeEventFilter(&hostCounter);
        unrelated.close();
    }

    // --- W430 timing sweep: close by button -> reopen -> Back after varying
    // delays (0..2400 ms, covering the 1.5-1.8 s device race window). ----------
    for (int delayMs : {0, 50, 200, 500, 1000, 1700, 2400}) {
        BackCounter back;
        host.installEventFilter(&back);
        auto palette = std::make_unique<CommandPalette>(&host, fixture.actions);
        QTimer::singleShot(0, palette.get(), [p = palette.get()] {
            QTest::mouseClick(p->CloseButton(), Qt::LeftButton);
        });
        CHECK(palette->exec() == int(QDialog::Rejected));
        QApplication::processEvents();
        CHECK(!palette->isVisible() && palette->Chosen() == nullptr);
        const int before = back.count;
        auto reopened = std::make_unique<CommandPalette>(&host, fixture.actions);
        QTimer::singleShot(delayMs, [&host] {
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
            QCoreApplication::sendEvent(&host, &press);
        });
        CHECK(reopened->exec() == int(QDialog::Rejected));
        QApplication::processEvents();
        CHECK(!reopened->isVisible());
        CHECK(reopened->Chosen() == nullptr);
        CHECK(back.count == before); // consumed by the palette
        CHECK(fixture.NoActionTriggered());
        host.removeEventFilter(&back);
    }

    // --- W430 quick cycles: 20 open/close rounds alternating the close button
    // and app-wide Back must not leak, crash or leave a modal behind. ----------
    for (int i = 0; i < 20; ++i) {
        auto palette = std::make_unique<CommandPalette>(&host, fixture.actions);
        if (i % 2 == 0) {
            QTimer::singleShot(0, palette.get(), [p = palette.get()] {
                QTest::mouseClick(p->CloseButton(), Qt::LeftButton);
            });
        } else {
            QTimer::singleShot(0, &host, [&host] {
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
                QCoreApplication::sendEvent(&host, &press);
            });
        }
        CHECK(palette->exec() == int(QDialog::Rejected));
        QApplication::processEvents();
        CHECK(!palette->isVisible());
        CHECK(palette->Chosen() == nullptr);
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(fixture.NoActionTriggered());
    }

    // --- CP-11: small / desktop / tablet-logical sizes keep the close button
    // inside the palette, in the header, clear of the filter and list. ---------
    for (const QSize& size : {QSize(600, 480), QSize(1600, 900), QSize(837, 1280)}) {
        host.resize(size);
        QApplication::processEvents();
        auto palette = Open(&host, fixture);
        auto* close = palette->CloseButton();
        auto* filter = Filter(*palette);
        auto* list = List(*palette);
        CHECK(close && filter && list);
        if (!close || !filter || !list)
            continue;
        CHECK(close->isVisible());
        CHECK(close->width() >= 44 && close->height() >= 44);
        CHECK(Inside(*close, *palette));
        const QRect closeRect(close->mapTo(palette.get(), QPoint(0, 0)), close->size());
        const QRect filterRect(filter->mapTo(palette.get(), QPoint(0, 0)), filter->size());
        const QRect listRect(list->mapTo(palette.get(), QPoint(0, 0)), list->size());
        CHECK(!closeRect.intersects(filterRect));
        CHECK(!closeRect.intersects(listRect));
        CHECK(closeRect.bottom() <= filterRect.top());
        QTest::keyClick(palette.get(), Qt::Key_Escape);
        QApplication::processEvents();
        CHECK(!palette->isVisible());
    }
    host.resize(1600, 900);
    QApplication::processEvents();

    // --- W-569/W-590 (Android first-open focus policy, independent check):
    // with autoFocusFilter=false (the Android default) the palette opens
    // without focusing the text filter, so no text input requests the IME
    // before Android can show it. BACK routed to the dialog, the unfocused
    // filter child, the host or an unrelated top-level window closes only the
    // palette, is consumed and runs no command. Tapping the filter keeps
    // typing/filtering/arrow/Enter behavior; Enter runs the chosen command;
    // after close BACK reaches the host again; the desktop default (true)
    // still focuses the filter. ------------------------------------------------
    {
        for (int round = 0; round < 2; ++round) {
            auto palette = std::make_unique<CommandPalette>(&host, fixture.actions, false);
            palette->show();
            QApplication::processEvents();
            auto* filter = Filter(*palette);
            CHECK(filter != nullptr);
            CHECK(palette->isVisible());
            CHECK(QApplication::activeModalWidget() == palette.get());
            CHECK(filter && !filter->hasFocus());
            CHECK(QApplication::focusWidget() == palette.get());
            CHECK(palette->focusPolicy() == Qt::StrongFocus);
            BackCounter hostBack;
            host.installEventFilter(&hostBack);
            const int before = hostBack.count;
            if (round == 0)
                SendBackTo(*palette); // dialog itself
            else
                SendBackTo(host); // host window
            CHECK(!palette->isVisible());
            CHECK(palette->Chosen() == nullptr);
            CHECK(palette->result() == int(QDialog::Rejected));
            CHECK(QApplication::activeModalWidget() == nullptr);
            CHECK(fixture.NoActionTriggered());
            CHECK(hostBack.count == before);
            host.removeEventFilter(&hostBack);
        }
        // BACK routed to the filter child before it has focus also closes.
        {
            auto palette = std::make_unique<CommandPalette>(&host, fixture.actions, false);
            palette->show();
            QApplication::processEvents();
            auto* filter = Filter(*palette);
            CHECK(filter != nullptr);
            if (filter) {
                SendBackTo(*filter);
                CHECK(!palette->isVisible());
                CHECK(palette->Chosen() == nullptr);
                CHECK(fixture.NoActionTriggered());
            }
        }
        // Tapping the filter (the user action) focuses it and the verified
        // typing/filter/arrow/Esc path still works without running a command.
        {
            auto palette = std::make_unique<CommandPalette>(&host, fixture.actions, false);
            palette->show();
            QApplication::processEvents();
            auto* filter = Filter(*palette);
            auto* list = List(*palette);
            CHECK(filter && list);
            if (filter && list) {
                QTest::mouseClick(filter, Qt::LeftButton);
                QApplication::processEvents();
                CHECK(filter->hasFocus());
                QTest::keyClicks(filter, QStringLiteral("abc"));
                CHECK(filter->text() == QStringLiteral("abc"));
                CHECK(palette->VisibleCount() == 0);
                filter->clear();
                palette->SetFilter(QStringLiteral("物理"));
                QApplication::processEvents();
                CHECK(palette->VisibleCount() == 2);
                CHECK(list->currentRow() == 0);
                QTest::keyClick(filter, Qt::Key_Down);
                CHECK(list->currentRow() == 1);
                QTest::keyClick(filter, Qt::Key_Up);
                CHECK(list->currentRow() == 0);
                QTest::keyClick(filter, Qt::Key_Escape);
                QApplication::processEvents();
                CHECK(!palette->isVisible());
                CHECK(fixture.NoActionTriggered());
            }
        }
        // Enter from the focused filter in a policy-off palette still runs the
        // first visible command (existing behavior), then BACK does not leak.
        {
            auto palette = std::make_unique<CommandPalette>(&host, fixture.actions, false);
            palette->show();
            QApplication::processEvents();
            auto* filter = Filter(*palette);
            CHECK(filter != nullptr);
            if (filter) {
                filter->setFocus();
                QApplication::processEvents();
                palette->SetFilter(QStringLiteral("保存"));
                QApplication::processEvents();
                QTest::keyClick(filter, Qt::Key_Return);
                QApplication::processEvents();
                CHECK(!palette->isVisible());
                CHECK(palette->Chosen() == fixture.save);
                // The palette itself only selects the action; the editor triggers
                // it after exec() returns (verified in qt_velvet_palette_back).
                CHECK(fixture.NoActionTriggered());
            }
        }
        // After Back closes the policy-off palette, BACK reaches the host again
        // and a reopen + Back still works (no leaked qApp filter).
        {
            BackCounter back;
            host.installEventFilter(&back);
            auto palette = std::make_unique<CommandPalette>(&host, fixture.actions, false);
            palette->show();
            QApplication::processEvents();
            SendBackTo(host);
            CHECK(!palette->isVisible());
            const int after = back.count;
            palette.reset();
            QApplication::processEvents();
            SendBackTo(host);
            CHECK(back.count == after + 1);
            auto reopened = std::make_unique<CommandPalette>(&host, fixture.actions, false);
            reopened->show();
            QApplication::processEvents();
            SendBackTo(host);
            CHECK(!reopened->isVisible());
            CHECK(reopened->Chosen() == nullptr);
            CHECK(fixture.NoActionTriggered());
            host.removeEventFilter(&back);
        }
        // Desktop/default policy still focuses the filter on open.
        {
            auto palette = Open(&host, fixture);
            auto* filter = Filter(*palette);
            CHECK(filter != nullptr);
            if (filter) {
                CHECK(filter->hasFocus());
                QTest::keyClick(palette.get(), Qt::Key_Escape);
                QApplication::processEvents();
                CHECK(!palette->isVisible());
            }
        }
        CHECK(fixture.NoActionTriggered());
    }

    if (failures) {
        std::cerr << "qt_command_palette_close FAIL (" << failures << ")\n";
        return 1;
    }
    std::cout << "qt_command_palette_close PASS\n";
    return 0;
}
