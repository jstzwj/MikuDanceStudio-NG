#include "viewport_touch.hpp"

#include <QLineF>

#include <cmath>

namespace mikudancestudio::qt {

ViewportTouchNavigation::Step ViewportTouchNavigation::Handle(QEvent::Type type,
                                                              const PointList& points,
                                                              const OrbitAllowed& orbitAllowed,
                                                              const CancelInput& cancelInput) {
    Step step;
    if (type != QEvent::TouchBegin && type != QEvent::TouchUpdate && type != QEvent::TouchEnd &&
        type != QEvent::TouchCancel)
        return step;

    if (type == QEvent::TouchEnd || type == QEvent::TouchCancel) {
        if (!active_)
            return step;
        active_ = false;
        center_ = {};
        span_ = 0.0;
        step.handled = true;
        step.ended = true;
        return step;
    }

    if (points.isEmpty())
        return step;
    const QPointF center = points.size() > 1 ? (points[0] + points[1]) / 2.0 : points[0];
    const double span = points.size() > 1 ? QLineF(points[0], points[1]).length() : 0.0;
    const bool allowed =
        active_ || points.size() > 1 || (orbitAllowed && orbitAllowed(points[0]));
    if (!allowed)
        return step;

    if (active_ && ((span > 0.0) == (span_ > 0.0))) {
        const QPointF delta = center - center_;
        if (!delta.isNull()) {
            step.hasDrag = true;
            step.dragDelta = delta;
            step.buttons = span > 0.0 ? Qt::MiddleButton : Qt::RightButton;
        }
        if (span > 0.0 && span_ > 0.0)
            step.wheelDelta = qRound(120.0 * std::log(span / span_) / std::log(1.1));
    } else {
        // First touch, or a finger-count mode change (1 <-> 2): preserve the
        // Android contract of cancelling any active drag before re-anchoring.
        if (cancelInput)
            cancelInput();
    }
    active_ = true;
    center_ = center;
    span_ = span;
    step.handled = true;
    return step;
}

void ViewportTouchNavigation::Reset() {
    active_ = false;
    center_ = {};
    span_ = 0.0;
}

} // namespace mikudancestudio::qt
