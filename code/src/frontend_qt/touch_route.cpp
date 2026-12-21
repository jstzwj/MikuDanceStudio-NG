#include "touch_route.hpp"

namespace mikudancestudio::qt {

TouchAction TouchActionFromAndroid(int actionMasked) {
    switch (actionMasked) {
    case 0:
        return TouchAction::Down;
    case 1:
        return TouchAction::Up;
    case 2:
        return TouchAction::Move;
    case 3:
        return TouchAction::Cancel;
    case 5:
        return TouchAction::PointerDown;
    case 6:
        return TouchAction::PointerUp;
    default:
        return TouchAction::Other;
    }
}

QPointF TouchLogicalPoint(const QPointF& localNative, qreal devicePixelRatio) {
    if (!(devicePixelRatio > 0.0))
        return localNative;
    return QPointF(localNative.x() / devicePixelRatio, localNative.y() / devicePixelRatio);
}

const void* RouteTouch(const void* source, const void* viewport, bool overlay, bool accepts,
                       TouchAction action, TouchGesturePin& pin) {
    const auto begin = [&](const void* src) {
        // Only an overlay that rejects the DOWN point passes the gesture to the
        // viewport; without a registered viewport it stays on its source.
        const void* target = (overlay && !accepts && viewport) ? viewport : src;
        pin.source = src;
        pin.target = target;
        pin.active = true;
        return target;
    };
    if (action == TouchAction::Down)
        return begin(source);
    if (action == TouchAction::PointerDown && (!pin.active || pin.source != source))
        return begin(source);
    const bool end = action == TouchAction::Up || action == TouchAction::Cancel;
    if (pin.active && pin.source == source && pin.target) {
        const void* target = pin.target;
        if (end)
            pin = {};
        return target;
    }
    if (end)
        pin = {};
    return source;
}

const void* ModalTouchCapture(const void* source, const void* modal, bool modalCoversPoint) {
    if (!modal || modal == source || !modalCoversPoint)
        return nullptr;
    return modal;
}

} // namespace mikudancestudio::qt
