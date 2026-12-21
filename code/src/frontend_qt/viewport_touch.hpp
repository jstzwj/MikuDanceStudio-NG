#pragma once

#include <QEvent>
#include <QList>
#include <QPointF>
#include <Qt>

#include <functional>

namespace mikudancestudio::qt {

// Camera-navigation routing for touch events on the Viewport QWindow.
//
// Behaviour matches the existing Android adapter and is now shared with
// Windows: an already-started gesture, any multi-touch gesture, or a
// single-finger touch on the camera route (no model selected and tool 0) is
// handled as one-finger orbit (right-button drag) or two-finger pan + pinch
// (middle-button drag and wheel zoom). Other touches are not consumed, so Qt
// can synthesize the existing mouse path. TouchEnd/TouchCancel while active
// end the gesture and clear the camera interaction mark.
//
// The class is UI/render independent so routing and size conversion can be
// unit-tested without a render device. Pen (QTabletEvent) and touchpad input
// are deliberately left to Qt's native mouse/wheel path; pressure/tilt are out
// of scope for M1.
class ViewportTouchNavigation {
public:
    struct Step {
        bool handled = false;
        bool hasDrag = false;
        QPointF dragDelta;                       // logical delta since previous center
        Qt::MouseButtons buttons = Qt::NoButton; // RightButton orbit / MiddleButton pan
        int wheelDelta = 0;
        bool ended = false; // handled touch end/cancel; Viewport clears its interaction mark
    };

    using PointList = QList<QPointF>;
    using OrbitAllowed = std::function<bool(QPointF)>;
    using CancelInput = std::function<void()>;

    Step Handle(QEvent::Type type, const PointList& points, const OrbitAllowed& orbitAllowed,
                const CancelInput& cancelInput);
    bool Active() const { return active_; }
    void Reset();
    QPointF Center() const { return center_; }
    double Span() const { return span_; }

private:
    bool active_ = false;
    QPointF center_;
    double span_ = 0.0;
};

} // namespace mikudancestudio::qt
