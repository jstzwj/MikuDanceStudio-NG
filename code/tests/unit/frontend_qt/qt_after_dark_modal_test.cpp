// W436 / W-29 modal primitives (offscreen): every AfterDarkModal action button
// carries a stable objectName (afterDark.action0/1/2...) and an accessibleName
// equal to its label, in SetActions order. The unsaved three-way prompt, the
// open-failure modal and the empty-workspace guidance all reuse this primitive,
// so automation/uiautomator can address them by role.
// W-29 geometry gate: ComputeModalLayout now gives every action button 48px
// height (the spec's desktop value; above the >=44 touch tier) and a primary
// action at least 160px wide (other actions at least 112px). The buttons must
// not overlap and each must stay inside the modal. The earlier 42px/118px
// geometry from before the W-29 landing is covered by these assertions now.
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QKeyEvent>
#include <QPushButton>
#include <QTest>
#include <QTimer>
#include <iostream>

using namespace mikudancestudio::qt::velvet;

namespace {
int failures = 0;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

struct Case {
    QString label;
    AfterDarkRole role;
    bool defaultFocus;
};

// Counts BACK presses that actually reach the host widget. The visible active
// AfterDarkModal consumes BACK application-wide (W-538); after hide/destroy the
// key must reach the host again.
class BackCounter final : public QObject {
public:
    int count = 0;
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::KeyPress &&
            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Back)
            ++count;
        return false;
    }
};

void SendBack(QWidget& target) {
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Back, Qt::NoModifier);
    QCoreApplication::sendEvent(&target, &press);
    QApplication::processEvents();
}

