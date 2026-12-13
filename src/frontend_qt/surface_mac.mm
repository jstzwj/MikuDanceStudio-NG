#include "viewport.hpp"
#include "surface_lease.hpp"
#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>
namespace mikudancestudio::qt {
namespace {
struct Lease : QtWindowLease {
    using QtWindowLease::QtWindowLease;
    CAMetalLayer* __strong layer;
    bool eventFilter(QObject* object, QEvent* event) override {
        if (event->type() == QEvent::DevicePixelRatioChange ||
            event->type() == QEvent::ScreenChangeInternal)
            layer.contentsScale = window->devicePixelRatio();
        return QtWindowLease::eventFilter(object, event);
    }
};
}
std::shared_ptr<const rhi::WindowSurfaceSource> QtSurface(QWindow& window, std::string& reason) {
    window.create();
    NSView* view = (__bridge NSView*)reinterpret_cast<void*>(window.winId());
    if (!view) {
        reason = "qt-cocoa-view-unavailable";
        return {};
    }
    auto lease = std::make_shared<Lease>(window);
    lease->layer = [CAMetalLayer layer];
    lease->layer.contentsScale = window.devicePixelRatio();
    view.wantsLayer = YES;
    view.layer = lease->layer;
    rhi::NativeWindow native{rhi::WindowSystem::Cocoa,
                             reinterpret_cast<std::uintptr_t>((__bridge void*)lease->layer)};
    return rhi::CreateWindowSurface(
        native, 0, lease,
        [lease] {
            if (!lease->nativeAlive)
                return rhi::SurfaceHealth::Removed;
            return lease->drawable ? rhi::SurfaceHealth::Ready : rhi::SurfaceHealth::Suspended;
        },
        reason);
}
}
