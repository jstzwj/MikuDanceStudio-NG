// W-489 / P0-14 (0.0.10 A): offscreen regression for the After-Dark themed
// Android Velvet "打开工程" dialog. Runs on Windows offscreen and asserts:
// dark Fusion palette/QSS, hidden default QFileDialog chrome, real workspace
// path/count, only .pmm rows (recursive), search filtering/clear/no-results,
// default-no-selection, Open disabled/enabled, touch sizes (>=44/48, primary
// >=160), selection returns the path, cancel/Back/Esc return empty, empty
// state copy "工作区还没有工程" with the import entry, read-error human reason
// with Retry/Import/Cancel, >500 notice, import request flag and Back consume
// only while visible.
#include "after_dark_project_file_dialog.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QStyle>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QWidget>
#include <functional>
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

bool WaitUntil(const std::function<bool()>& predicate, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QTest::qWait(5);
    }
    return predicate();
}

bool WaitLoaded(AfterDarkProjectFileDialog& dialog) {
    return WaitUntil([&dialog] {
        const QString state = dialog.StateName();
        return state != QStringLiteral("loading") && state != QStringLiteral("idle");
    });
}

void WriteFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        std::cerr << "cannot create " << path.toStdString() << "\n";
    file.write("pmm");
}

void SendKeyTo(QWidget& target, Qt::Key key) {
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
    QCoreApplication::sendEvent(&target, &press);
    QApplication::processEvents();
}

class KeyCounter final : public QObject {
public:
    int count = 0;
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::KeyPress &&
            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Back)
            ++count;
        return false;
    }
};

class EscCounter final : public QObject {
public:
    int count = 0;
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::KeyPress &&
            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape)
            ++count;
        return false;
    }
};

// A CommandPalette / AfterDarkModal-style topmost modal BACK handler: closes
// its own modal dialog and consumes BACK while that dialog is the active one.
class BackClosingDialogFilter final : public QObject {
public:
    std::function<void()> onBack;
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::KeyPress &&
            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Back) {
            if (onBack)
                onBack();
            return true;
        }
        return false;
    }
};

QStringList ListNames(const QListWidget& list) {
    QStringList names;
    for (int row = 0; row < list.count(); ++row)
        names << list.item(row)->text();
    names.sort();
    return names;
}

bool Inside(const QWidget& child, const QWidget& ancestor) {
    const QRect rect(child.mapTo(&ancestor, QPoint(0, 0)), child.size());
    return ancestor.rect().contains(rect) && child.width() > 0 && child.height() > 0;
}

