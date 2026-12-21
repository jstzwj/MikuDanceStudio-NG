// Viewport touch-navigation routing tests (W-15 / W167 M1).
// Pure state-machine tests for the shared Android/Windows touch contract:
// single-finger orbit, two-finger pan + pinch, finger-count transitions and
// end/cancel handling. No render device or window is required.

#include "viewport_touch.hpp"

#include <QLineF>
#include <QPointF>

#include <cmath>
#include <iostream>

using namespace mikudancestudio::qt;

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n';                           \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

int main() {
    ViewportTouchNavigation nav;
    int cancelCalls = 0;
    int orbitCalls = 0;
    auto cancel = [&] {
        ++cancelCalls;
        nav.Reset();
    };
    auto denyOrbit = [&](QPointF) {
        ++orbitCalls;
        return false;
    };
    auto allowOrbit = [&](QPointF) {
        ++orbitCalls;
        return true;
    };
    ViewportTouchNavigation::PointList one{QPointF(100.0, 100.0)};

    // --- non-touch events are ignored ---
    {
        const auto step = nav.Handle(QEvent::MouseButtonPress, one, denyOrbit, cancel);
        CHECK(!step.handled && !step.ended && !step.hasDrag);
        CHECK(!nav.Active());
        CHECK(orbitCalls == 0 && cancelCalls == 0);
    }

    // --- single finger off the camera route is not consumed ---
    // The existing synthesized-mouse/tool path must remain available.
    {
        const auto step = nav.Handle(QEvent::TouchBegin, one, denyOrbit, cancel);
        CHECK(!step.handled);
        CHECK(!nav.Active());
        CHECK(orbitCalls == 1);
        CHECK(cancelCalls == 0);
    }

    // --- single-finger orbit ---
    {
        orbitCalls = 0;
        cancelCalls = 0;
        const auto begin = nav.Handle(QEvent::TouchBegin, one, allowOrbit, cancel);
        CHECK(begin.handled && !begin.hasDrag && !begin.ended);
        CHECK(cancelCalls == 1);
        CHECK(orbitCalls == 1);
        CHECK(nav.Active());
        CHECK(std::fabs(nav.Center().x() - 100.0) < 0.01);
        CHECK(nav.Span() == 0.0);

        const auto move =
            nav.Handle(QEvent::TouchUpdate, {QPointF(110.0, 105.0)}, allowOrbit, cancel);
        CHECK(move.handled && move.hasDrag && !move.ended);
        CHECK(move.buttons == Qt::RightButton);
        CHECK(std::fabs(move.dragDelta.x() - 10.0) < 0.01);
        CHECK(std::fabs(move.dragDelta.y() - 5.0) < 0.01);
        CHECK(move.wheelDelta == 0);
        CHECK(orbitCalls == 1); // not re-evaluated while already navigating
        CHECK(cancelCalls == 1);
        CHECK(std::fabs(nav.Center().x() - 110.0) < 0.01);
        CHECK(std::fabs(nav.Center().y() - 105.0) < 0.01);

        const auto same =
            nav.Handle(QEvent::TouchUpdate, {QPointF(110.0, 105.0)}, allowOrbit, cancel);
        CHECK(same.handled && !same.hasDrag && !same.ended);
        CHECK(same.wheelDelta == 0);
        CHECK(cancelCalls == 1);

        const auto end = nav.Handle(QEvent::TouchEnd, {}, allowOrbit, cancel);
        CHECK(end.handled && end.ended && !end.hasDrag);
        CHECK(!nav.Active());
        CHECK(nav.Span() == 0.0);
        CHECK(cancelCalls == 1);

        const auto trailingEnd = nav.Handle(QEvent::TouchEnd, {}, allowOrbit, cancel);
        CHECK(!trailingEnd.handled); // already inactive
        CHECK(cancelCalls == 1);
    }

    // --- two-finger pan + pinch (multi-touch is allowed even if orbit is not) ---
    {
        nav.Reset();
        cancelCalls = 0;
        orbitCalls = 0;
        const auto begin = nav.Handle(
            QEvent::TouchBegin, {QPointF(100.0, 100.0), QPointF(200.0, 100.0)}, denyOrbit, cancel);
        CHECK(begin.handled && !begin.hasDrag && !begin.ended);
        CHECK(cancelCalls == 1);
        CHECK(orbitCalls == 0); // points.size() > 1 short-circuits the orbit check
        CHECK(nav.Active());
        CHECK(std::fabs(nav.Center().x() - 150.0) < 0.01);
        CHECK(std::fabs(nav.Span() - 100.0) < 0.01);

        // Translation only: middle-button pan, no zoom.
        const auto pan = nav.Handle(
            QEvent::TouchUpdate, {QPointF(100.0, 110.0), QPointF(200.0, 110.0)}, denyOrbit, cancel);
        CHECK(pan.handled && pan.hasDrag && !pan.ended);
        CHECK(pan.buttons == Qt::MiddleButton);
        CHECK(std::fabs(pan.dragDelta.x()) < 0.01);
        CHECK(std::fabs(pan.dragDelta.y() - 10.0) < 0.01);
        CHECK(pan.wheelDelta == 0);

        // Span 100 -> 110 with a small translation: +120 wheel delta.
        const auto pinch = nav.Handle(
            QEvent::TouchUpdate, {QPointF(90.0, 110.0), QPointF(200.0, 110.0)}, denyOrbit, cancel);
        CHECK(pinch.handled && pinch.hasDrag);
        CHECK(pinch.buttons == Qt::MiddleButton);
        CHECK(std::fabs(pinch.dragDelta.x() + 5.0) < 0.01);
        CHECK(pinch.wheelDelta == 120);

        // No change: handled but no drag/zoom.
        const auto still = nav.Handle(
            QEvent::TouchUpdate, {QPointF(90.0, 110.0), QPointF(200.0, 110.0)}, denyOrbit, cancel);
        CHECK(still.handled && !still.hasDrag);
        CHECK(still.wheelDelta == 0);

        // 2 -> 1 finger: mode change cancels input and re-anchors; no jump drag.
        const auto toOne =
            nav.Handle(QEvent::TouchUpdate, {QPointF(100.0, 100.0)}, denyOrbit, cancel);
        CHECK(toOne.handled && !toOne.hasDrag && !toOne.ended);
        CHECK(cancelCalls == 2);
        CHECK(nav.Active());
        CHECK(nav.Span() == 0.0);
        CHECK(std::fabs(nav.Center().x() - 100.0) < 0.01);

        // Now navigating, orbit is permitted without re-evaluating the route.
        const auto orbit =
            nav.Handle(QEvent::TouchUpdate, {QPointF(110.0, 100.0)}, denyOrbit, cancel);
        CHECK(orbit.handled && orbit.hasDrag);
        CHECK(orbit.buttons == Qt::RightButton);
        CHECK(std::fabs(orbit.dragDelta.x() - 10.0) < 0.01);
        CHECK(orbit.wheelDelta == 0);
        CHECK(orbitCalls == 0);

        // 1 -> 2 fingers: mode change cancels again; next move pans.
        const auto backToTwo = nav.Handle(
            QEvent::TouchUpdate, {QPointF(100.0, 100.0), QPointF(180.0, 100.0)}, denyOrbit, cancel);
        CHECK(backToTwo.handled && !backToTwo.hasDrag);
        CHECK(cancelCalls == 3);
        CHECK(std::fabs(nav.Span() - 80.0) < 0.01);
        const auto panAgain = nav.Handle(
            QEvent::TouchUpdate, {QPointF(100.0, 120.0), QPointF(180.0, 120.0)}, denyOrbit, cancel);
        CHECK(panAgain.handled && panAgain.hasDrag);
        CHECK(panAgain.buttons == Qt::MiddleButton);
        CHECK(std::fabs(panAgain.dragDelta.y() - 20.0) < 0.01);
        CHECK(panAgain.wheelDelta == 0);

        const auto end = nav.Handle(QEvent::TouchEnd, {}, denyOrbit, cancel);
        CHECK(end.handled && end.ended && !nav.Active());
        CHECK(cancelCalls == 3);
    }

    // --- TouchCancel while active ends the gesture; inactive cancel is ignored ---
    {
        nav.Reset();
        cancelCalls = 0;
        auto begin = nav.Handle(QEvent::TouchBegin, {QPointF(10.0, 10.0), QPointF(30.0, 10.0)},
                                denyOrbit, cancel);
        CHECK(begin.handled && nav.Active());
        const auto cancelStep = nav.Handle(
            QEvent::TouchCancel, {QPointF(10.0, 10.0), QPointF(30.0, 10.0)}, denyOrbit, cancel);
        CHECK(cancelStep.handled && cancelStep.ended && !nav.Active());
        const auto extra = nav.Handle(QEvent::TouchCancel, {}, denyOrbit, cancel);
        CHECK(!extra.handled);
    }

    // --- empty/fingerless touch frames are ignored and leave navigation intact ---
    {
        nav.Reset();
        cancelCalls = 0;
        const auto begin =
            nav.Handle(QEvent::TouchBegin, {QPointF(50.0, 50.0)}, allowOrbit, cancel);
        CHECK(begin.handled && nav.Active());
        const auto empty = nav.Handle(QEvent::TouchUpdate, {}, allowOrbit, cancel);
        CHECK(!empty.handled);
        CHECK(nav.Active()); // unchanged, matching the original Android guard
        const auto move =
            nav.Handle(QEvent::TouchUpdate, {QPointF(60.0, 50.0)}, allowOrbit, cancel);
        CHECK(move.handled && move.hasDrag);
        CHECK(std::fabs(move.dragDelta.x() - 10.0) < 0.01);
        const auto end = nav.Handle(QEvent::TouchEnd, {}, allowOrbit, cancel);
        CHECK(end.handled && end.ended);
    }

    // --- pinch zoom out gives a negative wheel delta ---
    {
        nav.Reset();
        cancelCalls = 0;
        auto begin = nav.Handle(QEvent::TouchBegin, {QPointF(0.0, 0.0), QPointF(110.0, 0.0)},
                                denyOrbit, cancel);
        CHECK(begin.handled);
        const auto shrink = nav.Handle(QEvent::TouchUpdate,
                                       {QPointF(0.0, 0.0), QPointF(100.0, 0.0)}, denyOrbit, cancel);
        CHECK(shrink.handled);
        CHECK(shrink.wheelDelta == -120);
    }

    // --- after TouchCancel a fresh touch is re-evaluated; stale single-finger updates pass ---
    // --- the orbit guard without resuming a cancelled gesture (W382 plan-A cleanup). ---
    {
        nav.Reset();
        cancelCalls = 0;
        orbitCalls = 0;
        auto begin = nav.Handle(QEvent::TouchBegin, {QPointF(20.0, 20.0)}, allowOrbit, cancel);
        CHECK(begin.handled && nav.Active());
        const auto cancelled =
            nav.Handle(QEvent::TouchCancel, {QPointF(20.0, 20.0)}, allowOrbit, cancel);
        CHECK(cancelled.handled && cancelled.ended && !nav.Active());
        const auto stale =
            nav.Handle(QEvent::TouchUpdate, {QPointF(80.0, 40.0)}, denyOrbit, cancel);
        CHECK(!stale.handled);
        CHECK(!nav.Active());
        orbitCalls = 0;
        auto again = nav.Handle(QEvent::TouchBegin, {QPointF(30.0, 30.0)}, allowOrbit, cancel);
        CHECK(again.handled && nav.Active());
        CHECK(orbitCalls == 1);
        const auto rest = nav.Handle(QEvent::TouchUpdate, {QPointF(40.0, 30.0)}, denyOrbit, cancel);
        CHECK(rest.handled && rest.hasDrag && !rest.ended);
        CHECK(rest.buttons == Qt::RightButton);
        CHECK(std::fabs(rest.dragDelta.x() - 10.0) < 0.01);
        CHECK(orbitCalls == 1); // route not re-evaluated while the new gesture is active
        const auto end = nav.Handle(QEvent::TouchEnd, {}, denyOrbit, cancel);
        CHECK(end.handled && end.ended && !nav.Active());
    }

    std::cout << "Viewport touch: orbit, pan, pinch, transitions, cancel and guard cases passed\n";
    return 0;
}
