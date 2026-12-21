// W372 touch scheme A: pure gesture-pinned overlay -> viewport routing tests.
// Runs off-device (no Android/QWindow dependency).
#include "touch_route.hpp"

#include <cmath>
#include <iostream>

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
} // namespace

int main() {
    int overlayWin = 1, viewportWin = 2, otherWin = 3;
    const void* O = &overlayWin;
    const void* V = &viewportWin;
    const void* X = &otherWin;
    TouchGesturePin pin;

    // A non-overlay window always keeps its own touches.
    CHECK(RouteTouch(X, V, false, false, TouchAction::Down, pin) == X);
    CHECK(RouteTouch(X, V, false, false, TouchAction::Move, pin) == X);
    CHECK(RouteTouch(X, V, false, false, TouchAction::Up, pin) == X);
    CHECK(!pin.active);

    // Overlay accepts the DOWN point: the whole gesture stays on the overlay
    // even if a later predicate result would reject (finger moves off a button).
    CHECK(RouteTouch(O, V, true, true, TouchAction::Down, pin) == O);
    CHECK(pin.active && pin.source == O && pin.target == O);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Move, pin) == O);
    CHECK(RouteTouch(O, V, true, false, TouchAction::PointerUp, pin) == O);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Up, pin) == O);
    CHECK(!pin.active);

    // Overlay rejects the DOWN point (empty chrome, coach hole, HUD): the whole
    // gesture goes to the viewport; a new DOWN re-evaluates.
    CHECK(RouteTouch(O, V, true, false, TouchAction::Down, pin) == V);
    CHECK(pin.active && pin.source == O && pin.target == V);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Move, pin) == V);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Up, pin) == V);
    CHECK(!pin.active);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Down, pin) == O);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Up, pin) == O);
    CHECK(!pin.active);

    // Cancel is delivered to the pinned target and clears the gesture.
    CHECK(RouteTouch(O, V, true, false, TouchAction::Down, pin) == V);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Cancel, pin) == V);
    CHECK(!pin.active);

    // Multi-touch: POINTER_DOWN/POINTER_UP keep the pin; UP clears it.
    CHECK(RouteTouch(O, V, true, false, TouchAction::Down, pin) == V);
    CHECK(RouteTouch(O, V, true, true, TouchAction::PointerDown, pin) == V);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Move, pin) == V);
    CHECK(RouteTouch(O, V, true, true, TouchAction::PointerUp, pin) == V);
    CHECK(pin.active);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Up, pin) == V);
    CHECK(!pin.active);

    // POINTER_DOWN without an active gesture decides like DOWN.
    CHECK(RouteTouch(O, V, true, false, TouchAction::PointerDown, pin) == V);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Up, pin) == V);

    // No registered viewport: the overlay keeps its touches (fail safe).
    CHECK(RouteTouch(O, nullptr, true, false, TouchAction::Down, pin) == O);
    CHECK(RouteTouch(O, nullptr, true, false, TouchAction::Up, pin) == O);
    CHECK(!pin.active);

    // Android MotionEvent action mapping.
    CHECK(TouchActionFromAndroid(0) == TouchAction::Down);
    CHECK(TouchActionFromAndroid(1) == TouchAction::Up);
    CHECK(TouchActionFromAndroid(2) == TouchAction::Move);
    CHECK(TouchActionFromAndroid(3) == TouchAction::Cancel);
    CHECK(TouchActionFromAndroid(5) == TouchAction::PointerDown);
    CHECK(TouchActionFromAndroid(6) == TouchAction::PointerUp);
    CHECK(TouchActionFromAndroid(9) == TouchAction::Other);

    // Native overlay-local pixels -> logical widget coordinates (DPR 3/2.5/1).
    const QPointF p = TouchLogicalPoint(QPointF(2112.0, 1821.0), 3.0);
    CHECK(std::fabs(p.x() - 704.0) < 1e-9 && std::fabs(p.y() - 607.0) < 1e-9);
    const QPointF q = TouchLogicalPoint(QPointF(100.0, 50.0), 2.5);
    CHECK(std::fabs(q.x() - 40.0) < 1e-9 && std::fabs(q.y() - 20.0) < 1e-9);
    const QPointF r = TouchLogicalPoint(QPointF(10.0, 20.0), 0.0);
    CHECK(r == QPointF(10.0, 20.0));
    const QPointF s = TouchLogicalPoint(QPointF(10.0, 20.0), -3.0);
    CHECK(s == QPointF(10.0, 20.0)); // invalid DPR falls back to the raw local point
    const QPointF t = TouchLogicalPoint(QPointF(30.0, 60.0), 1.0);
    CHECK(t == QPointF(30.0, 60.0));

    // A touch on the viewport itself (not an overlay) stays on the viewport for
    // the whole gesture, and an overlay without a viewport keeps its touches even
    // when its predicate rejects the point (fail safe).
    pin = {};
    CHECK(RouteTouch(V, V, false, false, TouchAction::Down, pin) == V);
    CHECK(pin.active && pin.source == V && pin.target == V);
    CHECK(RouteTouch(V, V, false, true, TouchAction::Move, pin) == V);
    CHECK(RouteTouch(V, V, false, true, TouchAction::Up, pin) == V);
    CHECK(!pin.active);
    CHECK(RouteTouch(O, nullptr, true, true, TouchAction::Down, pin) == O);
    CHECK(RouteTouch(O, nullptr, true, true, TouchAction::Cancel, pin) == O);
    CHECK(!pin.active);

    // Events without a pinned gesture stay on their source; UP/CANCEL from a
    // different source clear a stale pin without stealing the pinned gesture's
    // delivery, and a new overlay gesture is re-evaluated after every UP.
    pin = {};
    CHECK(RouteTouch(O, V, true, false, TouchAction::Move, pin) == O);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Up, pin) == O);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Cancel, pin) == O);
    CHECK(!pin.active);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Other, pin) == O);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Down, pin) == V);
    CHECK(RouteTouch(X, V, false, false, TouchAction::Move, pin) == X);
    CHECK(pin.active && pin.source == O && pin.target == V);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Other, pin) == V);
    CHECK(RouteTouch(X, V, false, false, TouchAction::Up, pin) == X);
    CHECK(!pin.active);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Down, pin) == O);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Up, pin) == O);
    CHECK(!pin.active);

    // A POINTER_DOWN from another source while a gesture is pinned starts a
    // fresh decision for that source (Android delivers one gesture per view).
    pin = {};
    CHECK(RouteTouch(O, V, true, false, TouchAction::Down, pin) == V);
    CHECK(RouteTouch(X, V, false, false, TouchAction::PointerDown, pin) == X);
    CHECK(pin.active && pin.source == X && pin.target == X);
    CHECK(RouteTouch(X, V, false, false, TouchAction::Up, pin) == X);
    CHECK(!pin.active);
    // POINTER_DOWN on the same source keeps the pinned target even when a button
    // is now under the second finger.
    CHECK(RouteTouch(O, V, true, false, TouchAction::Down, pin) == V);
    CHECK(RouteTouch(O, V, true, true, TouchAction::PointerDown, pin) == V);
    CHECK(RouteTouch(O, V, true, true, TouchAction::Cancel, pin) == V);
    CHECK(!pin.active);

    // W-403/W-407: a modal dialog stacked under a fullscreen overlay captures
    // gestures whose DOWN point is inside the dialog; the dialog's own touches
    // and points outside it are not captured.
    int modalWin = 4;
    const void* M = &modalWin;
    CHECK(ModalTouchCapture(O, M, true) == M);
    CHECK(ModalTouchCapture(O, M, false) == nullptr);
    CHECK(ModalTouchCapture(M, M, true) == nullptr);
    CHECK(ModalTouchCapture(O, nullptr, true) == nullptr);

    if (failures)
        return 1;
    std::cout << "qt_touch_route PASS\n";
    return 0;
}
