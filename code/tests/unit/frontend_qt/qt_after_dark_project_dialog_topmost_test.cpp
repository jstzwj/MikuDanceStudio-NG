// W-530 / W-531 (0.0.10 P0 "打开工程面板置顶"), independent offscreen checks
// that complement AP-09/AP-10 in qt_after_dark_project_file_dialog_test.cpp:
//  - the dialog itself carries Dialog|FramelessWindowHint|WindowStaysOnTopHint
//    (W537: Qt::Dialog, not Qt::Window, so keyboard focus/IME stay on the panel),
//    is application-modal and parented to the editor window;
//  - normally visible competing top-levels (Velvet-style Qt::Tool chrome/toast,
//    host-parented Tool, a topmost separate viewport) are hidden while the
//    panel is visible, also when re-shown during the panel; a window that first
//    appears while the panel is open is hidden and NOT resurrected on close;
//  - transient ToolTip/Popup windows are never touched; the main window stays
//    visible as the backdrop; a hidden-before Tool stays hidden;
//  - closing (Cancel) and destroying the dialog while visible restore only the
//    originally visible competitors with unchanged geometry/flags, and the
//    dialog keeps its flags afterwards;
//  - a nested exec() with WindowMaximized set before exec (the Android
//    ChooseFile path) keeps the flags and makes the panel the active modal
//    widget. Offscreen cannot observe real Android z-order; that stays a
//    real-device check (dumpsys window / screenshots).
#include "after_dark_project_file_dialog.hpp"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QWidget>

#include <iostream>
#include <memory>

using namespace mikudancestudio::qt;

namespace {
int failures = 0;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

void WriteFile(const QString& path) {
    QFile file(path);
    if (file.open(QIODevice::WriteOnly))
        file.write("demo");
}

bool WaitLoaded(AfterDarkProjectFileDialog& dialog, int ms = 3000) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QApplication::processEvents();
        const QString state = dialog.StateName();
        if (state == QStringLiteral("list") || state == QStringLiteral("empty") ||
            state == QStringLiteral("error"))
            return true;
        QTest::qWait(20);
    }
    return false;
}

