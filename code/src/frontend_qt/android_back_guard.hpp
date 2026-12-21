// W650: persistent Android Back controller (EditorWindow lifetime).
//
// Qt 6.8.3 decides the default BACK action on KeyRelease: when the release is
// not accepted (and the press-accepted flag was reset by an intervening
// non-Back KeyPress) it closes the focus window, which on Android finishes the
// Activity. The controller is installed on qApp for the lifetime of
// EditorWindow and:
//  - swallows the KeyRelease that pairs with a consumed Key_Back KeyPress while
//    armed (ArmAndroidBackReleaseGuard), so Qt's release path never runs;
//  - R1: a Key_Back KeyPress that no handler filter consumed is the root BACK.
//    It is NOT consumed and is handed back to Qt's default handling, which
//    closes the focus window on the paired KeyRelease (pre-W650 behaviour).
//    Any armed release guard left by an earlier consumed press is cancelled so
//    the root release is not swallowed. The explicit root quit/finish action
//    was removed after W687/W692 showed it hit a Qt Android QPA exit crash.
// It does not touch other keys, ESC, or the IME-visible BACK (Android consumes
// that one before Qt).
#pragma once

#include <QObject>
#include <QTimer>
#include <functional>

namespace mikudancestudio::qt {

class AndroidBackController final : public QObject {
public:
    explicit AndroidBackController(QObject* parent = nullptr);
    ~AndroidBackController() override;

    void ArmReleaseGuard(int milliseconds = 1000);
    bool ReleaseGuardArmed() const { return armed_; }

    // Test seam: replaces the root-BACK action (offscreen tests only).
    // Production/Android never installs a handler, so root BACK falls through
    // to Qt's default close handling.
    static void SetRootBackHandler(std::function<void()> handler);
    static void ResetRootBackHandler();
    static AndroidBackController* Active();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void HandleRootBack();

    bool armed_ = false;
    QTimer releaseTimer_;
};

// Called by handlers that consumed a Key_Back KeyPress (e.g. CommandPalette)
// right before closing: the paired KeyRelease is then accepted and swallowed.
void ArmAndroidBackReleaseGuard(int milliseconds = 1000);
bool AndroidBackReleaseGuardArmed();

} // namespace mikudancestudio::qt
