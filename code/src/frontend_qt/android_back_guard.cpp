#include "android_back_guard.hpp"

#include <QApplication>
#include <QDebug>
#include <QEvent>
#include <QKeyEvent>
#include <QWidget>
#include <QWindow>

namespace mikudancestudio::qt {
namespace {

AndroidBackController*& ActiveSlot() {
    static AndroidBackController* controller = nullptr;
    return controller;
}

std::function<void()>& RootBackHandler() {
    static std::function<void()> handler;
    return handler;
}

} // namespace

AndroidBackController::AndroidBackController(QObject* parent) : QObject(parent) {
    releaseTimer_.setSingleShot(true);
    QObject::connect(&releaseTimer_, &QTimer::timeout, this, [this] {
#ifdef __ANDROID__
        if (armed_)
            qInfo().noquote() << "[W650] back-controller: release guard expired";
#endif
        armed_ = false;
    });
    ActiveSlot() = this;
}

AndroidBackController::~AndroidBackController() {
    if (ActiveSlot() == this)
        ActiveSlot() = nullptr;
}

AndroidBackController* AndroidBackController::Active() {
    return ActiveSlot();
}

void AndroidBackController::SetRootBackHandler(std::function<void()> handler) {
    RootBackHandler() = std::move(handler);
}

void AndroidBackController::ResetRootBackHandler() {
    RootBackHandler() = {};
}

void AndroidBackController::ArmReleaseGuard(int milliseconds) {
    armed_ = true;
    releaseTimer_.start(milliseconds > 0 ? milliseconds : 1);
#ifdef __ANDROID__
    qInfo().noquote() << "[W650] back-controller: release guard armed for" << milliseconds << "ms";
#endif
}

void AndroidBackController::HandleRootBack() {
    // Test seam only: production/Android never installs a RootBackHandler, so
    // root BACK has no explicit exit action any more. It is handed back to
    // Qt's default handling (see the KeyPress branch below).
    if (RootBackHandler())
        RootBackHandler()();
}

bool AndroidBackController::eventFilter(QObject* watched, QEvent* event) {
    const QEvent::Type type = event->type();
#ifdef __ANDROID__
    if (type == QEvent::KeyPress || type == QEvent::KeyRelease) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Back || (type == QEvent::KeyPress && armed_)) {
            const QWidget* focusWidget = QApplication::focusWidget();
            const QWindow* focusWindow = QApplication::focusWindow();
            const QWidget* modal = QApplication::activeModalWidget();
            const QWidget* popup = QApplication::activePopupWidget();
            qInfo().noquote()
                << "[W650] back-controller"
                << (type == QEvent::KeyPress ? "KeyPress" : "KeyRelease") << "key=" << key->key()
                << "receiver=" << (watched ? watched->objectName() : QStringLiteral("<null>"))
                << "focusWindow="
                << (focusWindow ? focusWindow->objectName() : QStringLiteral("<null>"))
                << "focusWidget="
                << (focusWidget ? focusWidget->objectName() : QStringLiteral("<null>"))
                << "acceptedBefore=" << key->isAccepted() << "armed=" << armed_
                << "modal=" << (modal ? modal->objectName() : QStringLiteral("<null>"))
                << "popup=" << (popup ? popup->objectName() : QStringLiteral("<null>"));
        }
    }
#endif
    if (type == QEvent::KeyRelease) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Back && armed_) {
            // The KeyRelease that pairs with an accepted Key_Back KeyPress
            // (or with a root BACK handled below). Qt's Android path closes the
            // focused window on an unaccepted release, which finishes the
            // Activity; accept it here so that condition can never hold.
            key->accept();
#ifdef __ANDROID__
            qInfo().noquote() << "[W650] back-controller: swallowed armed KeyRelease";
#endif
            return true;
        }
        return false;
    }
    if (type == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Back) {
            // Reaching this filter means no handler filter installed later
            // (command palette / After-Dark modal / project dialog) consumed
            // the press. A dialog or popup without its own Back handling keeps
            // Qt's existing default (close that dialog).
            if (QApplication::activeModalWidget() || QApplication::activePopupWidget())
                return false;
            // Offscreen test seam only: production/Android never installs a
            // RootBackHandler, so this branch is unreachable on device.
            if (RootBackHandler()) {
                key->accept();
                armed_ = true;
                releaseTimer_.start(1000);
#ifdef __ANDROID__
                qInfo().noquote() << "[W650] back-controller: root BACK -> test handler";
#endif
                HandleRootBack();
                return true;
            }
            // R1: root BACK is NOT consumed here. Qt's processKeyEvent keeps
            // backKeyPressAccepted=false and the paired Key_Back KeyRelease
            // reaches its default handleCloseEvent(focusWindow) -> top-level
            // EditorWindow close -> quit -> exec() returns -> main cleanup ->
            // QtNative.quitApp (quitQtAndroidPlugin first, then finish Activity).
            // Cancel any armed release guard from an earlier consumed press so
            // this root KeyRelease is not swallowed.
            armed_ = false;
            releaseTimer_.stop();
#ifdef __ANDROID__
            qInfo().noquote() << "[W650] back-controller: root BACK -> default Qt close";
#endif
            return false;
        }
    }
    return false;
}

void ArmAndroidBackReleaseGuard(int milliseconds) {
    if (auto* controller = AndroidBackController::Active())
        controller->ArmReleaseGuard(milliseconds);
}

bool AndroidBackReleaseGuardArmed() {
    auto* controller = AndroidBackController::Active();
    return controller && controller->ReleaseGuardArmed();
}

} // namespace mikudancestudio::qt