void Settle(int ms = 60) {
    QTest::qWait(ms);
    QApplication::processEvents();
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    QTemporaryDir workspace;
    CHECK(workspace.isValid());
    const QString root = workspace.path();
    WriteFile(QDir(root).filePath(QStringLiteral("Alpha.pmm")));
    WriteFile(QDir(root).filePath(QStringLiteral("Beta.pmm")));

    QWidget host;
    host.resize(1200, 800);
    host.show();
    QApplication::processEvents();

    // --- S1: flags, suppression, re-show, late window, transients, Cancel. ---
    {
        QWidget parentedTool(&host,
                             Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        parentedTool.setObjectName(QStringLiteral("fake.chromeParented"));
        parentedTool.setGeometry(40, 40, 320, 180);
        parentedTool.show();
        QWidget toast(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        toast.setObjectName(QStringLiteral("fake.toast"));
        toast.setGeometry(200, 520, 300, 60);
        toast.show();
        QWidget topViewport(nullptr);
        topViewport.setWindowFlags(Qt::Window | Qt::WindowStaysOnTopHint);
        topViewport.setObjectName(QStringLiteral("mmd.separateViewport"));
        topViewport.setGeometry(60, 60, 480, 300);
        topViewport.show();
        QWidget hiddenTool(nullptr, Qt::Tool | Qt::FramelessWindowHint);
        hiddenTool.setObjectName(QStringLiteral("fake.hiddenBefore"));
        hiddenTool.setGeometry(10, 10, 120, 120);
        QWidget tooltip(nullptr, Qt::ToolTip);
        tooltip.setObjectName(QStringLiteral("fake.transientTooltip"));
        tooltip.setGeometry(500, 40, 80, 30);
        tooltip.show();
        Settle();
        CHECK(parentedTool.isVisible() && toast.isVisible() && topViewport.isVisible() &&
              tooltip.isVisible());
        CHECK(!hiddenTool.isVisible());
        const QRect toolGeom = parentedTool.geometry();
        const QRect toastGeom = toast.geometry();
        const QRect viewportGeom = topViewport.geometry();
        const Qt::WindowFlags viewportFlags = topViewport.windowFlags();
        const Qt::WindowFlags toastFlags = toast.windowFlags();

        AfterDarkProjectFileDialog dialog(&host, root);
        dialog.resize(1280, 800);
        dialog.setWindowState(Qt::WindowMaximized);
        CHECK(dialog.isWindow());
        CHECK(dialog.parentWidget() == &host);
        CHECK((dialog.windowFlags() & Qt::WindowType_Mask) == Qt::Dialog);
        CHECK(dialog.windowFlags().testFlag(Qt::FramelessWindowHint));
        CHECK(dialog.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        CHECK(dialog.isModal());
        CHECK(dialog.windowModality() == Qt::ApplicationModal);
        // Maximizing must not clear the topmost/frameless flags.
        CHECK(dialog.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        CHECK(dialog.windowFlags().testFlag(Qt::FramelessWindowHint));
        dialog.show();
        CHECK(WaitLoaded(dialog));
        Settle();
        CHECK(dialog.isVisible());
        CHECK(dialog.StateName() == QStringLiteral("list"));
        CHECK(!parentedTool.isVisible());
        CHECK(!toast.isVisible());
        CHECK(!topViewport.isVisible());
        CHECK(!hiddenTool.isVisible());
        CHECK(host.isVisible());    // editor window remains the backdrop
        CHECK(tooltip.isVisible()); // transient ToolTip is never hidden by the panel

        // VelvetShell may re-show/raise its Tool overlays while the panel is
        // open (activation change): they must be suppressed again.
        parentedTool.show();
        parentedTool.raise();
        toast.show();
        topViewport.show();
        topViewport.raise();
        Settle();
        CHECK(!parentedTool.isVisible());
        CHECK(!toast.isVisible());
        CHECK(!topViewport.isVisible());
        CHECK(dialog.isVisible());
        CHECK(tooltip.isVisible());
        CHECK(host.isVisible());

        // A competing window that first appears while the panel is open is
        // hidden and must not be resurrected after the panel closes.
        QWidget late(nullptr, Qt::Tool | Qt::FramelessWindowHint);
        late.setObjectName(QStringLiteral("fake.late"));
        late.setGeometry(300, 300, 200, 100);
        late.show();
        Settle();
        CHECK(!late.isVisible());
        CHECK(dialog.isVisible());

        QTest::mouseClick(dialog.CancelButton(), Qt::LeftButton);
        Settle();
        CHECK(!dialog.isVisible());
        CHECK(dialog.result() == int(QDialog::Rejected));
        CHECK(parentedTool.isVisible());
        CHECK(toast.isVisible());
        CHECK(topViewport.isVisible());
        CHECK(!hiddenTool.isVisible());
        CHECK(!late.isVisible());
        CHECK(parentedTool.geometry() == toolGeom);
        CHECK(toast.geometry() == toastGeom);
        CHECK(toast.windowFlags() == toastFlags);
        CHECK(topViewport.geometry() == viewportGeom);
        CHECK(topViewport.windowFlags() == viewportFlags);
        CHECK(dialog.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        CHECK(dialog.windowFlags().testFlag(Qt::FramelessWindowHint));
        CHECK(tooltip.isVisible());
        CHECK(host.isVisible());
        // W-569/W-590: restored Qt::Tool overlays receive one deferred raise()
        // each so the native surface returns above the editor after show().
        // Only the two originally visible Tools count (the parented Tool and
        // the toast); the hidden-before Tool, the Tool appearing during the
        // panel, the ToolTip and the Window-type separate viewport do not.
        CHECK(dialog.RestoredToolRaiseCountForTest() == 2);
        Settle();
        CHECK(dialog.RestoredToolRaiseCountForTest() == 2);

        late.hide();
        tooltip.hide();
        topViewport.hide();
        toast.hide();
        parentedTool.hide();
        Settle();
    }

    // --- S2: destroying the visible dialog restores originally visible
    // competitors and never resurrects windows hidden before or appearing
    // during the panel. ---
    {
        QWidget overlay(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        overlay.setObjectName(QStringLiteral("fake.deleteOverlay"));
        overlay.setGeometry(120, 120, 260, 160);
        overlay.show();
        QWidget neverShown(nullptr, Qt::Tool | Qt::FramelessWindowHint);
        neverShown.setObjectName(QStringLiteral("fake.neverShown"));
        Settle();
        CHECK(overlay.isVisible() && !neverShown.isVisible());
        const QRect overlayGeom = overlay.geometry();
        auto* dialog = new AfterDarkProjectFileDialog(&host, root);
        dialog->resize(1280, 800);
        dialog->show();
        CHECK(WaitLoaded(*dialog));
        Settle();
        CHECK(!overlay.isVisible());
        QWidget late(nullptr, Qt::Tool | Qt::FramelessWindowHint);
        late.setObjectName(QStringLiteral("fake.lateOnDelete"));
        late.setGeometry(400, 400, 200, 100);
        late.show();
        Settle();
        CHECK(!late.isVisible());
        delete dialog;
        Settle();
        CHECK(overlay.isVisible());
        CHECK(overlay.geometry() == overlayGeom);
        CHECK(overlay.windowFlags().testFlag(Qt::Tool));
        CHECK(!neverShown.isVisible());
        CHECK(!late.isVisible());
        late.hide();
        neverShown.hide();
        overlay.hide();
        Settle();
    }

    // --- S3: nested exec() with WindowMaximized before exec (the Android
    // Velvet ChooseFile sequence): flags survive, the panel is the active modal
    // widget, overlays are hidden inside the nested loop and restored after. ---
    {
        QWidget overlay(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        overlay.setObjectName(QStringLiteral("fake.execOverlay"));
        overlay.setGeometry(100, 100, 300, 200);
        overlay.show();
        Settle();
        CHECK(overlay.isVisible());
        auto dialog = std::make_unique<AfterDarkProjectFileDialog>(&host, root);
        dialog->resize(1280, 800);
        dialog->setWindowState(Qt::WindowMaximized);
        bool inLoop = false;
        QTimer::singleShot(0, dialog.get(), [&] {
            CHECK(WaitLoaded(*dialog));
            CHECK(dialog->isVisible());
            CHECK(dialog->StateName() == QStringLiteral("list"));
            CHECK(dialog->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
            CHECK(dialog->windowFlags().testFlag(Qt::FramelessWindowHint));
            CHECK((dialog->windowFlags() & Qt::WindowType_Mask) == Qt::Dialog);
            CHECK(dialog->isModal());
            CHECK(dialog->windowModality() == Qt::ApplicationModal);
            CHECK(QApplication::activeModalWidget() == dialog.get());
            CHECK(!overlay.isVisible());
            CHECK(host.isVisible());
            // Re-showing the competing window during exec is suppressed too.
            overlay.show();
            Settle();
            CHECK(!overlay.isVisible());
            CHECK(dialog->isVisible());
            CHECK(QApplication::activeModalWidget() == dialog.get());
            inLoop = true;
            QTest::mouseClick(dialog->CancelButton(), Qt::LeftButton);
        });
        CHECK(dialog->exec() == int(QDialog::Rejected));
        CHECK(inLoop);
        Settle();
        CHECK(!dialog->isVisible());
        CHECK(dialog->SelectedPath().isEmpty());
        CHECK(!dialog->ImportRequested());
        CHECK(overlay.isVisible());
        // One originally visible Tool was restored through the nested exec;
        // its deferred re-raise ran exactly once.
        CHECK(dialog->RestoredToolRaiseCountForTest() == 1);
        CHECK(dialog->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        CHECK(dialog->windowFlags().testFlag(Qt::FramelessWindowHint));
        overlay.hide();
        Settle();
    }

    if (failures) {
        std::cerr << "qt_after_dark_project_dialog_topmost FAIL (" << failures << ")\n";
        return 1;
    }
    std::cout << "qt_after_dark_project_dialog_topmost PASS\n";
    return 0;
}
