#pragma once

#include <QEvent>
#include <QInputDevice>
#include <QList>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QtGlobal>
#include <functional>

class QScreen;
class QWindow;

namespace mikudancestudio::qt {

// Shared platform/input capabilities for tablet adaptation (W-15 / W167 M1).
// This layer only reads actual Qt input devices and Win32 metrics; it never
// invents a capability. Qt 6.8.3 has no public QWindow::safeAreaMargins():
// Android EditorActivity keeps content inside system bars/cutouts
// (WindowCompat.setDecorFitsSystemWindows(true)), and desktop windows have no
// system safe-area inset, so window-content safeArea is zero on the current
// targets. Soft-keyboard insets come from QInputMethod::keyboardRectangle().
enum class PlatformOs {
    Windows,
    Linux,
    MacOs,
    Android,
    Other
};
enum class DeviceForm {
    Desktop,
    Tablet,
    Convertible2in1
};
enum class PointerClass {
    Mouse,
    Touch,
    Pen,
    Trackpad,
    Unknown
};
enum class DeviceOrientation {
    Landscape,
    Portrait
};

struct PlatformInsets {
    qreal left = 0.0;
    qreal top = 0.0;
    qreal right = 0.0;
    qreal bottom = 0.0;
    bool known = false;

    bool isZero() const { return left == 0.0 && top == 0.0 && right == 0.0 && bottom == 0.0; }
};

struct InputDeviceCapabilities {
    bool touch = false;
    bool pen = false;
    bool trackpad = false;
    bool keyboard = false;
    int maxTouchPoints = 0;
};

// UI-facing snapshot. All lengths are logical pixels in window coordinates.
struct PlatformInputSnapshot {
    PlatformOs os = PlatformOs::Other;
    DeviceForm form = DeviceForm::Desktop;
    bool touch = false;
    bool pen = false;
    bool trackpad = false;
    bool keyboard = false;
    int maxTouchPoints = 0;
    bool tabletMode = false;
    bool tabletModeKnown = false;
    DeviceOrientation orientation = DeviceOrientation::Landscape;
    QSizeF logicalSize;
    qreal devicePixelRatio = 1.0;
    PlatformInsets safeArea;
    PlatformInsets keyboardInset;
    PointerClass recentPointer = PointerClass::Mouse;
};

PlatformOs CurrentPlatform();

// Pure helpers, exposed so callers/tests can inject fake devices or events.
InputDeviceCapabilities SummarizeInputDevices(const QList<const QInputDevice*>& devices);
DeviceForm ResolveDeviceForm(PlatformOs os, const InputDeviceCapabilities& devices, bool tabletMode,
                             bool tabletModeKnown);
DeviceOrientation OrientationForSize(const QSizeF& logicalSize);
PlatformInsets KeyboardInsetsFor(const QSizeF& windowSize, const QRectF& keyboardRectangle,
                                 bool rectangleKnown);
PointerClass ClassifyPointerEvent(const QEvent* event);
bool UpdateRecentPointer(PlatformInputSnapshot& snapshot, const QEvent* event);

// Detects platform, device form, input capabilities, window/screen size, DPR,
// orientation, safe area and keyboard inset. Passing a window is recommended:
// orientation/size/DPR then follow that window instead of the primary screen.
PlatformInputSnapshot QueryPlatformInput(QWindow* window = nullptr);

// W290/W-15 M1-min: deterministic snapshot injection for offscreen unit tests
// (rotation, soft-keyboard inset, safe area, tablet form). While an override is
// set, QueryPlatformInput() returns it verbatim and never reads Qt/hardware.
// Production code must not call the setters; tests must clear the override
// before checking native values.
void SetPlatformInputOverrideForTest(const PlatformInputSnapshot& snapshot);
void ClearPlatformInputOverrideForTest();
bool HasPlatformInputOverrideForTest();

// W290/W-15 M1-min: refresh hook for the Velvet window policy. It owns the
// latest snapshot and re-queries it on window resize/DPR/screen/state changes,
// QInputMethod::keyboardRectangleChanged, application state changes and
// primary-screen changes. Assign `changed` to the layout/window-policy code.
// Offscreen tests drive the same path with SetPlatformInputOverrideForTest()
// followed by Refresh().
class PlatformInputMonitor final : public QObject {
public:
    explicit PlatformInputMonitor(QObject* parent = nullptr);
    ~PlatformInputMonitor() override;
    // Observe this window; null follows the primary screen. Does not emit by
    // itself: call Refresh() to seed Current() (or set a test override first).
    void SetWindow(QWindow* window);
    QWindow* Window() const { return window_; }
    const PlatformInputSnapshot& Current() const { return current_; }
    // Re-queries now and emits Changed() when the snapshot differs from Current().
    PlatformInputSnapshot Refresh();
    // Feeds a real pointer/touch/pen event into recentPointer (hit-tier
    // switching) and emits Changed() when the class changed.
    bool NotePointerEvent(const QEvent* event);
    // Invoked on the GUI thread after Refresh()/NotePointerEvent() changes the
    // snapshot. The monitor does not call it before a snapshot was seeded.
    std::function<void(const PlatformInputSnapshot&)> changed;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void DisconnectWindow();
    QWindow* window_ = nullptr;
    QList<QMetaObject::Connection> windowConnections_;
    PlatformInputSnapshot current_;
    bool hasCurrent_ = false;
};

inline bool IsTabletForm(DeviceForm form) {
    return form == DeviceForm::Tablet || form == DeviceForm::Convertible2in1;
}

} // namespace mikudancestudio::qt
