// W650: persistent Android Back controller (offscreen unit test).
//
// Qt 6.8.3 takes the default BACK action on KeyRelease (handleCloseEvent on
// the focus window). The controller is installed on qApp for the lifetime of
// EditorWindow and (a) accepts/swallows an armed Key_Back KeyRelease and
// (b) R1: hands an unhandled root Key_Back KeyPress back to Qt's default close
// handling (not accepted; any stale armed guard cleared). A handler seam is
// kept for offscreen tests only; production never installs one.
#include "android_back_guard.hpp"
#include "editor_window.hpp"

#include <QApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QTest>
#include <QTimer>
#include <QWidget>
#include <filesystem>
#include <iostream>
#include <memory>

using namespace mikudancestudio;

namespace {
int failures = 0;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n';                           \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    CHECK(QGuiApplication::platformName() == QStringLiteral("offscreen"));
    // Application-level event filters are exercised by sending key events to a
    // real widget receiver (sending them to qApp itself bypasses the widget
    // delivery path and is not representative).
    QWidget target;
    target.setObjectName(QStringLiteral("w650.target"));
    target.resize(200, 120);
    target.show();
    QApplication::processEvents();

    // --- pure controller: arm -> release accepted; not armed -> not forced ---
    {
        qt::AndroidBackController controller;
        qApp->installEventFilter(&controller);
        CHECK(qt::AndroidBackController::Active() == &controller);
        CHECK(!controller.ReleaseGuardArmed());

        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Back, Qt::NoModifier);
        QCoreApplication::sendEvent(&target, &release);
        CHECK(!release.isAccepted());

        qt::ArmAndroidBackReleaseGuard(1000);
        CHECK(qt::AndroidBackReleaseGuardArmed());
        QKeyEvent release2(QEvent::KeyRelease, Qt::Key_Back, Qt::NoModifier);
        CHECK(QCoreApplication::sendEvent(&target, &release2));
        CHECK(release2.isAccepted());
        // The window is not cleared by another KeyPress; only the timer ends it.
        QKeyEvent other(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier);
        QCoreApplication::sendEvent(&target, &other);
        CHECK(qt::AndroidBackReleaseGuardArmed());
        QKeyEvent release3(QEvent::KeyRelease, Qt::Key_Back, Qt::NoModifier);
        CHECK(QCoreApplication::sendEvent(&target, &release3));
        CHECK(release3.isAccepted());
        // A non-Back release is never swallowed.
        QKeyEvent otherRelease(QEvent::KeyRelease, Qt::Key_A, Qt::NoModifier);
        QCoreApplication::sendEvent(&target, &otherRelease);
        CHECK(!otherRelease.isAccepted());
    }
    CHECK(qt::AndroidBackController::Active() == nullptr);

    // --- expiry: the guard is bounded ---
    {
        qt::AndroidBackController controller;
        qApp->installEventFilter(&controller);
        controller.ArmReleaseGuard(30);
        CHECK(controller.ReleaseGuardArmed());
        QTest::qWait(80);
        CHECK(!controller.ReleaseGuardArmed());
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Back, Qt::NoModifier);
        QCoreApplication::sendEvent(&target, &release);
        CHECK(!release.isAccepted());
    }

    // --- root BACK (test seam): handler called, press consumed, release swallowed ---
    {
        qt::AndroidBackController controller;
        qApp->installEventFilter(&controller);
        int rootCount = 0;
        qt::AndroidBackController::SetRootBackHandler([&rootCount] { ++rootCount; });
        QKeyEvent other(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier);
        QCoreApplication::sendEvent(&target, &other);
        CHECK(rootCount == 0);

        QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
        CHECK(QCoreApplication::sendEvent(&target, &press));
        CHECK(rootCount == 1);
        CHECK(press.isAccepted());
        CHECK(controller.ReleaseGuardArmed());
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Back, Qt::NoModifier);
        CHECK(QCoreApplication::sendEvent(&target, &release));
        CHECK(release.isAccepted());

        QKeyEvent press2(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
        CHECK(QCoreApplication::sendEvent(&target, &press2));
        CHECK(rootCount == 2);
        qt::AndroidBackController::ResetRootBackHandler();
    }

    // --- a modal on top keeps Qt's existing default: root handler not called ---
    {
        qt::AndroidBackController controller;
        qApp->installEventFilter(&controller);
        int rootCount = 0;
        qt::AndroidBackController::SetRootBackHandler([&rootCount] { ++rootCount; });
        QDialog dialog;
        dialog.setModal(true);
        dialog.show();
        QApplication::processEvents();
        CHECK(QApplication::activeModalWidget() == &dialog);
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
        QCoreApplication::sendEvent(&dialog, &press);
        QApplication::processEvents();
        CHECK(rootCount == 0);
        dialog.hide();
        QApplication::processEvents();
        qt::AndroidBackController::ResetRootBackHandler();
    }

    // --- EditorWindow installs the controller for its lifetime ---
    if (argc >= 2) {
        int rootCount = 0;
        qt::AndroidBackController::SetRootBackHandler([&rootCount] { ++rootCount; });
        {
            auto window = std::make_unique<qt::EditorWindow>(
                std::filesystem::absolute(argv[1]), true, nullptr,
                std::optional<qt::EditorSettingsStore>{});
            CHECK(qt::AndroidBackController::Active() != nullptr);
            CHECK(qt::AndroidBackReleaseGuardArmed() == false);
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
            CHECK(QCoreApplication::sendEvent(&target, &press));
            CHECK(rootCount == 1);
            QKeyEvent release(QEvent::KeyRelease, Qt::Key_Back, Qt::NoModifier);
            CHECK(QCoreApplication::sendEvent(&target, &release));
            CHECK(release.isAccepted());
            qt::ArmAndroidBackReleaseGuard(1000);
            CHECK(qt::AndroidBackReleaseGuardArmed());
        }
        CHECK(qt::AndroidBackController::Active() == nullptr);
        qt::AndroidBackController::ResetRootBackHandler();
    }

    // --- R1: no handler -> root BACK is not consumed, no explicit exit ---
    {
        qt::AndroidBackController controller;
        qApp->installEventFilter(&controller);
        CHECK(!qt::AndroidBackReleaseGuardArmed());
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
        QCoreApplication::sendEvent(&target, &press);
        CHECK(!press.isAccepted());
        CHECK(!controller.ReleaseGuardArmed());
        CHECK(!qt::AndroidBackReleaseGuardArmed());
    }

    // --- R1: a root BACK clears an armed guard; its release is not swallowed ---
    {
        qt::AndroidBackController controller;
        qApp->installEventFilter(&controller);
        qt::ArmAndroidBackReleaseGuard(1000);
        CHECK(qt::AndroidBackReleaseGuardArmed());
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
        QCoreApplication::sendEvent(&target, &press);
        CHECK(!press.isAccepted());
        CHECK(!controller.ReleaseGuardArmed());
        CHECK(!qt::AndroidBackReleaseGuardArmed());
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Back, Qt::NoModifier);
        QCoreApplication::sendEvent(&target, &release);
        CHECK(!release.isAccepted());
    }

    std::cout << "qt_android_back_guard failures=" << failures << '\n';
    return failures ? 1 : 0;
}
