// W372 touch scheme A: offscreen integration of the real Velvet overlay
// predicates (ChromeOverlay/CoachOverlay/PerfHud AcceptsPointer) with the pure
// RouteTouch pinning logic and the ViewportTouchNavigation state machine.
// No Android runtime/QWindow touch injection is required; the Android-side
// registration/predicate callback wiring is verified on the device.
#include "touch_route.hpp"
#include "viewport_touch.hpp"
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QPointF>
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

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    namespace velvet = mikudancestudio::qt::velvet;
    velvet::VelvetShell shell;
    shell.resize(1600, 900);
    shell.show();
    app.processEvents();
    shell.ShowStage();
    app.processEvents();
    auto* chrome = shell.Chrome();
    auto* hud = shell.Hud();
    auto* coach = shell.Coach();
    CHECK(chrome && hud && coach);
    if (!chrome || !hud || !coach)
        return 1;
    CHECK(chrome->isVisible());
    CHECK(!coach->isVisible());

    const void* O = chrome;
    const void* V = &shell;
    const void* H = hud;
    const void* C = coach;
    TouchGesturePin pin;

    // --- 1. Chrome empty stage -> viewport; the pin keeps it there even when a
    // later MOVE passes over a dock button. ----------------------------------
    const QPointF mid(chrome->width() * 0.5, chrome->height() * 0.45);
    CHECK(!chrome->AcceptsPointer(mid));
    CHECK(RouteTouch(O, V, true, chrome->AcceptsPointer(mid), TouchAction::Down, pin) == V);
    CHECK(pin.active && pin.source == O && pin.target == V);
    const QPointF dock2 = chrome->DockHits().value(2).center();
    CHECK(chrome->AcceptsPointer(dock2));
    CHECK(RouteTouch(O, V, true, chrome->AcceptsPointer(dock2), TouchAction::Move, pin) == V);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Up, pin) == V);
    CHECK(!pin.active);

    // --- 2. The same dock button is accepted by the overlay for a fresh DOWN.
    CHECK(RouteTouch(O, V, true, chrome->AcceptsPointer(dock2), TouchAction::Down, pin) == O);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Move, pin) == O);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Up, pin) == O);
    CHECK(!pin.active);

    // --- 3. Pills and the menu button are real chrome hit rectangles. --------
    const QRectF pills[] = {QRectF(28, 24, 78, 30), QRectF(114, 24, 150, 30),
                            QRectF(272, 24, 120, 30), chrome->MenuRect()};
    for (const QRectF& pill : pills) {
        const QPointF center = pill.center();
        CHECK(chrome->AcceptsPointer(center));
        CHECK(RouteTouch(O, V, true, chrome->AcceptsPointer(center), TouchAction::Down, pin) == O);
        CHECK(RouteTouch(O, V, true, false, TouchAction::Up, pin) == O);
        CHECK(!pin.active);
    }
    for (const QPointF& empty : {QPointF(5, 5), QPointF(chrome->width() - 5, chrome->height() - 5),
                                 QPointF(400, chrome->height() - 300)}) {
        CHECK(!chrome->AcceptsPointer(empty));
        CHECK(RouteTouch(O, V, true, chrome->AcceptsPointer(empty), TouchAction::Down, pin) == V);
        CHECK(RouteTouch(O, V, true, false, TouchAction::Up, pin) == V);
        CHECK(!pin.active);
    }

    // --- 4. The performance HUD is display-only: its predicate is always false
    // and its touches always pass through to the viewport. --------------------
    CHECK(RouteTouch(H, V, true, false, TouchAction::Down, pin) == V);
    CHECK(RouteTouch(H, V, true, false, TouchAction::Move, pin) == V);
    CHECK(RouteTouch(H, V, true, false, TouchAction::Up, pin) == V);
    CHECK(!pin.active);

    // --- 5. Coach: the spotlight hole passes to the viewport, while the
    // next/skip buttons and the card stay on the overlay. ---------------------
    shell.SetModelRect(QRectF(0.35, 0.20, 0.30, 0.70));
    shell.StartCoach(0);
    app.processEvents();
    CHECK(coach->isVisible());
    const QRectF hole = coach->Hole();
    CHECK(hole.isValid() && !hole.isEmpty());
    if (hole.isValid() && !hole.isEmpty()) {
        CHECK(!coach->AcceptsPointer(hole.center()));
        CHECK(RouteTouch(C, V, true, coach->AcceptsPointer(hole.center()), TouchAction::Down,
                         pin) == V);
        // Moving the finger from the hole onto the card must not switch target.
        CHECK(RouteTouch(C, V, true, coach->AcceptsPointer(coach->NextButtonCenter()),
                         TouchAction::Move, pin) == V);
        CHECK(RouteTouch(C, V, true, false, TouchAction::Up, pin) == V);
        CHECK(!pin.active);
    }
    const QPointF next = coach->NextButtonCenter();
    const QPointF skip = coach->SkipButtonCenter();
    CHECK(coach->AcceptsPointer(next));
    CHECK(coach->AcceptsPointer(skip));
    CHECK(RouteTouch(C, V, true, coach->AcceptsPointer(next), TouchAction::Down, pin) == C);
    CHECK(RouteTouch(C, V, true, false, TouchAction::Up, pin) == C);
    CHECK(RouteTouch(C, V, true, coach->AcceptsPointer(skip), TouchAction::Down, pin) == C);
    CHECK(RouteTouch(C, V, true, false, TouchAction::Cancel, pin) == C);
    CHECK(!pin.active);
    const QPointF card(60, coach->height() - 60);
    CHECK(coach->AcceptsPointer(card));
    CHECK(RouteTouch(C, V, true, coach->AcceptsPointer(card), TouchAction::Down, pin) == C);
    CHECK(RouteTouch(C, V, true, true, TouchAction::Up, pin) == C);

    // --- 6. Routed touches reach the viewport gesture state machine: single
    // finger -> orbit (right-button drag); two fingers -> pan + pinch. --------
    ViewportTouchNavigation nav;
    int cancelCalls = 0;
    auto cancel = [&] {
        ++cancelCalls;
        nav.Reset();
    };
    auto allowOrbit = [](QPointF) { return true; };
    CHECK(RouteTouch(O, V, true, chrome->AcceptsPointer(mid), TouchAction::Down, pin) == V);
    const auto begin = nav.Handle(QEvent::TouchBegin, {mid}, allowOrbit, cancel);
    CHECK(begin.handled && !begin.hasDrag && nav.Active());
    const QPointF moved = mid + QPointF(40.0, 20.0);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Move, pin) == V);
    const auto orbit = nav.Handle(QEvent::TouchUpdate, {moved}, allowOrbit, cancel);
    CHECK(orbit.handled && orbit.hasDrag && orbit.buttons == Qt::RightButton);
    CHECK(std::fabs(orbit.dragDelta.x() - 40.0) < 0.01 &&
          std::fabs(orbit.dragDelta.y() - 20.0) < 0.01);
    CHECK(orbit.wheelDelta == 0);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Up, pin) == V);
    const auto end = nav.Handle(QEvent::TouchEnd, {}, allowOrbit, cancel);
    CHECK(end.handled && end.ended && !nav.Active());

    // Two fingers on the chrome empty area: POINTER_DOWN keeps the pin, pan and
    // pinch both arrive at the viewport.
    const QPointF f1(chrome->width() * 0.45, chrome->height() * 0.5);
    const QPointF f2 = f1 + QPointF(120.0, 0.0);
    CHECK(!chrome->AcceptsPointer(f1) && !chrome->AcceptsPointer(f2));
    CHECK(RouteTouch(O, V, true, chrome->AcceptsPointer(f1), TouchAction::Down, pin) == V);
    CHECK(RouteTouch(O, V, true, chrome->AcceptsPointer(f2), TouchAction::PointerDown, pin) == V);
    const auto twoBegin = nav.Handle(QEvent::TouchBegin, {f1, f2}, allowOrbit, cancel);
    CHECK(twoBegin.handled && nav.Active());
    const QPointF f1p = f1 + QPointF(0.0, 30.0);
    const QPointF f2p = f2 + QPointF(20.0, 30.0) + QPointF(12.0, 0.0);
    CHECK(RouteTouch(O, V, true, false, TouchAction::Move, pin) == V);
    const auto twoMove = nav.Handle(QEvent::TouchUpdate, {f1p, f2p}, allowOrbit, cancel);
    CHECK(twoMove.handled && twoMove.hasDrag && twoMove.buttons == Qt::MiddleButton);
    CHECK(std::fabs(twoMove.dragDelta.x() - 16.0) < 0.01 &&
          std::fabs(twoMove.dragDelta.y() - 30.0) < 0.01);
    CHECK(twoMove.wheelDelta != 0);
    CHECK(RouteTouch(O, V, true, false, TouchAction::PointerUp, pin) == V);
    const auto twoEnd = nav.Handle(QEvent::TouchEnd, {}, allowOrbit, cancel);
    CHECK(twoEnd.handled && twoEnd.ended && !nav.Active());

    // --- 7. DPR 3 native overlay-local pixels convert to the logical point the
    // predicate uses; coverage stays on the chrome button. --------------------
    const QPointF native(dock2.x() * 3.0, dock2.y() * 3.0);
    const QPointF logical = TouchLogicalPoint(native, 3.0);
    CHECK(std::fabs(logical.x() - dock2.x()) < 1e-9 && std::fabs(logical.y() - dock2.y()) < 1e-9);
    CHECK(chrome->AcceptsPointer(logical));

    // --- 8. Classic shell never registers an overlay: a touch on the viewport
    // window itself always stays there. ---------------------------------------
    pin = {};
    CHECK(RouteTouch(V, V, false, false, TouchAction::Down, pin) == V);
    CHECK(RouteTouch(V, V, false, false, TouchAction::Move, pin) == V);
    CHECK(RouteTouch(V, V, false, false, TouchAction::Cancel, pin) == V);
    CHECK(!pin.active);

    shell.ShowEntry();
    app.processEvents();
    CHECK(!chrome->isVisible());

    if (failures)
        return 1;
    std::cout << "qt_velvet_overlay_route PASS\n";
    return 0;
}
