#pragma once
#include <QPointer>
#include <QPlatformSurfaceEvent>
#include <QWindow>
#include <atomic>
namespace mikudancestudio::qt {
// A QWindow can destroy/recreate its native surface without being deleted.
// Each lease belongs to one generation; an old backend must never revive when
// the same QWindow later acquires a different native handle.
class QtWindowLease : public QObject {
public:
    explicit QtWindowLease(QWindow& value) : window(&value), drawable(!value.size().isEmpty()) {
        value.installEventFilter(this);
        connect(&value, &QObject::destroyed, this, [this] { nativeAlive = false; });
    }
    // The platform event filter owns the Qt objects. WSI polls only these flags.
    QPointer<QWindow> window;
    std::atomic_bool nativeAlive{true};
    std::atomic_bool drawable;

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Resize)
            drawable = !window->size().isEmpty();
        if (event->type() == QEvent::PlatformSurface &&
            static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() ==
                QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
            nativeAlive = false;
        return false;
    }
};
}
