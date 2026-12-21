// Platform/input capability snapshot tests (W-15 / W167 M1).
// Runs without a display (offscreen QGuiApplication). Hardware-specific
// values (touch/pen presence) are only checked for invariants here; pure
// helpers below are exercised with fake input devices/events.

#include "platform_input.hpp"

#include <QEvent>
#include <QGuiApplication>
#include <QInputDevice>
#include <QMouseEvent>
#include <QPoint>
#include <QPointingDevice>
#include <QSizeF>
#include <QWheelEvent>
#include <QWindow>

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

int main(int argc, char** argv) {
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    QGuiApplication app(argc, argv);

#if defined(Q_OS_WIN)
    CHECK(CurrentPlatform() == PlatformOs::Windows);
#elif defined(Q_OS_ANDROID)
    CHECK(CurrentPlatform() == PlatformOs::Android);
#elif defined(Q_OS_MACOS)
    CHECK(CurrentPlatform() == PlatformOs::MacOs);
#elif defined(Q_OS_LINUX)
    CHECK(CurrentPlatform() == PlatformOs::Linux);
#else
    CHECK(CurrentPlatform() == PlatformOs::Other);
#endif

    // --- device summarization with fake devices ---
    const auto touchCaps = QInputDevice::Capability::Position | QInputDevice::Capability::Area;
    QPointingDevice touchscreen(QStringLiteral("test touchscreen"), 1,
                                QInputDevice::DeviceType::TouchScreen,
                                QPointingDevice::PointerType::Finger, touchCaps, 10, 0);
    QPointingDevice touchpad(QStringLiteral("test touchpad"), 2, QInputDevice::DeviceType::TouchPad,
                             QPointingDevice::PointerType::Finger, touchCaps, 5, 0);
    QPointingDevice pen(QStringLiteral("test pen"), 3, QInputDevice::DeviceType::Stylus,
                        QPointingDevice::PointerType::Pen,
                        QInputDevice::Capability::Position | QInputDevice::Capability::Hover, 1, 0);
    QPointingDevice mouse(QStringLiteral("test mouse"), 4, QInputDevice::DeviceType::Mouse,
                          QPointingDevice::PointerType::Generic, touchCaps, 1, 3);
    QInputDevice keyboard(QStringLiteral("test keyboard"), 5, QInputDevice::DeviceType::Keyboard);

    const InputDeviceCapabilities all =
        SummarizeInputDevices({&touchscreen, &touchpad, &pen, &mouse, &keyboard, nullptr});
    CHECK(all.touch);
    CHECK(all.pen);
    CHECK(all.trackpad);
    CHECK(all.keyboard);
    CHECK(all.maxTouchPoints == 10);

    const InputDeviceCapabilities onlyMouse = SummarizeInputDevices({&mouse});
    CHECK(!onlyMouse.touch);
    CHECK(!onlyMouse.pen);
    CHECK(!onlyMouse.trackpad);
    CHECK(!onlyMouse.keyboard);
    CHECK(onlyMouse.maxTouchPoints == 0);

    const InputDeviceCapabilities onlyPad = SummarizeInputDevices({&touchpad});
    CHECK(onlyPad.trackpad);
    CHECK(!onlyPad.touch);
    CHECK(!onlyPad.pen);

    const InputDeviceCapabilities onlyPen = SummarizeInputDevices({&pen});
    CHECK(onlyPen.pen);
    CHECK(!onlyPen.touch);
    CHECK(!onlyPen.keyboard);

    const InputDeviceCapabilities touchOnly = SummarizeInputDevices({&touchscreen});
    CHECK(touchOnly.touch);
    CHECK(touchOnly.maxTouchPoints == 10);
    CHECK(!touchOnly.trackpad);

    const InputDeviceCapabilities empty = SummarizeInputDevices({});
    CHECK(!empty.touch && !empty.pen && !empty.trackpad && !empty.keyboard);
    CHECK(empty.maxTouchPoints == 0);

    // --- device form resolution ---
    InputDeviceCapabilities touchKeyboard;
    touchKeyboard.touch = true;
    touchKeyboard.keyboard = true;
    InputDeviceCapabilities touchPenKeyboard;
    touchPenKeyboard.touch = true;
    touchPenKeyboard.pen = true;
    touchPenKeyboard.keyboard = true;
    InputDeviceCapabilities touchOnlyCaps;
    touchOnlyCaps.touch = true;
    InputDeviceCapabilities desktopCaps;
    desktopCaps.keyboard = true;

    CHECK(ResolveDeviceForm(PlatformOs::Windows, touchPenKeyboard, true, true) ==
          DeviceForm::Tablet);
    CHECK(ResolveDeviceForm(PlatformOs::Windows, touchKeyboard, true, true) == DeviceForm::Tablet);
    CHECK(ResolveDeviceForm(PlatformOs::Windows, touchPenKeyboard, false, true) ==
          DeviceForm::Convertible2in1);
    CHECK(ResolveDeviceForm(PlatformOs::Windows, touchOnlyCaps, false, true) == DeviceForm::Tablet);
    CHECK(ResolveDeviceForm(PlatformOs::Windows, touchKeyboard, false, true) ==
          DeviceForm::Convertible2in1);
    CHECK(ResolveDeviceForm(PlatformOs::Windows, desktopCaps, false, true) == DeviceForm::Desktop);
    // A desktop without touch/pen stays desktop even if a platform metric
    // spuriously reports tablet mode.
    CHECK(ResolveDeviceForm(PlatformOs::Windows, desktopCaps, true, true) == DeviceForm::Desktop);
    CHECK(ResolveDeviceForm(PlatformOs::Windows, desktopCaps, false, false) == DeviceForm::Desktop);
    CHECK(ResolveDeviceForm(PlatformOs::Android, desktopCaps, false, false) == DeviceForm::Tablet);
    CHECK(ResolveDeviceForm(PlatformOs::Linux, touchKeyboard, false, false) == DeviceForm::Desktop);
    CHECK(ResolveDeviceForm(PlatformOs::Linux, touchOnlyCaps, false, false) == DeviceForm::Tablet);
    CHECK(ResolveDeviceForm(PlatformOs::MacOs, desktopCaps, false, false) == DeviceForm::Desktop);

    // --- orientation ---
    CHECK(OrientationForSize(QSizeF(1280.0, 800.0)) == DeviceOrientation::Landscape);
    CHECK(OrientationForSize(QSizeF(800.0, 1280.0)) == DeviceOrientation::Portrait);
    CHECK(OrientationForSize(QSizeF(800.0, 800.0)) == DeviceOrientation::Landscape);
    CHECK(OrientationForSize(QSizeF(0.0, 0.0)) == DeviceOrientation::Landscape);

    // --- soft-keyboard insets (logical px) ---
    const QSizeF screen(800.0, 800.0);
    PlatformInsets kb = KeyboardInsetsFor(screen, QRectF(0.0, 500.0, 800.0, 300.0), true);
    CHECK(kb.known);
    CHECK(std::fabs(kb.bottom - 300.0) < 0.01);
    CHECK(kb.left == 0.0 && kb.top == 0.0 && kb.right == 0.0);
    kb = KeyboardInsetsFor(screen, QRectF(0.0, 600.0, 800.0, 400.0), true);
    CHECK(kb.known);
    CHECK(std::fabs(kb.bottom - 200.0) < 0.01); // clipped to the window
    kb = KeyboardInsetsFor(screen, QRectF(0.0, 100.0, 400.0, 300.0), true);
    CHECK(std::fabs(kb.bottom - 300.0) < 0.01); // floating keyboard: overlap height
    kb = KeyboardInsetsFor(screen, QRectF(0.0, -300.0, 800.0, 200.0), true);
    CHECK(kb.known && kb.isZero()); // entirely outside the window
    kb = KeyboardInsetsFor(screen, QRectF(), true);
    CHECK(kb.known && kb.isZero());
    kb = KeyboardInsetsFor(screen, QRectF(0.0, 500.0, 800.0, 300.0), false);
    CHECK(!kb.known && kb.isZero());

    // --- recent pointer classification ---
    QEvent touchBegin(QEvent::TouchBegin);
    CHECK(ClassifyPointerEvent(&touchBegin) == PointerClass::Touch);
    QEvent tabletPress(QEvent::TabletPress);
    CHECK(ClassifyPointerEvent(&tabletPress) == PointerClass::Pen);
    QEvent keyPress(QEvent::KeyPress);
    CHECK(ClassifyPointerEvent(&keyPress) == PointerClass::Unknown);

    QMouseEvent padPress(QEvent::MouseButtonPress, QPointF(10.0, 10.0), QPointF(10.0, 10.0),
                         Qt::LeftButton, Qt::LeftButton, Qt::NoModifier, &touchpad);
    CHECK(ClassifyPointerEvent(&padPress) == PointerClass::Trackpad);
    QMouseEvent penPress(QEvent::MouseButtonPress, QPointF(10.0, 10.0), QPointF(10.0, 10.0),
                         Qt::LeftButton, Qt::LeftButton, Qt::NoModifier, &pen);
    CHECK(ClassifyPointerEvent(&penPress) == PointerClass::Pen);
    QMouseEvent mousePress(QEvent::MouseButtonPress, QPointF(10.0, 10.0), QPointF(10.0, 10.0),
                           Qt::LeftButton, Qt::LeftButton, Qt::NoModifier, &mouse);
    CHECK(ClassifyPointerEvent(&mousePress) == PointerClass::Mouse);
    QWheelEvent padWheel(QPointF(5.0, 5.0), QPointF(5.0, 5.0), QPoint(), QPoint(0, -120),
                         Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false,
                         Qt::MouseEventNotSynthesized, &touchpad);
    CHECK(ClassifyPointerEvent(&padWheel) == PointerClass::Trackpad);

    PlatformInputSnapshot recent;
    CHECK(recent.recentPointer == PointerClass::Mouse);
    CHECK(UpdateRecentPointer(recent, &mousePress));
    CHECK(recent.recentPointer == PointerClass::Mouse);
    CHECK(UpdateRecentPointer(recent, &touchBegin));
    CHECK(recent.recentPointer == PointerClass::Touch);
    CHECK(UpdateRecentPointer(recent, &penPress));
    CHECK(recent.recentPointer == PointerClass::Pen);
    CHECK(UpdateRecentPointer(recent, &padPress));
    CHECK(recent.recentPointer == PointerClass::Trackpad);
    CHECK(!UpdateRecentPointer(recent, &keyPress));
    CHECK(recent.recentPointer == PointerClass::Trackpad);

    // --- live snapshot invariants (without a window and with a window) ---
    const PlatformInputSnapshot screenOnly = QueryPlatformInput(nullptr);
    std::cout << "native snapshot: os=" << int(screenOnly.os) << " form=" << int(screenOnly.form)
              << " touch=" << screenOnly.touch << " pen=" << screenOnly.pen
              << " trackpad=" << screenOnly.trackpad << " keyboard=" << screenOnly.keyboard
              << " maxTouchPoints=" << screenOnly.maxTouchPoints
              << " tabletModeKnown=" << screenOnly.tabletModeKnown
              << " safeAreaKnown=" << screenOnly.safeArea.known
              << " keyboardInsetKnown=" << screenOnly.keyboardInset.known << '\n';
    CHECK(screenOnly.os == CurrentPlatform());
    CHECK(screenOnly.devicePixelRatio > 0.0);
    CHECK(screenOnly.safeArea.known && screenOnly.safeArea.isZero());
    CHECK(screenOnly.logicalSize.width() >= 0.0 && screenOnly.logicalSize.height() >= 0.0);
    CHECK(screenOnly.form == DeviceForm::Desktop || screenOnly.form == DeviceForm::Tablet ||
          screenOnly.form == DeviceForm::Convertible2in1);
    if (screenOnly.form == DeviceForm::Convertible2in1)
        CHECK(screenOnly.touch || screenOnly.pen);
#if defined(Q_OS_WIN)
    if (!screenOnly.touch && !screenOnly.pen)
        CHECK(screenOnly.form == DeviceForm::Desktop);
#endif
    CHECK(screenOnly.maxTouchPoints >= 0);
    if (screenOnly.keyboardInset.known) {
        CHECK(screenOnly.keyboardInset.left >= 0.0 && screenOnly.keyboardInset.top >= 0.0 &&
              screenOnly.keyboardInset.right >= 0.0 && screenOnly.keyboardInset.bottom >= 0.0);
    }

    QWindow portrait;
    portrait.resize(800, 1280);
    const PlatformInputSnapshot withWindow = QueryPlatformInput(&portrait);
    CHECK(withWindow.os == CurrentPlatform());
    CHECK(std::fabs(withWindow.logicalSize.width() - 800.0) < 0.01);
    CHECK(std::fabs(withWindow.logicalSize.height() - 1280.0) < 0.01);
    CHECK(withWindow.orientation == DeviceOrientation::Portrait);
    CHECK(withWindow.devicePixelRatio > 0.0);
    CHECK(withWindow.safeArea.known && withWindow.safeArea.isZero());
    if (withWindow.os == PlatformOs::Android)
        CHECK(withWindow.form == DeviceForm::Tablet);

    // --- W290/W-15 M1-min: deterministic test override and refresh monitor ---
    {
        PlatformInputSnapshot fake;
        fake.os = PlatformOs::Android;
        fake.form = DeviceForm::Tablet;
        fake.touch = true;
        fake.keyboard = false;
        fake.maxTouchPoints = 16;
        fake.tabletModeKnown = true;
        fake.orientation = DeviceOrientation::Portrait;
        fake.logicalSize = QSizeF(800.0, 1280.0);
        fake.devicePixelRatio = 2.0;
        fake.safeArea = {0.0, 24.0, 0.0, 16.0, true};
        fake.keyboardInset = {0.0, 0.0, 0.0, 320.0, true};
        fake.recentPointer = PointerClass::Touch;
        CHECK(!HasPlatformInputOverrideForTest());
        SetPlatformInputOverrideForTest(fake);
        CHECK(HasPlatformInputOverrideForTest());
        const PlatformInputSnapshot injected = QueryPlatformInput(nullptr);
        CHECK(injected.os == PlatformOs::Android && injected.form == DeviceForm::Tablet);
        CHECK(injected.orientation == DeviceOrientation::Portrait);
        CHECK(injected.logicalSize == QSizeF(800.0, 1280.0));
        CHECK(injected.devicePixelRatio == 2.0);
        CHECK(injected.safeArea.known && injected.safeArea.top == 24.0 &&
              injected.safeArea.bottom == 16.0);
        CHECK(injected.keyboardInset.known && injected.keyboardInset.bottom == 320.0);
        CHECK(injected.recentPointer == PointerClass::Touch);
        // A window never overrides the injected snapshot in tests.
        const PlatformInputSnapshot injectedWithWindow = QueryPlatformInput(&portrait);
        CHECK(injectedWithWindow.logicalSize == QSizeF(800.0, 1280.0));
        CHECK(injectedWithWindow.orientation == DeviceOrientation::Portrait);

        PlatformInputMonitor monitor;
        int changes = 0;
        PlatformInputSnapshot last;
        monitor.changed = [&](const PlatformInputSnapshot& snapshot) {
            ++changes;
            last = snapshot;
        };
        monitor.SetWindow(&portrait);
        const PlatformInputSnapshot first = monitor.Refresh();
        CHECK(changes == 1 && first.orientation == DeviceOrientation::Portrait);
        CHECK(monitor.Current().keyboardInset.bottom == 320.0);
        monitor.Refresh();
        CHECK(changes == 1); // identical snapshot: no duplicate notification
        fake.orientation = DeviceOrientation::Landscape;
        fake.logicalSize = QSizeF(1280.0, 800.0);
        fake.keyboardInset = {0.0, 0.0, 0.0, 0.0, true};
        SetPlatformInputOverrideForTest(fake);
        const PlatformInputSnapshot rotated = monitor.Refresh();
        CHECK(changes == 2 && rotated.orientation == DeviceOrientation::Landscape);
        CHECK(last.keyboardInset.known && last.keyboardInset.isZero());

        // Pointer events update recentPointer and notify hit-tier consumers.
        QEvent pointerTouch(QEvent::TouchBegin);
        fake.recentPointer = PointerClass::Mouse;
        SetPlatformInputOverrideForTest(fake);
        monitor.Refresh();
        const int beforePointer = changes;
        CHECK(monitor.NotePointerEvent(&pointerTouch));
        CHECK(changes == beforePointer + 1);
        CHECK(monitor.Current().recentPointer == PointerClass::Touch);
        CHECK(monitor.NotePointerEvent(&keyPress) == false);
        CHECK(changes == beforePointer + 1);

        ClearPlatformInputOverrideForTest();
        CHECK(!HasPlatformInputOverrideForTest());
        const PlatformInputSnapshot native = monitor.Refresh();
        CHECK(native.os == CurrentPlatform());
        CHECK(native.logicalSize == QSizeF(800.0, 1280.0));
    }

    // A real window resize re-queries the native snapshot through the monitor.
    {
        QWindow window;
        window.resize(800, 1280);
        PlatformInputMonitor monitor;
        int changes = 0;
        PlatformInputSnapshot last;
        monitor.changed = [&](const PlatformInputSnapshot& snapshot) {
            ++changes;
            last = snapshot;
        };
        monitor.SetWindow(&window);
        monitor.Refresh();
        CHECK(changes == 1);
        CHECK(monitor.Current().orientation == DeviceOrientation::Portrait);
        window.resize(1280, 800);
        QCoreApplication::processEvents();
        CHECK(changes >= 2);
        CHECK(last.orientation == DeviceOrientation::Landscape);
        CHECK(std::fabs(last.logicalSize.width() - 1280.0) < 0.01);
        monitor.SetWindow(nullptr);
        CHECK(monitor.Window() == nullptr);
    }

    std::cout << "Platform input: devices, form, orientation, insets, pointer class and snapshot "
                 "invariants passed\n";
    return 0;
}
