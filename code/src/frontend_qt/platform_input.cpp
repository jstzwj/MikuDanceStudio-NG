#include "platform_input.hpp"

#include <QGuiApplication>
#include <QInputMethod>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QScreen>
#include <QWheelEvent>
#include <QWindow>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include <algorithm>
#include <optional>

namespace mikudancestudio::qt {
namespace {
std::optional<PlatformInputSnapshot>& TestSnapshotOverride() {
    static std::optional<PlatformInputSnapshot> snapshot;
    return snapshot;
}

bool SameInsets(const PlatformInsets& a, const PlatformInsets& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom &&
           a.known == b.known;
}

bool SameSnapshot(const PlatformInputSnapshot& a, const PlatformInputSnapshot& b) {
    return a.os == b.os && a.form == b.form && a.touch == b.touch && a.pen == b.pen &&
           a.trackpad == b.trackpad && a.keyboard == b.keyboard &&
           a.maxTouchPoints == b.maxTouchPoints && a.tabletMode == b.tabletMode &&
           a.tabletModeKnown == b.tabletModeKnown && a.orientation == b.orientation &&
           a.logicalSize == b.logicalSize && a.devicePixelRatio == b.devicePixelRatio &&
           SameInsets(a.safeArea, b.safeArea) && SameInsets(a.keyboardInset, b.keyboardInset) &&
           a.recentPointer == b.recentPointer;
}
} // namespace

void SetPlatformInputOverrideForTest(const PlatformInputSnapshot& snapshot) {
    TestSnapshotOverride() = snapshot;
}

void ClearPlatformInputOverrideForTest() {
    TestSnapshotOverride().reset();
}

bool HasPlatformInputOverrideForTest() {
    return TestSnapshotOverride().has_value();
}

PlatformOs CurrentPlatform() {
#if defined(Q_OS_WIN)
    return PlatformOs::Windows;
#elif defined(Q_OS_ANDROID)
    return PlatformOs::Android;
#elif defined(Q_OS_MACOS)
    return PlatformOs::MacOs;
#elif defined(Q_OS_LINUX)
    return PlatformOs::Linux;
#else
    return PlatformOs::Other;
#endif
}

InputDeviceCapabilities SummarizeInputDevices(const QList<const QInputDevice*>& devices) {
    InputDeviceCapabilities result;
    for (const QInputDevice* device : devices) {
        if (!device)
            continue;
        const QInputDevice::DeviceType type = device->type();
        const auto* pointing = qobject_cast<const QPointingDevice*>(device);
        switch (type) {
        case QInputDevice::DeviceType::Keyboard:
            result.keyboard = true;
            break;
        case QInputDevice::DeviceType::TouchScreen:
            result.touch = true;
            if (pointing)
                result.maxTouchPoints = std::max(result.maxTouchPoints, pointing->maximumPoints());
            break;
        case QInputDevice::DeviceType::TouchPad:
            result.trackpad = true;
            break;
        case QInputDevice::DeviceType::Stylus:
        case QInputDevice::DeviceType::Airbrush:
            result.pen = true;
            break;
        default:
            break;
        }
        if (pointing) {
            const QPointingDevice::PointerType pointer = pointing->pointerType();
            if (pointer == QPointingDevice::PointerType::Pen ||
                pointer == QPointingDevice::PointerType::Eraser)
                result.pen = true;
        }
    }
    return result;
}

DeviceForm ResolveDeviceForm(PlatformOs os, const InputDeviceCapabilities& devices, bool tabletMode,
                             bool tabletModeKnown) {
    if (os == PlatformOs::Android)
        return DeviceForm::Tablet;
    if (os == PlatformOs::Windows) {
        // Some desktops report SM_CONVERTIBLESLATEMODE == 0 without any
        // digitizer; only a touch/pen device can actually use tablet form.
        if (tabletModeKnown && tabletMode && (devices.touch || devices.pen))
            return DeviceForm::Tablet;
        if (devices.touch || devices.pen)
            return devices.keyboard ? DeviceForm::Convertible2in1 : DeviceForm::Tablet;
        return DeviceForm::Desktop;
    }
    // Linux/macOS/Other: there is no portable convertible/tablet-mode probe.
    // A touch/pen device without a keyboard is treated as a tablet; touch
    // laptops keep the desktop form while their touch flag stays true.
    if ((devices.touch || devices.pen) && !devices.keyboard)
        return DeviceForm::Tablet;
    return DeviceForm::Desktop;
}

DeviceOrientation OrientationForSize(const QSizeF& logicalSize) {
    if (logicalSize.width() > 0.0 && logicalSize.height() > 0.0 &&
        logicalSize.height() > logicalSize.width())
        return DeviceOrientation::Portrait;
    return DeviceOrientation::Landscape;
}

PlatformInsets KeyboardInsetsFor(const QSizeF& windowSize, const QRectF& keyboardRectangle,
                                 bool rectangleKnown) {
    PlatformInsets result;
    result.known = rectangleKnown;
    if (!rectangleKnown)
        return result;
    if (windowSize.width() <= 0.0 || windowSize.height() <= 0.0 || !keyboardRectangle.isValid() ||
        keyboardRectangle.isEmpty())
        return result;
    const QRectF overlap = keyboardRectangle.intersected(QRectF(QPointF(0.0, 0.0), windowSize));
    if (overlap.isEmpty() || overlap.height() <= 0.0)
        return result;
    // The on-screen keyboard is a bottom-reserved band (also matching Android's
    // adjustResize/IME inset model). Floating keyboards reserve their overlap.
    result.bottom = overlap.height();
    return result;
}

PointerClass ClassifyPointerEvent(const QEvent* event) {
    if (!event)
        return PointerClass::Unknown;
    switch (event->type()) {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel:
        return PointerClass::Touch;
    case QEvent::TabletPress:
    case QEvent::TabletMove:
    case QEvent::TabletRelease:
    case QEvent::TabletEnterProximity:
    case QEvent::TabletLeaveProximity:
        return PointerClass::Pen;
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::Wheel:
    case QEvent::HoverEnter:
    case QEvent::HoverMove:
    case QEvent::HoverLeave: {
        const QSinglePointEvent* single = nullptr;
        if (event->type() == QEvent::Wheel)
            single = static_cast<const QWheelEvent*>(event);
        else if (event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverMove ||
                 event->type() == QEvent::HoverLeave)
            single = static_cast<const QHoverEvent*>(event);
        else
            single = static_cast<const QMouseEvent*>(event);
        const QPointingDevice* device = single ? single->pointingDevice() : nullptr;
        if (device) {
            const QPointingDevice::PointerType pointer = device->pointerType();
            if (pointer == QPointingDevice::PointerType::Pen ||
                pointer == QPointingDevice::PointerType::Eraser)
                return PointerClass::Pen;
            if (device->type() == QInputDevice::DeviceType::TouchPad)
                return PointerClass::Trackpad;
            if (device->type() == QInputDevice::DeviceType::TouchScreen ||
                pointer == QPointingDevice::PointerType::Finger)
                return PointerClass::Touch;
        }
        return PointerClass::Mouse;
    }
    default:
        return PointerClass::Unknown;
    }
}

bool UpdateRecentPointer(PlatformInputSnapshot& snapshot, const QEvent* event) {
    const PointerClass pointer = ClassifyPointerEvent(event);
    if (pointer == PointerClass::Unknown)
        return false;
    snapshot.recentPointer = pointer;
    return true;
}

PlatformInputSnapshot QueryPlatformInput(QWindow* window) {
    if (const auto& overrideSnapshot = TestSnapshotOverride())
        return *overrideSnapshot;
    PlatformInputSnapshot result;
    result.os = CurrentPlatform();
    InputDeviceCapabilities capabilities = SummarizeInputDevices(QInputDevice::devices());
    if (QInputDevice::primaryKeyboard())
        capabilities.keyboard = true;
#ifdef Q_OS_WIN
    const int digitizer = GetSystemMetrics(SM_DIGITIZER);
    if (digitizer & (NID_INTEGRATED_TOUCH | NID_EXTERNAL_TOUCH))
        capabilities.touch = true;
    if (digitizer & (NID_INTEGRATED_PEN | NID_EXTERNAL_PEN))
        capabilities.pen = true;
    const int maxTouches = GetSystemMetrics(SM_MAXIMUMTOUCHES);
    if (maxTouches > 0) {
        capabilities.touch = true;
        capabilities.maxTouchPoints = std::max(capabilities.maxTouchPoints, maxTouches);
    }
    const int convertible = GetSystemMetrics(SM_CONVERTIBLESLATEMODE);
    // A plain desktop can report 0 here with no digitizer (observed on the
    // Windows 10 1909 test host), so only trust the convertible state when
    // touch/pen hardware or the Tablet PC metric says this is a tablet-class
    // machine.
    if ((convertible == 0 || convertible == 1) &&
        (capabilities.touch || capabilities.pen || GetSystemMetrics(SM_TABLETPC) != 0)) {
        result.tabletModeKnown = true;
        result.tabletMode = convertible == 0;
    }
#endif
    result.touch = capabilities.touch;
    result.pen = capabilities.pen;
    result.trackpad = capabilities.trackpad;
    result.keyboard = capabilities.keyboard;
    result.maxTouchPoints = capabilities.maxTouchPoints;
    result.form =
        ResolveDeviceForm(result.os, capabilities, result.tabletMode, result.tabletModeKnown);

    QScreen* screen =
        (window && window->screen()) ? window->screen() : QGuiApplication::primaryScreen();
    if (window && window->width() > 0 && window->height() > 0) {
        result.logicalSize = QSizeF(window->size());
        result.devicePixelRatio = window->devicePixelRatio();
    } else if (screen) {
        result.logicalSize = QSizeF(screen->geometry().size());
        result.devicePixelRatio = screen->devicePixelRatio();
    } else {
        result.logicalSize = QSizeF();
        result.devicePixelRatio = 1.0;
    }
    result.orientation = OrientationForSize(result.logicalSize);
    // Window content is already fitted inside system bars/cutouts (Android
    // Activity) or has no system inset (desktop): zero logical safe area.
    result.safeArea = PlatformInsets();
    result.safeArea.known = true;
    if (QInputMethod* inputMethod = QGuiApplication::inputMethod()) {
        result.keyboardInset =
            KeyboardInsetsFor(result.logicalSize, inputMethod->keyboardRectangle(), true);
    } else {
        result.keyboardInset = PlatformInsets();
        result.keyboardInset.known = false;
    }
    return result;
}

PlatformInputMonitor::PlatformInputMonitor(QObject* parent) : QObject(parent) {
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this] { Refresh(); });
    connect(qGuiApp, &QGuiApplication::primaryScreenChanged, this, [this] { Refresh(); });
    if (QInputMethod* inputMethod = QGuiApplication::inputMethod())
        connect(inputMethod, &QInputMethod::keyboardRectangleChanged, this, [this] { Refresh(); });
}

