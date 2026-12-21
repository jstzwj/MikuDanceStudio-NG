#pragma once
#include <QPointF>
#include <QtGlobal>

namespace mikudancestudio::qt {

// W372 touch scheme A: Android overlay -> viewport pass-through, pure routing
// logic (no QWindow/Android dependencies so it is unit-testable off-device).
struct TouchGesturePin {
    const void* source = nullptr;
    const void* target = nullptr;
    bool active = false;
};

// Android MotionEvent.getActionMasked() values used by the pinned routing.
enum class TouchAction {
    Down,
    PointerDown,
    Move,
    PointerUp,
    Up,
    Cancel,
    Other
};

TouchAction TouchActionFromAndroid(int actionMasked);

// The adapter's local touch coordinates are native pixels of the hit view;
// overlay predicates (AcceptsPointer) work in logical widget coordinates.
QPointF TouchLogicalPoint(const QPointF& localNative, qreal devicePixelRatio);

// Route one touch event to its delivery window (opaque QWindow pointers).
// - source: the window that received the Android touch.
// - viewport: the registered viewport window (may be null).
// - overlay/accepts: whether source is a registered overlay and its predicate
//   result at the DOWN logical point (ignored for non-overlays).
// DOWN (or POINTER_DOWN without an active gesture) decides and pins the target
// for the whole gesture; MOVE/POINTER_UP keep the pinned target; UP/CANCEL
// deliver to the pinned target and clear the pin. A gesture never switches its
// target mid-way. Without a pinned gesture the event stays on its source.
const void* RouteTouch(const void* source, const void* viewport, bool overlay, bool accepts,
                       TouchAction action, TouchGesturePin& pin);

// W-403/W-407: on Android a fullscreen promoted overlay (Velvet chrome/hud) can
// be stacked above a modal dialog, so Android delivers touches over the dialog
// to the overlay view. When a modal dialog window is active and the DOWN point
// is inside it, the gesture belongs to the dialog: returns the dialog window,
// otherwise null (no capture; normal routing applies).
const void* ModalTouchCapture(const void* source, const void* modal, bool modalCoversPoint);

} // namespace mikudancestudio::qt
