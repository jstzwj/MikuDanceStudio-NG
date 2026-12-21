#pragma once
#include <QPointF>
#include <functional>
class QWidget;
class QWindow;
namespace mikudancestudio::qt {
void InstallAndroidInput();

// W372 touch scheme A (Android): a promoted Velvet overlay (chrome/coach/hud)
// registers a predicate evaluated in its logical widget coordinates. When a
// finger goes DOWN on a point the predicate rejects, the whole gesture
// (DOWN/MOVE/UP/CANCEL) is delivered to the viewport window instead, so the
// overlay never swallows scene touches. Register after the overlay's native
// window exists (windowHandle()/winId()); destroyed windows are removed
// automatically. An empty function unregisters.
void SetOverlayTouchAccepts(QWindow* overlay, std::function<bool(const QPointF&)> accepts);
void SetOverlayTouchAccepts(QWidget* overlay, std::function<bool(const QPointF&)> accepts);
// The current editor viewport window (registered by CreateViewport on Android).
void SetAndroidViewportTouchWindow(QWindow* viewport);
}