PlatformInputMonitor::~PlatformInputMonitor() {
    DisconnectWindow();
}

void PlatformInputMonitor::SetWindow(QWindow* window) {
    if (window_ == window)
        return;
    DisconnectWindow();
    window_ = window;
    if (window_) {
        window_->installEventFilter(this);
        // Size/screen signals fire even when the platform does not deliver a
        // QEvent::Resize to a hidden/offscreen window (unit tests, headless).
        windowConnections_.append(
            connect(window_, &QWindow::widthChanged, this, [this] { Refresh(); }));
        windowConnections_.append(
            connect(window_, &QWindow::heightChanged, this, [this] { Refresh(); }));
        windowConnections_.append(
            connect(window_, &QWindow::screenChanged, this, [this] { Refresh(); }));
    }
}

void PlatformInputMonitor::DisconnectWindow() {
    for (const QMetaObject::Connection& connection : windowConnections_)
        disconnect(connection);
    windowConnections_.clear();
    if (window_) {
        window_->removeEventFilter(this);
        window_ = nullptr;
    }
}

PlatformInputSnapshot PlatformInputMonitor::Refresh() {
    PlatformInputSnapshot next = QueryPlatformInput(window_);
    const bool different = !hasCurrent_ || !SameSnapshot(current_, next);
    current_ = next;
    hasCurrent_ = true;
    if (different && changed)
        changed(current_);
    return current_;
}

bool PlatformInputMonitor::NotePointerEvent(const QEvent* event) {
    const PointerClass previous = current_.recentPointer;
    if (!UpdateRecentPointer(current_, event))
        return false;
    if (!hasCurrent_ || current_.recentPointer != previous) {
        hasCurrent_ = true;
        if (changed)
            changed(current_);
    }
    return true;
}

bool PlatformInputMonitor::eventFilter(QObject* watched, QEvent* event) {
    if (watched == window_ && event) {
        switch (event->type()) {
        case QEvent::Resize:
        case QEvent::ScreenChangeInternal:
        case QEvent::DevicePixelRatioChange:
        case QEvent::WindowStateChange:
            Refresh();
            break;
        default:
            break;
        }
    }
    return QObject::eventFilter(watched, event);
}

} // namespace mikudancestudio::qt
