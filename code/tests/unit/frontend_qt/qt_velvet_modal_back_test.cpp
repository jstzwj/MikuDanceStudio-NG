// W-538 (W516): AfterDarkModal closes on Android BACK via its own qApp event
// filter (visible + activeModalWidget only), and the Velvet shell rejects owned
// modal dialogs / clears focus before the StartScreen children are destroyed
// (the Android shutdown crash: QWidget::~QWidget -> clearFocus ->
// QWindow::focusObjectChanged -> _q_updateFocusObject, tombstone_01).
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPushButton>
#include <QTimer>
#include <QWidget>

#include <iostream>

using namespace mikudancestudio::qt;
using namespace mikudancestudio::qt::velvet;

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {
class KeyCounter : public QObject {
public:
    int back = 0;
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::KeyPress &&
            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Back)
            ++back;
        return false;
    }
};

QVector<AfterDarkAction> TwoActions() {
    return {{QStringLiteral("保存并继续"), AfterDarkRole::Primary, true},
            {QStringLiteral("取消"), AfterDarkRole::Normal, false}};
}

void SendKey(QWidget& target, int key) {
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
    QCoreApplication::sendEvent(&target, &press);
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    CHECK(QGuiApplication::platformName() == "offscreen");
    QWidget host;
    host.resize(1600, 900);
    host.show();
    QApplication::processEvents();
    KeyCounter counter;
    host.installEventFilter(&counter);

    // 1) BACK closes the modal while it is the active modal, whichever window
    //    receives the key (focus is on the default action button).
    {
        AfterDarkModal modal(&host);
        modal.SetActions(TwoActions());
        QTimer::singleShot(0, &host, [&] {
            QWidget* focus = QApplication::focusWidget();
            SendKey(focus ? *focus : modal, Qt::Key_Back);
        });
        CHECK(modal.ExecModal() == -1);
        CHECK(modal.Chosen() == -1);
        CHECK(!modal.isVisible());
        CHECK(QApplication::activeModalWidget() == nullptr);
        QApplication::processEvents();
    }
    // After the modal is gone its filter must not swallow BACK any more.
    counter.back = 0;
    SendKey(host, Qt::Key_Back);
    CHECK(counter.back == 1);

    // 2) BACK sent to a different window while the modal is visible still
    //    closes the modal and is consumed (host does not see it).
    {
        AfterDarkModal modal(&host);
        modal.SetActions(TwoActions());
        counter.back = 0;
        QTimer::singleShot(0, &host, [&] { SendKey(host, Qt::Key_Back); });
        CHECK(modal.ExecModal() == -1);
        CHECK(!modal.isVisible());
        CHECK(counter.back == 0);
        QApplication::processEvents();
    }
    SendKey(host, Qt::Key_Back);
    CHECK(counter.back == 1);

    // 3) Esc still rejects through the dialog's keyPressEvent.
    {
        AfterDarkModal modal(&host);
        modal.SetActions(TwoActions());
        QTimer::singleShot(0, &host, [&] { SendKey(modal, Qt::Key_Escape); });
        CHECK(modal.ExecModal() == -1);
        CHECK(!modal.isVisible());
    }

    // 4) Repeated BACK cycles never leave the filter installed or the modal up.
    for (int i = 0; i < 5; ++i) {
        AfterDarkModal modal(&host);
        modal.SetActions(TwoActions());
        QTimer::singleShot(0, &host, [&] {
            QWidget* focus = QApplication::focusWidget();
            SendKey(focus ? *focus : modal, Qt::Key_Back);
        });
        CHECK(modal.ExecModal() == -1);
        CHECK(!modal.isVisible());
        CHECK(QApplication::activeModalWidget() == nullptr);
        QApplication::processEvents();
    }
    counter.back = 0;
    SendKey(host, Qt::Key_Back);
    CHECK(counter.back == 1);

    // 5) A hidden modal dialog owned by the editor is rejected before the
    //    VelvetShell (and its StartScreen) is destroyed.
    {
        auto* shell = new VelvetShell(&host);
        shell->resize(1600, 900);
        shell->show();
        QApplication::processEvents();
        auto* dialog = new QDialog(&host);
        dialog->setObjectName(QStringLiteral("editor.fileDialog"));
        dialog->setModal(true);
        dialog->show();
        QApplication::processEvents();
        CHECK(QApplication::activeModalWidget() == dialog);
        if (QPushButton* child = shell->findChild<QPushButton*>()) {
            child->setFocus();
            QApplication::processEvents();
        }
        delete shell;
        QApplication::processEvents();
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(!dialog->isVisible());
        delete dialog;
        QApplication::processEvents();
    }

    // 6) ShowEntry rejects a modal dialog owned by the editor before showing
    //    the entry screen.
    {
        auto* shell = new VelvetShell(&host);
        shell->resize(1600, 900);
        shell->show();
        QApplication::processEvents();
        auto* dialog = new QDialog(&host);
        dialog->setModal(true);
        dialog->show();
        QApplication::processEvents();
        CHECK(QApplication::activeModalWidget() == dialog);
        shell->ShowEntry();
        QApplication::processEvents();
        CHECK(QApplication::activeModalWidget() == nullptr);
        CHECK(!dialog->isVisible());
        delete dialog;
        delete shell;
        QApplication::processEvents();
    }

    // 7) A modal dialog that is not owned by the editor is left alone.
    {
        QWidget other;
        other.resize(400, 300);
        other.show();
        QApplication::processEvents();
        auto* shell = new VelvetShell(&host);
        shell->resize(1600, 900);
        shell->show();
        QApplication::processEvents();
        auto* foreign = new QDialog(&other);
        foreign->setModal(true);
        foreign->show();
        QApplication::processEvents();
        CHECK(QApplication::activeModalWidget() == foreign);
        VelvetShell::DismissOwnedModalsAndClearFocus(shell);
        QApplication::processEvents();
        CHECK(QApplication::activeModalWidget() == foreign);
        CHECK(foreign->isVisible());
        foreign->reject();
        QApplication::processEvents();
        delete foreign;
        delete shell;
        QApplication::processEvents();
    }

    std::puts("W-538 AfterDarkModal BACK filter + modal teardown safety passed");
    return 0;
}
