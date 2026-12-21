// W-474 (W477): the Velvet shell "更多" menu has "返回引导页面" directly above
// "退出". Choosing it returns to the Velvet entry screen (ShowEntry) while the
// project, session, undo stack and dirty flag are kept: no save prompt, no
// write, no close, no data reset. From the entry screen the user can reopen a
// project through the W-29 flow (unsaved three-way prompt still works).
#include "editor_window.hpp"
#include "editor_settings.hpp"
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QTimer>

#include <iostream>
#include <optional>
#include <string>

using namespace mikudancestudio;
using namespace mikudancestudio::qt;

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace {
void WaitMs(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    CHECK(QGuiApplication::platformName() == "offscreen" && argc == 3);
    const auto root = std::filesystem::absolute(argv[1]);
    const auto assets = std::filesystem::absolute(argv[2]);
    std::string reason;
    QTemporaryDir temp;
    CHECK(temp.isValid());

    // Two valid projects in the fixture dir (same pattern as qt_velvet_open_flow).
    {
        qt::EditorWindow maker(assets, true);
        CHECK(maker.Session().ImportModel(root / "triangle.pmx", reason));
        CHECK(maker.Save(root / "guide-base.pmm"));
        CHECK(maker.Save(root / "guide-target.pmm"));
    }
    const QString basePath = qt::Path(root / "guide-base.pmm");
    const QString targetPath = qt::Path(root / "guide-target.pmm");

    const QString settingsPath = QDir(temp.path()).filePath("guide.json");
    qt::EditorSettingsStore store(settingsPath);
    qt::EditorWindow window(assets, true, nullptr, std::optional<qt::EditorSettingsStore>(store));
    window.resize(1600, 1000);
    window.show();
    QApplication::processEvents();
    window.EnableVelvetUi();
    QApplication::processEvents();
    auto& session = window.Session();
    CHECK(session.ImportModel(root / "triangle.pmx", reason));
    CHECK(window.Save(root / "guide-base.pmm"));
    CHECK(session.SetBone(0, 0, {1, 2, 3}, {0, 0, 0, 1}, reason));
    CHECK(session.Dirty() && session.CanUndo());
    CHECK(qt::Path(session.Path()) == basePath);
    QByteArray projectBefore;
    {
        QFile file(basePath);
        CHECK(file.open(QIODevice::ReadOnly));
        projectBefore = file.readAll();
        CHECK(!projectBefore.isEmpty());
    }

    int modalCalls = 0;
    QStringList modalLabels;
    window.SetVelvetModalResponder([&](const QString&, const QString&, const QString&,
                                       const QString&, const QStringList& labels) {
        ++modalCalls;
        modalLabels = labels;
        return -1;
    });
    QStringList menuLabels;
    int menuCalls = 0;
    int menuAnswer = -1;
    window.SetVelvetMenuResponder([&](const QStringList& labels) {
        ++menuCalls;
        menuLabels = labels;
        return menuAnswer;
    });

    // Stage first: the entry screen is hidden.
    window.VelvetUi()->ShowStage();
    QApplication::processEvents();
    CHECK(!window.VelvetUi()->Start()->isVisible());
    CHECK(!velvet::AfterDarkMenu::AnyOpen());

    // 1) Menu contains "返回引导页面" directly above "退出" (below "切换经典界面").
    const QString guide = QStringLiteral("返回引导页面");
    const QString quit = QStringLiteral("退出");
    const QString classic = QStringLiteral("切换经典界面");
    menuAnswer = -2; // first call: only observe the labels, choose nothing
    window.ShowVelvetMenu();
    QApplication::processEvents();
    CHECK(menuCalls == 1);
#ifndef __ANDROID__
    CHECK(menuLabels.size() == 7);
    CHECK(menuLabels.value(0) == QStringLiteral("打开工程…"));
#endif
    const int guideIndex = menuLabels.indexOf(guide);
    CHECK(guideIndex > 0);
    CHECK(menuLabels.value(guideIndex - 1) == classic);
    CHECK(menuLabels.value(guideIndex + 1) == quit);
    CHECK(!velvet::AfterDarkMenu::AnyOpen());

    // 2) Choosing "返回引导页面" shows the entry screen and keeps everything:
    //    no save prompt (modal not called), project file untouched, session
    //    still dirty with its undo stack and path.
    menuAnswer = guideIndex;
    WaitMs(230); // W-469 close-through debounce (200 ms)
    window.ShowVelvetMenu();
    QApplication::processEvents();
    CHECK(menuCalls == 2);
    CHECK(modalCalls == 0);
    CHECK(window.VelvetUi()->Start()->isVisible());
    CHECK(session.Dirty());
    CHECK(session.CanUndo());
    CHECK(qt::Path(session.Path()) == basePath);
    CHECK(!velvet::AfterDarkMenu::AnyOpen());
    {
        QFile file(basePath);
        CHECK(file.open(QIODevice::ReadOnly));
        CHECK(file.readAll() == projectBefore);
    }

    // 3) Rapid repeated menu requests do not re-enter / stack (debounce): the
    //    second request within 200 ms is ignored and the entry screen stays.
    const int callsBefore = menuCalls;
    window.ShowVelvetMenu();
    window.ShowVelvetMenu();
    QApplication::processEvents();
    CHECK(menuCalls == callsBefore);
    CHECK(window.VelvetUi()->Start()->isVisible());
    CHECK(!velvet::AfterDarkMenu::AnyOpen());

    // 4) From the entry screen the user can reopen a project (W-29 flow): the
    //    unsaved three-way prompt still appears (dirty kept) and "不保存，继续
    //    打开" opens the target project on the stage.
    window.SetVelvetFileChooser([&](bool, const QString&, const QString&) { return targetPath; });
    window.SetVelvetModalResponder([&](const QString&, const QString&, const QString&,
                                       const QString&, const QStringList& labels) {
        ++modalCalls;
        modalLabels = labels;
        for (int i = 0; i < labels.size(); ++i)
            if (labels[i].contains(QStringLiteral("不保存")))
                return i;
        return -1;
    });
    modalCalls = 0;
    modalLabels.clear();
    WaitMs(230);
    window.VelvetOpenProject();
    QApplication::processEvents();
    CHECK(modalCalls == 1);
    CHECK(modalLabels.join(QStringLiteral("|")) ==
          QStringLiteral("保存并继续|不保存，继续打开|取消"));
    CHECK(qt::Path(session.Path()) == targetPath);
    CHECK(!window.VelvetUi()->Start()->isVisible());
    CHECK(!velvet::AfterDarkMenu::AnyOpen());

    // 5) Returning again from the reopened project keeps the new project path.
    menuAnswer = guideIndex;
    menuLabels.clear();
    WaitMs(230);
    window.ShowVelvetMenu();
    QApplication::processEvents();
    CHECK(menuLabels.indexOf(guide) > 0);
    CHECK(window.VelvetUi()->Start()->isVisible());
    CHECK(qt::Path(session.Path()) == targetPath);
    CHECK(!velvet::AfterDarkMenu::AnyOpen());

    // 6) Cancelling the menu (responder returns -1) leaves the entry screen as is.
    menuAnswer = -1;
    WaitMs(230);
    window.ShowVelvetMenu();
    QApplication::processEvents();
    CHECK(window.VelvetUi()->Start()->isVisible());
    CHECK(qt::Path(session.Path()) == targetPath);

    window.SetVelvetMenuResponder({});
    window.SetVelvetModalResponder({});
    window.SetVelvetFileChooser({});
    std::puts("W-474/W477 return-to-guide menu + session preservation passed");
    return 0;
}