// Verifies the stable names, accessible names, default focus and geometry of
// the buttons of a shown modal, then clicks `clickIndex` and checks Chosen().
void CheckActionNames(AfterDarkModal& modal, const QVector<Case>& actions) {
    modal.SetActions(QVector<AfterDarkAction>{});
    QVector<AfterDarkAction> list;
    for (const Case& c : actions)
        list.push_back({c.label, c.role, c.defaultFocus});
    modal.SetActions(list);
    modal.show();
    QApplication::processEvents();
    CHECK(modal.objectName() == QStringLiteral("velvet.afterDarkModal"));
    CHECK(modal.isVisible());
    CHECK(modal.ActionButton(-1) == nullptr);
    CHECK(modal.ActionButton(int(actions.size())) == nullptr);
    QRect previous;
    for (int i = 0; i < actions.size(); ++i) {
        QPushButton* button = modal.ActionButton(i);
        CHECK(button != nullptr);
        if (!button)
            continue;
        CHECK(button->objectName() == QStringLiteral("afterDark.action%1").arg(i));
        CHECK(button->accessibleName() == actions[i].label);
        CHECK(button->text() == actions[i].label);
        CHECK(button->isVisible() && button->isEnabled());
        CHECK(button->isDefault() == actions[i].defaultFocus);
        CHECK(button->mapTo(&modal, QPoint(0, 0)).x() >= 0);
        CHECK(button->mapTo(&modal, QPoint(0, 0)).y() >= 0);
        CHECK(button->mapTo(&modal, QPoint(0, 0)).x() + button->width() <= modal.width());
        CHECK(button->mapTo(&modal, QPoint(0, 0)).y() + button->height() <= modal.height());
        // W-29 size gate: 48px spec height (>=44 touch tier); primary >=160 wide,
        // other actions >=112 wide.
        CHECK(button->height() >= 48);
        CHECK(button->height() >= 44);
        if (actions[i].role == AfterDarkRole::Primary)
            CHECK(button->width() >= 160);
        else
            CHECK(button->width() >= 112);
        const QRect rect(button->mapTo(&modal, QPoint(0, 0)), button->size());
        CHECK(rect.width() >= 44 && rect.height() >= 44);
        if (!previous.isNull()) {
            CHECK(rect.left() >= previous.right());
            CHECK(rect.top() == previous.top());
        }
        previous = rect;
        std::cerr << "action" << i << " size=" << button->width() << "x" << button->height()
                  << " name=" << button->objectName().toStdString() << '\n';
    }
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QWidget host;
    host.resize(1600, 900);
    host.show();
    QApplication::processEvents();

    // --- Unsaved three-way prompt: 保存并继续 / 不保存，继续打开 / 取消. ---
    {
        AfterDarkModal modal(&host);
        modal.SetTitle(QStringLiteral("未保存的更改"));
        modal.SetMessage(QStringLiteral("当前工程有未保存的更改。继续前可以先保存这部分修改。"));
        modal.SetDetail(QStringLiteral("demo_project.pmm"));
        const QVector<Case> actions = {
            {QStringLiteral("保存并继续"), AfterDarkRole::Primary, true},
            {QStringLiteral("不保存，继续打开"), AfterDarkRole::Danger, false},
            {QStringLiteral("取消"), AfterDarkRole::Normal, false},
        };
        CheckActionNames(modal, actions);
        CHECK(modal.ActionButton(0) && modal.ActionButton(0)->isDefault());
        CHECK(modal.ActionButton(1) && !modal.ActionButton(1)->isDefault());
        CHECK(modal.ActionButton(2) && !modal.ActionButton(2)->isDefault());
        QTest::mouseClick(modal.ActionButton(1), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!modal.isVisible());
        CHECK(modal.Chosen() == 1);
        CHECK(modal.result() == int(QDialog::Accepted));
    }

    // --- Empty-workspace guidance: 导入工作区文件夹… / 取消. The first action
    // is the default; cancel and Esc both choose nothing.
    {
        AfterDarkModal modal(&host);
        modal.SetTitle(QStringLiteral("尚无工作区"));
        modal.SetMessage(QStringLiteral("还没有可用的工程工作区，先导入一个包含 .pmm 的文件夹。"));
        const QVector<Case> actions = {
            {QStringLiteral("导入工作区文件夹…"), AfterDarkRole::Primary, true},
            {QStringLiteral("取消"), AfterDarkRole::Normal, false},
        };
        CheckActionNames(modal, actions);
        QTest::mouseClick(modal.ActionButton(0), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!modal.isVisible());
        CHECK(modal.Chosen() == 0);
    }
    {
        AfterDarkModal modal(&host);
        modal.SetTitle(QStringLiteral("尚无工作区"));
        modal.SetActions({{QStringLiteral("导入工作区文件夹…"), AfterDarkRole::Primary, true},
                          {QStringLiteral("取消"), AfterDarkRole::Normal, false}});
        modal.show();
        QApplication::processEvents();
        QTest::mouseClick(modal.ActionButton(1), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!modal.isVisible());
        CHECK(modal.Chosen() == 1);
    }

    // --- Open-failure modal: 选择其他工程… / 重试 / 取消. ---
    {
        AfterDarkModal modal(&host);
        modal.SetTitle(QStringLiteral("打开工程失败"));
        modal.SetMessage(QStringLiteral("缺少模型文件，无法打开该工程。"));
        modal.SetDetail(QStringLiteral("broken_scene.pmm"));
        const QVector<Case> actions = {
            {QStringLiteral("选择其他工程…"), AfterDarkRole::Primary, true},
            {QStringLiteral("重试"), AfterDarkRole::Normal, false},
            {QStringLiteral("取消"), AfterDarkRole::Normal, false},
        };
        CheckActionNames(modal, actions);
        QTest::mouseClick(modal.ActionButton(1), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(!modal.isVisible());
        CHECK(modal.Chosen() == 1);
    }

    // --- Rebuilding the action list replaces the buttons with fresh stable
    // names (inline save error path keeps the same three actions). ---
    {
        AfterDarkModal modal(&host);
        modal.SetActions({{QStringLiteral("保存并继续"), AfterDarkRole::Primary, true},
                          {QStringLiteral("不保存，继续打开"), AfterDarkRole::Danger, false},
                          {QStringLiteral("取消"), AfterDarkRole::Normal, false}});
        modal.SetInlineError(
            QStringLiteral("保存失败，未打开新工程：无法写入文件。当前工程与未保存修改仍保留。"));
        modal.show();
        QApplication::processEvents();
        CHECK(modal.InlineError().contains(QStringLiteral("保存失败")));
        for (int i = 0; i < 3; ++i) {
            QPushButton* button = modal.ActionButton(i);
            CHECK(button && button->objectName() == QStringLiteral("afterDark.action%1").arg(i));
            CHECK(button && button->isVisible());
        }
        QTest::mouseClick(modal.ActionButton(2), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(modal.Chosen() == 2);
    }

    // --- W-538: Android BACK (Qt::Key_Back) closes only the visible active
    // AfterDarkModal, no matter which window receives the key; the key is
    // consumed while the modal is active, and hidden/destroyed modals stop
    // consuming BACK (no leaked qApp event filter). ---
    {
        QWidget backHost;
        backHost.resize(640, 480);
        backHost.show();
        QApplication::processEvents();
        BackCounter counter;
        backHost.installEventFilter(&counter);
        SendBack(backHost);
        CHECK(counter.count == 1); // no modal: BACK reaches the host
        counter.count = 0;

        AfterDarkModal modal(&backHost);
        modal.SetTitle(QStringLiteral("未保存的更改"));
        modal.SetActions({{QStringLiteral("保存并继续"), AfterDarkRole::Primary, true},
                          {QStringLiteral("不保存，继续打开"), AfterDarkRole::Danger, false},
                          {QStringLiteral("取消"), AfterDarkRole::Normal, false}});
        QTimer::singleShot(0, [&] {
            CHECK(QApplication::activeModalWidget() == &modal);
            SendBack(backHost); // routed to the host window, not to the modal
        });
        CHECK(modal.ExecModal() == -1);
        QApplication::processEvents();
        CHECK(!modal.isVisible());
        CHECK(modal.Chosen() == -1);
        CHECK(modal.result() == int(QDialog::Rejected));
        CHECK(counter.count == 0); // consumed by the visible active modal
        SendBack(backHost);
        CHECK(counter.count == 1); // filter removed on hide: BACK reaches host

        // A hidden modal must not swallow BACK.
        modal.show();
        QApplication::processEvents();
        modal.hide();
        QApplication::processEvents();
        counter.count = 0;
        SendBack(backHost);
        CHECK(counter.count == 1);

        // A modal destroyed while visible must not leave a filter behind.
        counter.count = 0;
        {
            AfterDarkModal transient(&backHost);
            transient.SetActions({{QStringLiteral("取消"), AfterDarkRole::Normal, true}});
            transient.show();
            QApplication::processEvents();
            CHECK(transient.isVisible());
        }
        QApplication::processEvents();
        SendBack(backHost);
        CHECK(counter.count == 1);
        backHost.removeEventFilter(&counter);
    }

    // --- Two nested AfterDarkModal instances: BACK closes only the active
    // (topmost) modal; the one underneath stays and handles the next BACK. ---
    {
        QWidget backHost;
        backHost.resize(640, 480);
        backHost.show();
        QApplication::processEvents();
        BackCounter counter;
        backHost.installEventFilter(&counter);
        AfterDarkModal lower(&backHost);
        lower.SetActions({{QStringLiteral("取消"), AfterDarkRole::Normal, true}});
        AfterDarkModal upper(&backHost);
        upper.SetActions({{QStringLiteral("保存并继续"), AfterDarkRole::Primary, true},
                          {QStringLiteral("取消"), AfterDarkRole::Normal, false}});
        QTimer::singleShot(0, [&] {
            CHECK(QApplication::activeModalWidget() == &lower);
            QTimer::singleShot(0, [&] {
                CHECK(QApplication::activeModalWidget() == &upper);
                SendBack(backHost);
            });
            CHECK(upper.ExecModal() == -1);
            QApplication::processEvents();
            CHECK(!upper.isVisible());
            CHECK(upper.Chosen() == -1);
            CHECK(lower.isVisible());
            CHECK(counter.count == 0);
            SendBack(backHost); // closes the lower modal from inside its exec
        });
        CHECK(lower.ExecModal() == -1);
        QApplication::processEvents();
        CHECK(!lower.isVisible());
        CHECK(lower.Chosen() == -1);
        CHECK(counter.count == 0);
        SendBack(backHost);
        CHECK(counter.count == 1);
        backHost.removeEventFilter(&counter);
    }

    if (failures) {
        std::cerr << "qt_after_dark_modal FAIL (" << failures << ")\n";
        return 1;
    }
    std::cout << "qt_after_dark_modal PASS\n";
    return 0;
}