// Optional evidence capture: set MDS_PROJECT_DIALOG_CAPTURE to a directory to
// save each After-Dark state as a PNG (used for the W-489 evidence bundle).
void Capture(QWidget& widget, const QString& name) {
    const QString dir = qEnvironmentVariable("MDS_PROJECT_DIALOG_CAPTURE");
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);
    widget.grab().save(QDir(dir).filePath(name + QStringLiteral(".png")));
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    QTemporaryDir workspace;
    CHECK(workspace.isValid());
    const QString root = workspace.path();
    QDir dir(root);
    CHECK(dir.mkpath(QStringLiteral("workspace-old")));
    CHECK(dir.mkpath(QStringLiteral("workspace-empty")));
    CHECK(dir.mkpath(QStringLiteral(".hidden")));
    WriteFile(dir.filePath(QStringLiteral("Alpha.pmm")));
    WriteFile(dir.filePath(QStringLiteral("beta_demo.pmm")));
    WriteFile(dir.filePath(QStringLiteral("Gamma.PMM")));
    WriteFile(dir.filePath(QStringLiteral("workspace-old/Nested.pmm")));
    WriteFile(dir.filePath(QStringLiteral(".hidden/Hidden.pmm")));
    WriteFile(dir.filePath(QStringLiteral("model.pmx")));
    WriteFile(dir.filePath(QStringLiteral("picture.png")));
    WriteFile(dir.filePath(QStringLiteral("notes.txt")));
    const QStringList expected = {QStringLiteral("Alpha.pmm"), QStringLiteral("Gamma.PMM"),
                                  QStringLiteral("Nested.pmm"), QStringLiteral("beta_demo.pmm")};

    // W-430-style host: receives Back only when the dialog does not consume it.
    QWidget host;
    host.resize(1000, 700);
    auto* hostInput = new QLineEdit(&host);
    hostInput->setGeometry(10, 10, 200, 32);
    host.show();
    QApplication::processEvents();
    KeyCounter backCounter;
    EscCounter escCounter;
    hostInput->installEventFilter(&backCounter);
    hostInput->installEventFilter(&escCounter);
    SendKeyTo(*hostInput, Qt::Key_Back);
    CHECK(backCounter.count == 1);
    SendKeyTo(*hostInput, Qt::Key_Escape);
    CHECK(escCounter.count == 1);

    // --- AP-01: list state, theme, real data, only .pmm, hidden default chrome. ---
    {
        AfterDarkProjectFileDialog dialog(&host, root);
        dialog.resize(1280, 800);
        dialog.show();
        CHECK(WaitLoaded(dialog));
        QApplication::processEvents();
        CHECK(dialog.StateName() == QStringLiteral("list"));
        CHECK(dialog.objectName() == QStringLiteral("editor.fileDialog"));
        CHECK(dialog.isVisible());
        // W-530: topmost, frameless, application-modal top-level window,
        // parented to the editor window; maximizing must not clear the flags.
        CHECK(dialog.isWindow());
        CHECK(dialog.parentWidget() == &host);
        CHECK(dialog.windowType() == Qt::Dialog);
        CHECK(dialog.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        CHECK(dialog.windowFlags().testFlag(Qt::FramelessWindowHint));
        CHECK(dialog.isModal());
        CHECK(dialog.windowModality() == Qt::ApplicationModal);
        dialog.setWindowState(Qt::WindowMaximized);
        CHECK(dialog.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
        CHECK(dialog.windowFlags().testFlag(Qt::FramelessWindowHint));
        dialog.setWindowState(Qt::WindowNoState);
        dialog.resize(1280, 800);
        QApplication::processEvents();
        CHECK(dialog.property("afterDarkTheme").toBool());
        CHECK(dialog.testOption(QFileDialog::DontUseNativeDialog));
        CHECK(dialog.acceptMode() == QFileDialog::AcceptOpen);
        CHECK(dialog.fileMode() == QFileDialog::ExistingFile);
        CHECK(dialog.windowTitle() == QStringLiteral("打开工程"));
        // Dark palette tokens.
        const QPalette pal = dialog.palette();
        CHECK(pal.color(QPalette::Window) == QColor(0x16, 0x0D, 0x14));
        CHECK(pal.color(QPalette::Base) == QColor(0x16, 0x0D, 0x14));
        CHECK(pal.color(QPalette::Text) == QColor(0xF8, 0xEE, 0xF2));
        CHECK(pal.color(QPalette::Highlight) == QColor(0xFF, 0x5F, 0x8B));
        // setStyle(Fusion) is wrapped by QStyleSheetStyle once the QSS is
        // installed; the QSS/palette assertions below cover the rendered theme.
        CHECK(dialog.style() != nullptr);
        const QString qss = dialog.styleSheet();
        CHECK(qss.contains(QStringLiteral("#160D14")));
        CHECK(qss.contains(QStringLiteral("#FF5F8B")));
        CHECK(qss.contains(QStringLiteral("#FFD9A0")));
        CHECK(qss.contains(QStringLiteral("QScrollBar:vertical")));
        CHECK(qss.contains(QStringLiteral("QPushButton[primary=\"true\"]")));
        Capture(dialog, QStringLiteral("01-list"));
        // Default QFileDialog chrome must not be visible (no light Qt widgets).
        for (const char* name :
             {"lookInCombo", "fileTypeCombo", "fileNameEdit", "buttonBox", "sidebar", "backButton",
              "forwardButton", "toParentButton", "newFolderButton", "listView", "treeView"}) {
            if (auto* widget = dialog.findChild<QWidget*>(QString::fromLatin1(name)))
                CHECK(!widget->isVisible());
        }
        auto* eyebrow = dialog.findChild<QLabel*>(QStringLiteral("projectDialogEyebrow"));
        auto* title = dialog.findChild<QLabel*>(QStringLiteral("projectDialogTitle"));
        auto* path = dialog.findChild<QLabel*>(QStringLiteral("projectDialogPath"));
        auto* count = dialog.findChild<QLabel*>(QStringLiteral("projectDialogCount"));
        auto* search = dialog.SearchEdit();
        auto* list = dialog.ProjectList();
        auto* clear = dialog.findChild<QToolButton*>(QStringLiteral("projectDialogClearSearch"));
        CHECK(eyebrow && eyebrow->text() == QStringLiteral("VELVET · 工作区"));
        CHECK(title && title->text() == QStringLiteral("打开工程"));
        CHECK(path && path->isVisible() && path->toolTip() == root &&
              path->accessibleName().contains(root));
        CHECK(count && count->isVisible() && count->text() == QStringLiteral("共 4 个 .pmm"));
        CHECK(dialog.WorkspacePath() == root);
        CHECK(dialog.ProjectTotal() == 4 && dialog.ProjectVisible() == 4);
        CHECK(search && search->isVisible() &&
              search->placeholderText().contains(QStringLiteral(".pmm")));
        CHECK(search->accessibleName() == QStringLiteral("搜索 .pmm 工程"));
        CHECK(list && list->isVisible() &&
              list->accessibleName() == QStringLiteral("工作区中的 .pmm 工程"));
        CHECK(ListNames(*list) == expected);
        // Every row is a real .pmm under the workspace (hidden dir excluded).
        for (int row = 0; row < list->count(); ++row) {
            auto* item = list->item(row);
            const QString itemPath = item->data(Qt::UserRole).toString();
            CHECK(itemPath.startsWith(root));
            CHECK(itemPath.endsWith(QStringLiteral(".pmm"), Qt::CaseInsensitive));
            CHECK(QFileInfo::exists(itemPath));
            CHECK(item->data(Qt::AccessibleTextRole).toString().contains(item->text()));
            CHECK(item->sizeHint().height() >= 60);
        }
        CHECK(!ListNames(*list).contains(QStringLiteral("Hidden.pmm")));
        // Default focus/selection state.
        CHECK(!dialog.OpenButton()->isEnabled());
        CHECK(list->selectedItems().isEmpty());
        auto* hint = dialog.findChild<QLabel*>(QStringLiteral("projectDialogHint"));
        CHECK(hint && hint->text().contains(QStringLiteral("选择一个工程后点击")));
        // Touch targets and primary width.
        CHECK(dialog.CloseButton()->width() >= 48 && dialog.CloseButton()->height() >= 48);
        CHECK(dialog.CloseButton()->accessibleName() == QStringLiteral("关闭打开工程"));
        CHECK(dialog.ImportButton()->height() >= 48 &&
              dialog.ImportButton()->minimumWidth() >= 162 &&
              dialog.ImportButton()->accessibleName() == QStringLiteral("导入工作区文件夹"));
        // W-537: 160dp physical rounding measured 159.7dp on the tablet, so the
        // logical minimum carries margin (>=162dp) and touch height is 50dp.
        CHECK(dialog.OpenButton()->height() >= 50 && dialog.OpenButton()->minimumWidth() >= 162 &&
              dialog.OpenButton()->width() >= 162);
        CHECK(dialog.OpenButton()->accessibleName() == QStringLiteral("打开"));
        CHECK(dialog.CancelButton()->height() >= 50 &&
              dialog.CancelButton()->minimumWidth() >= 120);
        CHECK(dialog.CancelButton()->accessibleName() == QStringLiteral("取消"));
        CHECK(search->height() >= 50);
        const QList<QToolButton*> tools = dialog.findChildren<QToolButton*>();
        bool sawClearTool = false;
        for (auto* tool : tools) {
            if (tool == clear) {
                sawClearTool = true;
                CHECK(tool->width() >= 48 && tool->height() >= 48);
                CHECK(tool->accessibleName() == QStringLiteral("清除搜索"));
            }
        }
        CHECK(sawClearTool);
        for (QWidget* w : {static_cast<QWidget*>(dialog.CloseButton()),
                           static_cast<QWidget*>(dialog.ImportButton()),
                           static_cast<QWidget*>(dialog.OpenButton()),
                           static_cast<QWidget*>(dialog.CancelButton()),
                           static_cast<QWidget*>(search), static_cast<QWidget*>(list)})
            CHECK(Inside(*w, dialog));

        // Select a row -> Open enabled, hint switches; Open returns the path.
        const QString chosenPath = list->item(0)->data(Qt::UserRole).toString();
        list->setCurrentRow(0);
        QApplication::processEvents();
        CHECK(list->selectedItems().size() == 1);
        CHECK(dialog.OpenButton()->isEnabled());
        CHECK(hint->text().contains(QStringLiteral("已选择")));
        Capture(dialog, QStringLiteral("02-list-selected"));
        QTest::mouseClick(dialog.OpenButton(), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!dialog.isVisible());
        CHECK(dialog.result() == int(QDialog::Accepted));
        CHECK(dialog.SelectedPath() == chosenPath);
        CHECK(!dialog.ImportRequested());
    }

    // --- AP-02: search is a real case-insensitive filter + clear + no-results. ---
    {
        AfterDarkProjectFileDialog dialog(&host, root);
        dialog.resize(1280, 800);
        dialog.show();
        CHECK(WaitLoaded(dialog));
        auto* search = dialog.SearchEdit();
        auto* list = dialog.ProjectList();
        auto* clear = dialog.findChild<QToolButton*>(QStringLiteral("projectDialogClearSearch"));
        CHECK(search && list && clear);
        CHECK(!clear->isVisible());
        search->setText(QStringLiteral("beta"));
        QApplication::processEvents();
        CHECK(dialog.StateName() == QStringLiteral("list"));
        CHECK(dialog.ProjectTotal() == 4 && dialog.ProjectVisible() == 1);
        CHECK(ListNames(*list) == QStringList{QStringLiteral("beta_demo.pmm")});
        CHECK(!dialog.OpenButton()->isEnabled());
        CHECK(clear->isVisible());
        search->setText(QStringLiteral("ALPHA"));
        QApplication::processEvents();
        CHECK(dialog.ProjectVisible() == 1);
        CHECK(ListNames(*list) == QStringList{QStringLiteral("Alpha.pmm")});
        search->setText(QStringLiteral("nested"));
        QApplication::processEvents();
        CHECK(dialog.ProjectVisible() == 1);
        CHECK(ListNames(*list) == QStringList{QStringLiteral("Nested.pmm")});
        search->setText(QStringLiteral("zzz-no-such"));
        QApplication::processEvents();
        CHECK(dialog.StateName() == QStringLiteral("noresults"));
        CHECK(!list->isVisible());
        CHECK(search->isVisible() && search->text() == QStringLiteral("zzz-no-such"));
        auto* noResultsTitle =
            dialog.findChild<QLabel*>(QStringLiteral("projectDialogNoResultsPageTitle"));
        auto* noResultsBody =
            dialog.findChild<QLabel*>(QStringLiteral("projectDialogNoResultsPageBody"));
        CHECK(noResultsTitle && noResultsTitle->isVisible() &&
              noResultsTitle->text() == QStringLiteral("没有匹配的 .pmm 工程"));
        CHECK(noResultsBody && noResultsBody->text().contains(QStringLiteral("zzz-no-such")));
        Capture(dialog, QStringLiteral("03-noresults"));
        auto* clearPrimary =
            dialog.findChild<QPushButton*>(QStringLiteral("projectDialogNoResultsClear"));
        CHECK(clearPrimary && clearPrimary->isVisible());
        QTest::mouseClick(clearPrimary, Qt::LeftButton);
        QApplication::processEvents();
        CHECK(search->text().isEmpty());
        CHECK(dialog.StateName() == QStringLiteral("list"));
        CHECK(dialog.ProjectVisible() == 4 && ListNames(*list) == expected);
        CHECK(!clear->isVisible());
        // Clear via the 44x44 ToolButton as well.
        search->setText(QStringLiteral("gamma"));
        QApplication::processEvents();
        CHECK(dialog.ProjectVisible() == 1);
        QTest::mouseClick(clear, Qt::LeftButton);
        QApplication::processEvents();
        CHECK(search->text().isEmpty());
        CHECK(dialog.ProjectVisible() == 4);
        // Enter on the list opens the selection; without selection it does nothing.
        list->setCurrentRow(0);
        QApplication::processEvents();
        const QString chosen = list->currentItem()->data(Qt::UserRole).toString();
        QTest::keyClick(list, Qt::Key_Return);
        QApplication::processEvents();
        CHECK(!dialog.isVisible());
        CHECK(dialog.result() == int(QDialog::Accepted));
        CHECK(dialog.SelectedPath() == chosen);
    }

    // --- AP-03: cancel, Esc, Back (to the dialog, to the host, and after close). ---
    {
        AfterDarkProjectFileDialog dialog(&host, root);
        dialog.resize(1280, 800);
        dialog.show();
        CHECK(WaitLoaded(dialog));
        QTest::mouseClick(dialog.CancelButton(), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!dialog.isVisible());
        CHECK(dialog.result() == int(QDialog::Rejected));
        CHECK(dialog.SelectedPath().isEmpty());
        CHECK(!dialog.ImportRequested());
        // Hidden but alive: Back reaches the host again (no global leak).
        const int before = backCounter.count;
        const int escBefore = escCounter.count;
        SendKeyTo(*hostInput, Qt::Key_Back);
        CHECK(backCounter.count == before + 1);
        SendKeyTo(*hostInput, Qt::Key_Escape);
        CHECK(escCounter.count == escBefore + 1);
    }
    {
        AfterDarkProjectFileDialog dialog(&host, root);
        dialog.resize(1280, 800);
        dialog.show();
        CHECK(WaitLoaded(dialog));
        const int before = backCounter.count;
        const int escBefore = escCounter.count;
        // Esc routed to the host or another top-level window must NOT be
        // swallowed by this dialog's visible-time filter: the target keeps
        // its Esc and the dialog stays open.
        SendKeyTo(*hostInput, Qt::Key_Escape);
        CHECK(escCounter.count == escBefore + 1);
        CHECK(dialog.isVisible());
        QWidget other;
        other.resize(200, 80);
        auto* otherInput = new QLineEdit(&other);
        otherInput->setGeometry(4, 4, 180, 28);
        EscCounter otherEsc;
        otherInput->installEventFilter(&otherEsc);
        other.show();
        QApplication::processEvents();
        SendKeyTo(*otherInput, Qt::Key_Escape);
        CHECK(otherEsc.count == 1);
        CHECK(dialog.isVisible());
        other.hide();
        // A nested popup/dialog owns its Esc: closing the nested dialog must
        // not close the project dialog.
        QDialog nested(&dialog);
        nested.setModal(false);
        nested.resize(200, 100);
        nested.show();
        QApplication::processEvents();
        QTest::keyClick(&nested, Qt::Key_Escape);
        QApplication::processEvents();
        CHECK(!nested.isVisible());
        CHECK(dialog.isVisible());
        // Esc inside this dialog (search child) closes only this dialog; the
        // host must not receive it.
        QTest::keyClick(dialog.SearchEdit(), Qt::Key_Escape);
        QApplication::processEvents();
        CHECK(!dialog.isVisible());
        CHECK(dialog.result() == int(QDialog::Rejected));
        CHECK(dialog.SelectedPath().isEmpty());
        CHECK(backCounter.count == before);
        CHECK(escCounter.count == escBefore + 1);
    }
    {
        AfterDarkProjectFileDialog dialog(&host, root);
        dialog.resize(1280, 800);
        const int before = backCounter.count;
        QTimer::singleShot(0, &dialog, [&] {
            CHECK(WaitLoaded(dialog));
            CHECK(QApplication::activeModalWidget() == &dialog);
            // Back routed to the host window (Android after in-process
            // switch): the active modal panel consumes it and closes; the
            // host must not receive it.
            SendKeyTo(*hostInput, Qt::Key_Back);
            CHECK(!dialog.isVisible());
            CHECK(dialog.result() == int(QDialog::Rejected));
            CHECK(dialog.SelectedPath().isEmpty());
            CHECK(!dialog.ImportRequested());
            CHECK(backCounter.count == before);
        });
        CHECK(dialog.exec() == int(QDialog::Rejected));
        // After the scope ends the filter object is gone: Back reaches host.
        dialog.hide();
        QApplication::processEvents();
        SendKeyTo(*hostInput, Qt::Key_Back);
        CHECK(backCounter.count == before + 1);
    }

    // --- AP-12: W-539 modal ownership of BACK. While another modal dialog
    // (AfterDarkModal / CommandPalette / nested QDialog) is stacked above the
    // panel, its own BACK handler closes only that dialog; the panel behind
    // stays open and its own BACK still closes it afterwards. ---------------
    {
        AfterDarkProjectFileDialog dialog(&host, root);
        dialog.resize(1280, 800);
        QTimer::singleShot(0, &dialog, [&] {
            CHECK(WaitLoaded(dialog));
            CHECK(QApplication::activeModalWidget() == &dialog);
            QDialog nested(&dialog);
            nested.setModal(true);
            nested.setWindowModality(Qt::ApplicationModal);
            nested.resize(260, 120);
            BackClosingDialogFilter nestedBack;
            nestedBack.onBack = [&nested] { nested.reject(); };
            qApp->installEventFilter(&nestedBack);
            QTimer::singleShot(0, &nested, [&] {
                CHECK(QApplication::activeModalWidget() == &nested);
                // Routed to the host: the panel below must not steal it.
                const int before = backCounter.count;
                SendKeyTo(*hostInput, Qt::Key_Back);
                CHECK(!nested.isVisible());
                CHECK(backCounter.count == before);
            });
            nested.exec();
            qApp->removeEventFilter(&nestedBack);
            QApplication::processEvents();
            CHECK(dialog.isVisible());
            CHECK(QApplication::activeModalWidget() == &dialog);
            const int before = backCounter.count;
            SendKeyTo(*hostInput, Qt::Key_Back);
            CHECK(!dialog.isVisible());
            CHECK(backCounter.count == before);
        });
        CHECK(dialog.exec() == int(QDialog::Rejected));
        CHECK(!dialog.isVisible());
        CHECK(QApplication::activeModalWidget() == nullptr);
        QApplication::processEvents();
    }

    // --- AP-04: empty workspace uses the unified After-Dark empty state, not an
    // empty file dialog; import is the primary action and only sets the flag. ---
    {
        AfterDarkProjectFileDialog dialog(&host, dir.filePath(QStringLiteral("workspace-empty")));
        dialog.resize(1280, 800);
        dialog.show();
        CHECK(WaitLoaded(dialog));
        QApplication::processEvents();
        CHECK(dialog.StateName() == QStringLiteral("empty"));
        auto* emptyTitle = dialog.findChild<QLabel*>(QStringLiteral("projectDialogEmptyPageTitle"));
        auto* emptyBody = dialog.findChild<QLabel*>(QStringLiteral("projectDialogEmptyPageBody"));
        auto* emptyImport =
            dialog.findChild<QPushButton*>(QStringLiteral("projectDialogEmptyImport"));
        CHECK(emptyTitle && emptyTitle->isVisible() &&
              emptyTitle->text() == QStringLiteral("工作区还没有工程"));
        CHECK(emptyBody && emptyBody->isVisible() &&
              emptyBody->text().contains(QStringLiteral(".pmm")) &&
              emptyBody->text().contains(QStringLiteral("导入")));
        CHECK(emptyImport && emptyImport->isVisible() &&
              emptyImport->text() == QStringLiteral("导入工作区文件夹…") &&
              emptyImport->accessibleName() == QStringLiteral("导入工作区文件夹") &&
              emptyImport->height() >= 48);
        Capture(dialog, QStringLiteral("04-empty"));
        CHECK(!dialog.ProjectList()->isVisible());
        CHECK(!dialog.SearchEdit()->isVisible());
        CHECK(!dialog.OpenButton()->isVisible());
        CHECK(!dialog.ImportButton()->isVisible());
        auto* count = dialog.findChild<QLabel*>(QStringLiteral("projectDialogCount"));
        CHECK(count && !count->isVisible());
        const int before = backCounter.count;
        QTest::mouseClick(emptyImport, Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!dialog.isVisible());
        CHECK(dialog.result() == int(QDialog::Rejected));
        CHECK(dialog.ImportRequested());
        CHECK(dialog.SelectedPath().isEmpty());
        CHECK(backCounter.count == before);
    }

    // --- AP-05: read error shows a human-readable reason, no raw code. ---
    {
        AfterDarkProjectFileDialog dialog(&host, dir.filePath(QStringLiteral("missing-workspace")));
        dialog.resize(1280, 800);
        dialog.show();
        CHECK(WaitLoaded(dialog));
        QApplication::processEvents();
        CHECK(dialog.StateName() == QStringLiteral("error"));
        auto* errorTitle = dialog.findChild<QLabel*>(QStringLiteral("projectDialogErrorPageTitle"));
        auto* errorBody = dialog.findChild<QLabel*>(QStringLiteral("projectDialogErrorPageBody"));
        auto* retry = dialog.findChild<QPushButton*>(QStringLiteral("projectDialogRetry"));
        auto* import = dialog.findChild<QPushButton*>(QStringLiteral("projectDialogErrorImport"));
        auto* cancel = dialog.findChild<QPushButton*>(QStringLiteral("projectDialogErrorCancel"));
        CHECK(errorTitle && errorTitle->isVisible() &&
              errorTitle->text() == QStringLiteral("无法读取工作区"));
        CHECK(errorBody && errorBody->text().contains(QStringLiteral("目录不可用")) &&
              errorBody->text().contains(QStringLiteral("当前工程与未保存修改均保持不变")));
        CHECK(!errorBody->text().contains(QStringLiteral("workspace-missing")));
        CHECK(retry && retry->isVisible() && retry->height() >= 48);
        CHECK(import && import->isVisible() && import->height() >= 48);
        CHECK(cancel && cancel->isVisible() && cancel->height() >= 48);
        Capture(dialog, QStringLiteral("05-error"));
        CHECK(!dialog.OpenButton()->isVisible() && !dialog.SearchEdit()->isVisible());
        QTest::mouseClick(retry, Qt::LeftButton);
        CHECK(dialog.StateName() == QStringLiteral("loading") ||
              dialog.StateName() == QStringLiteral("error"));
        CHECK(WaitLoaded(dialog));
        CHECK(dialog.StateName() == QStringLiteral("error"));
        const int before = backCounter.count;
        QTest::mouseClick(import, Qt::LeftButton);
        QApplication::processEvents();
        CHECK(dialog.ImportRequested());
        CHECK(dialog.result() == int(QDialog::Rejected));
        CHECK(backCounter.count == before);
    }

    // --- AP-06: >500 .pmm shows the real truncated count + notice, no fake count. ---
    {
        QTemporaryDir big;
        CHECK(big.isValid());
        QDir bigDir(big.path());
        for (int i = 0; i < 505; ++i) {
            QFile file(bigDir.filePath(QStringLiteral("p%1.pmm").arg(i, 3, 10, QLatin1Char('0'))));
            if (file.open(QIODevice::WriteOnly))
                file.write("x");
        }
        AfterDarkProjectFileDialog dialog(&host, big.path());
        dialog.resize(1280, 800);
        dialog.show();
        CHECK(WaitLoaded(dialog));
        QApplication::processEvents();
        CHECK(dialog.StateName() == QStringLiteral("list"));
        CHECK(dialog.ProjectTotal() == 500);
        CHECK(dialog.ProjectList()->count() == 500);
        auto* count = dialog.findChild<QLabel*>(QStringLiteral("projectDialogCount"));
        auto* notice = dialog.findChild<QLabel*>(QStringLiteral("projectDialogNotice"));
        CHECK(count && count->text() == QStringLiteral("共 500 个 .pmm"));
        CHECK(notice && notice->isVisible() &&
              notice->text().contains(QStringLiteral("仅显示前 500 个")));
        Capture(dialog, QStringLiteral("06-limit-notice"));
        dialog.hide();
        QApplication::processEvents();
    }

    // --- AP-07: tablet portrait size keeps controls inside and usable. ---
    {
        AfterDarkProjectFileDialog dialog(&host, root);
        dialog.resize(837, 1280);
        dialog.show();
        CHECK(WaitLoaded(dialog));
        QApplication::processEvents();
        CHECK(Inside(*dialog.OpenButton(), dialog));
        CHECK(Inside(*dialog.CancelButton(), dialog));
        CHECK(Inside(*dialog.CloseButton(), dialog));
        CHECK(Inside(*dialog.ImportButton(), dialog));
        CHECK(Inside(*dialog.SearchEdit(), dialog));
        CHECK(Inside(*dialog.ProjectList(), dialog));
        CHECK(dialog.OpenButton()->height() >= 48 && dialog.CloseButton()->width() >= 44);
        Capture(dialog, QStringLiteral("07-portrait-837x1280"));
        dialog.hide();
        QApplication::processEvents();
    }

    // --- AP-08: loading state (>300ms) and closing/cancelling while a read is
    // still in flight: late result is ignored; a slow worker that outlives the
    // dialog never touches it (no wait(3s) + dangling `this`). ----------------
    {
        AfterDarkProjectFileDialog dialog(&host, root);
        dialog.SetLoadDelayForTest(900);
        dialog.resize(1280, 800);
        dialog.show();
        auto* loadingLayout =
            dialog.findChild<QWidget*>(QStringLiteral("projectDialogLoadingPage"));
        CHECK(loadingLayout != nullptr);
        auto* loadingCancel =
            dialog.findChild<QPushButton*>(QStringLiteral("projectDialogLoadingCancel"));
        CHECK(loadingCancel != nullptr);
        CHECK(WaitUntil([&] { return loadingCancel && loadingCancel->isVisible(); }, 3000));
        CHECK(dialog.StateName() == QStringLiteral("loading"));
        CHECK(loadingLayout && loadingLayout->isVisible());
        auto* loadingLabel =
            dialog.findChild<QLabel*>(QStringLiteral("projectDialogLoadingPageBody"));
        CHECK(loadingLabel && loadingLabel->text() == QStringLiteral("正在读取工作区…"));
        Capture(dialog, QStringLiteral("08-loading"));
        QTest::mouseClick(loadingCancel, Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!dialog.isVisible());
        CHECK(dialog.result() == int(QDialog::Rejected));
        CHECK(dialog.SelectedPath().isEmpty());
        CHECK(!dialog.ImportRequested());
        // Let the worker finish after the dialog was closed by Cancel: the
        // late result must be ignored (dialog stays hidden/rejected, no crash).
        QTest::qWait(1200);
        QApplication::processEvents();
        CHECK(!dialog.isVisible());
        CHECK(dialog.result() == int(QDialog::Rejected));
        CHECK(dialog.SelectedPath().isEmpty());
    }
    {
        // Worker read takes longer than the old 3s destructor wait. Deleting
        // the dialog must return promptly and the worker must finish without
        // touching the destroyed dialog.
        QElapsedTimer deleteTimer;
        {
            auto* dialog = new AfterDarkProjectFileDialog(&host, root);
            dialog->SetLoadDelayForTest(3600);
            dialog->resize(1280, 800);
            dialog->show();
            CHECK(WaitUntil([dialog] { return dialog->StateName() == QStringLiteral("loading"); },
                            1500));
            deleteTimer.start();
            delete dialog;
        }
        CHECK(deleteTimer.elapsed() < 1500);
        // Keep the event loop alive past the worker's artificial delay so the
        // finished callback (bound to the deleted dialog) would run if it
        // were still connected; it must be safely dropped.
        QTest::qWait(3900);
        QApplication::processEvents();
        const int before = backCounter.count;
        SendKeyTo(*hostInput, Qt::Key_Back);
        CHECK(backCounter.count == before + 1);
    }

    // --- AP-09: W-530 topmost modal layering: visible Velvet-style Qt::Tool
    // overlays and a topmost separate viewport are hidden while the panel is
    // open (also when their owner re-shows them), and only the ones visible
    // before come back afterwards with unchanged geometry/flags. -------------
    {
        QWidget toolOverlay(nullptr,
                            Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        toolOverlay.setObjectName(QStringLiteral("fake.velvetOverlay"));
        toolOverlay.setGeometry(100, 100, 400, 300);
        toolOverlay.show();
        QWidget toast(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        toast.setObjectName(QStringLiteral("fake.velvetToast"));
        toast.setGeometry(200, 500, 300, 60);
        toast.show();
        QWidget topViewport(nullptr);
        topViewport.setWindowFlags(Qt::Window | Qt::WindowStaysOnTopHint);
        topViewport.setObjectName(QStringLiteral("mmd.separateViewport"));
        topViewport.setGeometry(50, 50, 500, 320);
        topViewport.show();
        QWidget hiddenTool(nullptr, Qt::Tool | Qt::FramelessWindowHint);
        hiddenTool.setObjectName(QStringLiteral("fake.hiddenTool"));
        hiddenTool.setGeometry(10, 10, 100, 100);
        QApplication::processEvents();
        CHECK(toolOverlay.isVisible() && toast.isVisible() && topViewport.isVisible());
        CHECK(!hiddenTool.isVisible());
        const QRect toolGeometry = toolOverlay.geometry();
        const QRect toastGeometry = toast.geometry();
        const Qt::WindowFlags topFlags = topViewport.windowFlags();
        const QRect viewportGeometry = topViewport.geometry();
        {
            AfterDarkProjectFileDialog dialog(&host, root);
            dialog.resize(1280, 800);
            dialog.show();
            CHECK(WaitLoaded(dialog));
            QTest::qWait(40);
            QApplication::processEvents();
            CHECK(dialog.isVisible());
            CHECK(dialog.isModal());
            CHECK(dialog.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
            CHECK(dialog.windowFlags().testFlag(Qt::FramelessWindowHint));
            CHECK(!toolOverlay.isVisible());
            CHECK(!toast.isVisible());
            CHECK(!topViewport.isVisible());
            CHECK(!hiddenTool.isVisible());
            CHECK(host.isVisible()); // main editor window stays as the backdrop
            // VelvetShell::UpdateOverlayVisibility() (triggered by the main
            // window's ActivationChange) re-shows and raises the overlays
            // while the panel is open: they must be suppressed again.
            toolOverlay.show();
            toolOverlay.raise();
            toast.show();
            topViewport.show();
            topViewport.raise();
            QTest::qWait(40);
            QApplication::processEvents();
            CHECK(!toolOverlay.isVisible());
            CHECK(!toast.isVisible());
            CHECK(!topViewport.isVisible());
            CHECK(dialog.isVisible());
            // A window that first appears while the panel is open is
            // suppressed but must not be resurrected when the panel closes.
            QWidget lateOverlay(nullptr, Qt::Tool | Qt::FramelessWindowHint);
            lateOverlay.setObjectName(QStringLiteral("fake.lateOverlay"));
            lateOverlay.setGeometry(300, 300, 200, 100);
            lateOverlay.show();
            QTest::qWait(40);
            QApplication::processEvents();
            CHECK(!lateOverlay.isVisible());
            CHECK(dialog.isVisible());
            // Cancel: the panel closes and originally visible top-levels come
            // back with their original geometry/flags.
            QTest::mouseClick(dialog.CancelButton(), Qt::LeftButton);
            QApplication::processEvents();
            QTest::qWait(40);
            QApplication::processEvents();
            CHECK(!dialog.isVisible());
            CHECK(toolOverlay.isVisible());
            CHECK(toast.isVisible());
            CHECK(topViewport.isVisible());
            CHECK(!hiddenTool.isVisible());
            CHECK(!lateOverlay.isVisible());
            CHECK(toolOverlay.geometry() == toolGeometry);
            CHECK(toast.geometry() == toastGeometry);
            CHECK(topViewport.windowFlags() == topFlags);
            CHECK(topViewport.geometry() == viewportGeometry);
            CHECK(dialog.SelectedPath().isEmpty());
            CHECK(!dialog.ImportRequested());
            // W-569: the restored original Tool overlays were raised
            // synchronously and once more on the next event-loop turn (so
            // Android brings their native views back above the editor after
            // show()); the originally hidden and late windows are untouched.
            CHECK(dialog.RestoredToolRaiseCountForTest() == 2);
        }
        toolOverlay.hide();
        toast.hide();
        topViewport.hide();
        QApplication::processEvents();
    }

    // --- AP-10: nested exec() as used by ChooseFile keeps the topmost/modal
    // flags, suppresses overlays during the nested loop and restores them. ---
    {
        QWidget fakeOverlay(nullptr,
                            Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        fakeOverlay.setObjectName(QStringLiteral("fake.execOverlay"));
        fakeOverlay.setGeometry(120, 120, 300, 200);
        fakeOverlay.show();
        QApplication::processEvents();
        CHECK(fakeOverlay.isVisible());
        auto dialog = std::make_unique<AfterDarkProjectFileDialog>(&host, root);
        dialog->setWindowState(Qt::WindowMaximized);
        QTimer::singleShot(0, dialog.get(), [&] {
            CHECK(WaitLoaded(*dialog));
            CHECK(dialog->isVisible());
            CHECK(dialog->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
            CHECK(dialog->windowFlags().testFlag(Qt::FramelessWindowHint));
            CHECK(dialog->windowFlags().testFlag(Qt::Window));
            CHECK(dialog->isModal());
            CHECK(dialog->windowModality() == Qt::ApplicationModal);
            CHECK(!fakeOverlay.isVisible());
            CHECK(host.isVisible());
            QTest::mouseClick(dialog->CancelButton(), Qt::LeftButton);
        });
        CHECK(dialog->exec() == int(QDialog::Rejected));
        QApplication::processEvents();
        QTest::qWait(40);
        QApplication::processEvents();
        CHECK(!dialog->isVisible());
        CHECK(dialog->SelectedPath().isEmpty());
        CHECK(!dialog->ImportRequested());
        CHECK(fakeOverlay.isVisible());
        fakeOverlay.hide();
        QApplication::processEvents();
    }

    // --- AP-11: W-537 entry-page (StartScreen-like) flow: a focused host
    // button opens the panel via nested exec(); search -> no results -> BACK
    // closes the panel, clears the modal stack and returns focus to the host.
    // Destroying the host afterwards must not crash (no dangling focus). ------
    {
        host.hide();
        QApplication::processEvents();
        QWidget entryHost;
        entryHost.resize(1280, 800);
        auto* entryOpen = new QPushButton(QStringLiteral("打开工程"), &entryHost);
        entryOpen->setObjectName(QStringLiteral("fake.entryOpen"));
        entryOpen->setGeometry(120, 140, 220, 56);
        entryHost.show();
        entryHost.raise();
        entryHost.activateWindow();
        entryOpen->setFocus();
        QApplication::processEvents();
        CHECK(entryHost.isVisible());
        CHECK(QApplication::focusWidget() == entryOpen);
        for (int route = 0; route < 2; ++route) {
            auto dialog = std::make_unique<AfterDarkProjectFileDialog>(&entryHost, root);
            dialog->resize(1280, 800);
            QTimer::singleShot(0, dialog.get(), [&, route] {
                CHECK(WaitLoaded(*dialog));
                auto* search = dialog->SearchEdit();
                search->setFocus();
                QApplication::processEvents();
                // W-537: while the panel is the active modal dialog its window
                // owns activation/focus, so typing reaches the search field
                // (and IME attaches to the panel, not the host viewport).
                CHECK(QApplication::activeWindow() == dialog.get());
                CHECK(QApplication::focusWidget() == search);
                search->setText(QStringLiteral("zzz"));
                QApplication::processEvents();
                CHECK(dialog->StateName() == QStringLiteral("noresults"));
                CHECK(QApplication::activeModalWidget() == dialog.get());
                if (route == 0)
                    SendKeyTo(*entryOpen, Qt::Key_Back); // Back routed to entry window
                else
                    QTest::keyClick(search, Qt::Key_Back); // Back to the search child
            });
            const int result = dialog->exec();
            QApplication::processEvents();
            CHECK(result == int(QDialog::Rejected));
            CHECK(!dialog->isVisible());
            CHECK(dialog->SelectedPath().isEmpty());
            CHECK(!dialog->ImportRequested());
            CHECK(QApplication::activeModalWidget() == nullptr);
            CHECK(QApplication::activeWindow() == &entryHost);
            if (QApplication::focusWidget() != entryOpen) {
                auto* fw = QApplication::focusWidget();
                std::cerr << "focus after close route=" << route << ": "
                          << (fw ? fw->metaObject()->className() : "null")
                          << " name=" << (fw ? fw->objectName().toStdString() : "")
                          << " activeWindow="
                          << (QApplication::activeWindow()
                                  ? QApplication::activeWindow()->objectName().toStdString()
                                  : "null")
                          << "\n";
            }
            CHECK(QApplication::focusWidget() == entryOpen);
            CHECK(entryHost.isVisible());
            dialog.reset();
            QApplication::processEvents();
        }
        // Destroy the entry host (like EditorWindow destroying StartScreen on
        // exit): no dangling focus object / crash.
        entryHost.hide();
        QApplication::processEvents();
        host.show();
        QApplication::processEvents();
    }

    // Final leak check after every dialog object is gone: Back reaches host.
    {
        const int before = backCounter.count;
        const int escBefore = escCounter.count;
        SendKeyTo(*hostInput, Qt::Key_Back);
        CHECK(backCounter.count == before + 1);
        SendKeyTo(*hostInput, Qt::Key_Escape);
        CHECK(escCounter.count == escBefore + 1);
    }

    if (failures) {
        std::cerr << "qt_after_dark_project_file_dialog FAIL (" << failures << ")\n";
        return 1;
    }
    std::cout << "qt_after_dark_project_file_dialog PASS\n";
    return 0;
}
