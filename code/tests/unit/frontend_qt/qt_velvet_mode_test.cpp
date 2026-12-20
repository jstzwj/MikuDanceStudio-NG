// Velvet Stage takeover, exercised on the real editor window (offscreen QPA).
// Covers the P0-12 routing contract (masks + click-through), P0-1 dock dispatch,
// P0-2/3/4 tutorial gating, P0-5 firstRun persistence and P0-17 classic restore.
#include "command_palette.hpp"
#include "editor_window_layout.hpp"
#include "editor_window.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "velvet/velvet_widgets.hpp"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMenuBar>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>
#include <QTest>
#include <QTemporaryDir>
#include <iostream>
#include <memory>

using namespace mikudancestudio;

namespace {
int failures = 0;
#define STEP(name)                                                                                 \
    do {                                                                                           \
        std::cerr << "step: " << (name) << std::endl;                                              \
    } while (false)
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n';                           \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    STEP("start");
    CHECK(QGuiApplication::platformName() == QStringLiteral("offscreen"));
    // Window sizing rules (docs/design/system/WINDOW_AND_ASPECT.md).
    {
        using namespace qt::layout;
        CHECK(VelvetWindowSize(QSize(1920, 1080)) == QSize(1600, 900));
        CHECK(VelvetWindowSize(QSize(2560, 1440)) == QSize(1600, 900));
        CHECK(VelvetWindowSize(QSize(1366, 728)) == QSize(1152, 648));
        CHECK(VelvetWindowSize(QSize(800, 600)) == QSize(1024, 576));
        CHECK(IsSixteenByNine(VelvetWindowSize(QSize(1366, 728))));
        CHECK(!IsSixteenByNine(QSize(1800, 900))); // 18:9 supported, not the default
        CHECK(FitSixteenByNine(QSize(1900, 900)) == QSize(1600, 900));
    }
    CHECK(argc >= 2);
    if (argc < 2)
        return 1;

    QTemporaryDir directory;
    CHECK(directory.isValid());
    STEP("tempdir");
    const QString settingsPath = QDir(directory.path()).filePath(QStringLiteral("editor.json"));
    qt::EditorSettingsStore store(settingsPath);
    STEP("store");

    const bool withSettings = qEnvironmentVariableIsEmpty("MDS_VELVET_TEST_NO_SETTINGS");
    std::unique_ptr<qt::EditorWindow> windowHolder;
    try {
        windowHolder = std::make_unique<qt::EditorWindow>(
            std::filesystem::absolute(argv[1]), true, nullptr,
            withSettings ? std::optional<qt::EditorSettingsStore>(store)
                         : std::optional<qt::EditorSettingsStore>{});
    } catch (const std::exception& error) {
        std::cerr << "CTOR EXCEPTION: " << error.what() << std::endl;
        return 1;
    }
    qt::EditorWindow& window = *windowHolder;
    STEP("window constructed");
    window.resize(1600, 1000);
    window.show();
    app.processEvents();
    CHECK(!window.VelvetActive());
    STEP("window shown");

    // ---------------------------------------------------------------- takeover
    window.EnableVelvetUi();
    app.processEvents();
    STEP("velvet enabled");
    auto* velvet = window.VelvetUi();
    CHECK(window.VelvetActive() && velvet != nullptr);
    if (!velvet)
        return 1;
    // After-Dark stage/entry sizing: 16:9 default and 1024x576 minimum, never
    // the classic 1024x768 / 640x480 defaults.
    CHECK(window.width() * 9 == window.height() * 16);
    CHECK(window.minimumWidth() == 1024 && window.minimumHeight() == 576);
    CHECK(!window.menuBar()->isVisible());
    CHECK(velvet->Start()->isVisible()); // first run shows the entry screen
    CHECK(!velvet->Start()->ResumeAvailable());
    CHECK(window.windowTitle().contains(QStringLiteral("Velvet")));
    // The Riko head close-up bitmap ships in res/assets/entry and is loaded
    // by the real editor startup; the 4:5 close-up slot is 108vh tall, top
    // -4vh and left -3vw (ENTRY_SPEC §3.2 / riko entry-hero EXPORT_SPEC plan B).
    CHECK(velvet->HeroAvailable());
    {
        auto* heroStart = velvet->Start();
        CHECK(qAbs(heroStart->HeroRect().height() - heroStart->height() * 1.08) < 0.6);
        CHECK(qAbs(heroStart->HeroRect().width() / heroStart->HeroRect().height() - 0.8) < 0.01);
        CHECK(qAbs(heroStart->HeroRect().left() + heroStart->width() * 0.03) < 0.6);
        CHECK(qAbs(heroStart->HeroRect().top() + heroStart->height() * 0.04) < 0.6);
        CHECK(heroStart->HeroRect().right() < heroStart->PrimaryRect().left());
    }
    // Entry-page geometry and hit testing share one layout, with no overlap.
    {
        auto* start = velvet->Start();
        CHECK(start->StageCardRect().isValid() && start->ClassicCardRect().isValid());
        CHECK(!start->StageCardRect().intersects(start->ClassicCardRect()));
        CHECK(QRectF(start->rect()).contains(start->PrimaryRect()));
        CHECK(QRectF(start->rect()).contains(start->SecondaryRect()));
        CHECK(QRectF(start->rect()).contains(start->OpenProjectRect()));
        CHECK(start->PrimaryLabel() == QStringLiteral("用示例开始"));
        QTest::mouseClick(start, Qt::LeftButton, Qt::NoModifier,
                          start->ClassicCardRect().center().toPoint());
        CHECK(start->InterfaceChoice() == 1);
        CHECK(start->PrimaryLabel() == QStringLiteral("进入经典界面"));
        QTest::mouseClick(start, Qt::LeftButton, Qt::NoModifier,
                          start->StageCardRect().center().toPoint());
        CHECK(start->InterfaceChoice() == 0);
        const bool rememberBefore = start->RememberChoice();
        QTest::mouseClick(start, Qt::LeftButton, Qt::NoModifier,
                          start->RememberRect().center().toPoint());
        CHECK(start->RememberChoice() != rememberBefore);
        start->SetRememberChoice(true);
        // A missing hero bitmap hides the hero but never changes the layout.
        start->SetHeroImage(QStringLiteral("Z:/mds-missing-hero/character.png"));
        CHECK(!start->HeroAvailable());

        // Entry page v2.1 (ENTRY_SPEC): left hero / right copy, no age marker
        // anywhere (footer, title, button, hint, accessibility strings).
        bool forbidden = false;
        bool disclaimer = false;
        for (const QString& text : start->VisibleTexts()) {
            if (text.contains(QStringLiteral("18+")) || text.contains(QStringLiteral("成人")) ||
                text.contains(QStringLiteral("成年")) || text.contains(QStringLiteral("年龄")))
                forbidden = true;
            if (text == QStringLiteral("独立项目 · 与 MikuMikuDance / Crypton 无隶属关系"))
                disclaimer = true;
        }
        CHECK(!forbidden);
        CHECK(disclaimer);
        CHECK(start->VisibleTexts().size() >= 10);
        CHECK(start->HeroRect().left() < 0);
        CHECK(start->HeroRect().right() < start->PrimaryRect().left());
        CHECK(start->PrimaryRect().left() >= start->width() * 0.52);
        CHECK(!start->HeroRect().intersects(start->StageCardRect()));
        CHECK(start->PrimaryRect().height() >= 44);
        CHECK(start->RememberRect().height() >= 32);
    }

    // Entry layout across every window class: 16:9, 18:9, 21:9 and the
    // 1024x576 minimum, plus the narrow branches the spec reserves.
    {
        using namespace qt::velvet;
        StartScreen screen;
        struct Case {
            QSize size;
            bool resume;
        };
        const Case cases[] = {{{1600, 900}, false},  {{1280, 720}, false},  {{1800, 900}, false},
                              {{2520, 1080}, false}, {{2160, 1080}, false}, {{1024, 576}, false},
                              {{1600, 900}, true},   {{1280, 720}, true}};
        for (const Case& c : cases) {
            screen.resize(c.size);
            screen.SetResumeAvailable(c.resume,
                                      c.resume ? QStringLiteral("demo_project.pmm") : QString());
            screen.show();
            QApplication::processEvents();
            const QRectF page(0, 0, c.size.width(), c.size.height());
            CHECK(page.contains(screen.PrimaryRect()));
            CHECK(page.contains(screen.SecondaryRect()));
            CHECK(page.contains(screen.OpenProjectRect()));
            if (!c.resume) {
                CHECK(page.contains(screen.StageCardRect()));
                CHECK(page.contains(screen.ClassicCardRect()));
                CHECK(!screen.StageCardRect().intersects(screen.ClassicCardRect()));
                CHECK(screen.HeroRect().right() < screen.StageCardRect().left());
                // Head close-up slot: display height 108vh, 4:5 frame, left -3vw,
                // top -4vh, and at least a 24px gap before the copy column.
                CHECK(qAbs(screen.HeroRect().height() - c.size.height() * 1.08) < 0.6);
                CHECK(qAbs(screen.HeroRect().width() / screen.HeroRect().height() - 0.8) < 0.01);
                CHECK(qAbs(screen.HeroRect().left() + c.size.width() * 0.03) < 0.6);
                CHECK(qAbs(screen.HeroRect().top() + c.size.height() * 0.04) < 0.6);
                CHECK(screen.HeroRect().right() + 24 <= screen.StageCardRect().left() + 0.6);
            } else {
                CHECK(page.contains(screen.RecentRect()));
                CHECK(page.contains(screen.NewProjectRect()));
                CHECK(screen.TitleText() == QStringLiteral("回到你的舞台"));
                CHECK(screen.PrimaryLabel().contains(QStringLiteral("demo_project.pmm")));
            }
            for (const QString& text : screen.VisibleTexts()) {
                CHECK(!text.contains(QStringLiteral("18+")) &&
                      !text.contains(QStringLiteral("成人")) &&
                      !text.contains(QStringLiteral("成年")) &&
                      !text.contains(QStringLiteral("年龄")));
            }
        }
        // <=900: hero top-left behind UI, right-aligned copy, touch hit sizes.
        screen.resize(900, 800);
        screen.SetResumeAvailable(false, {});
        QApplication::processEvents();
        CHECK(qAbs(screen.HeroRect().top() - 66.0) < 0.5);
        CHECK(screen.HeroRect().width() >= 900 * 0.80);
        CHECK(qAbs(screen.HeroRect().height() - screen.HeroRect().width()) < 0.5);
        CHECK(screen.PrimaryRect().height() >= 44);
        CHECK(screen.RememberRect().height() >= 44);
        CHECK(screen.PrimaryRect().left() > screen.width() * 0.30);
        // <=560: single-column cards and a full-width primary action.
        screen.resize(390, 844);
        QApplication::processEvents();
        CHECK(screen.StageCardRect().bottom() < screen.ClassicCardRect().top());
        CHECK(qAbs(screen.PrimaryRect().width() - (screen.width() - 44)) < 2);
        CHECK(screen.PrimaryRect().height() >= 48);
        screen.resize(560, 800);
        QApplication::processEvents();
        CHECK(screen.StageCardRect().bottom() < screen.ClassicCardRect().top());
        // Single column returns at <=560 only.
        screen.resize(900, 800);
        QApplication::processEvents();
        CHECK(screen.StageCardRect().bottom() <= screen.ClassicCardRect().bottom());
        CHECK(qAbs(screen.StageCardRect().top() - screen.ClassicCardRect().top()) < 0.5);

        // Keyboard focus: Tab order per ENTRY_SPEC, activation, visible ring.
        screen.resize(1600, 900);
        screen.SetResumeAvailable(false, {});
        screen.show();
        screen.setFocus();
        QApplication::processEvents();
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("open"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("stage"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("classic"));
        QTest::keyClick(&screen, Qt::Key_Return);
        CHECK(screen.InterfaceChoice() == 1);
        CHECK(screen.PrimaryLabel() == QStringLiteral("进入经典界面"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("primary"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("remember"));
        const bool rememberBefore = screen.RememberChoice();
        QTest::keyClick(&screen, Qt::Key_Space);
        CHECK(screen.RememberChoice() != rememberBefore);
        CHECK(screen.FocusRingRect().isValid());
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("open"));
        QTest::keyClick(&screen, Qt::Key_Backtab);
        CHECK(screen.FocusedItem() == QStringLiteral("remember"));
        screen.SetResumeAvailable(true, QStringLiteral("demo_project.pmm"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("primary"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("recent"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("new"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("openProject"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("tutorial"));
        QTest::keyClick(&screen, Qt::Key_Tab);
        CHECK(screen.FocusedItem() == QStringLiteral("primary"));
        screen.hide();
    }

    auto* chrome = velvet->Chrome();
    auto* coach = velvet->Coach();
    auto* hud = velvet->Hud();
    const QRectF dock = chrome->DockRect();
    STEP("layers");

    // ------------------------------------------------ P0-12 routing contract
    // Empty stage belongs to the viewport. The overlay carries no 1-bit window
    // mask (which would stair-step rounded edges); AcceptsPointer() is the
    // routing rule that translucent pixels follow.
    CHECK(chrome->mask().isEmpty());
    CHECK(chrome->AcceptsPointer(dock.center()));
    CHECK(!chrome->AcceptsPointer(QPointF(chrome->width() * 0.5, chrome->height() * 0.45)));
    CHECK(!chrome->AcceptsPointer(QPointF(400, chrome->height() - 300)));
    // The HUD must be click-through at the native level.
    CHECK(hud->testAttribute(Qt::WA_TransparentForMouseEvents));

    // ------------------------------------------------ P0-1 dock dispatch
    QTest::mouseClick(chrome, Qt::LeftButton, Qt::NoModifier,
                      chrome->DockHits().value(0).center().toPoint());
    app.processEvents();
    STEP("dock click");
    const int dockIndex = chrome->DockAt(chrome->DockHits().value(0).center());
    const auto& options = window.Session().Document().envelope.settings.options;
    CHECK(dockIndex == 0);
    CHECK(window.VelvetDock() == dockIndex);
    CHECK(bool(options[4])); // bone panel expanded by the pose dock button

    QTest::mouseClick(chrome, Qt::LeftButton, Qt::NoModifier,
                      chrome->DockHits().value(3).center().toPoint());
    app.processEvents();
    STEP("dock 3 click");
    CHECK(window.VelvetDock() == 3);
    CHECK(bool(options[1]));                         // camera panel expanded
    CHECK(window.Session().Selected().model == 255); // camera mode
    CHECK(chrome->DockActive() == 3);

    QTest::mouseClick(chrome, Qt::LeftButton, Qt::NoModifier,
                      chrome->DockHits().value(2).center().toPoint());
    app.processEvents();
    STEP("dock 2 click");
    CHECK(window.VelvetDock() == 2);
    if (window.Session().Playing())
        window.Session().Pause();

    // ------------------------------------------------ P0-11 path availability
    STEP("render open");
    velvet->OpenRender();
    app.processEvents();
    STEP("render opened");
    auto* sheet = velvet->Render();
    CHECK(sheet->IsOpen());
    window.UpdateVelvetRenderSheet();
    STEP("render sheet updated");
    CHECK(sheet->PathAvailable(0));
    CHECK(sheet->PathAvailable(3) == window.RenderWindow()->RayQuerySupported());
    STEP("render path availability");
    CHECK(sheet->Export().width > 0);
    CHECK(sheet->Export().last >= sheet->Export().first);
    {
        auto info = sheet->Path(3);
        info.available = false;
        info.reason = QStringLiteral("需要硬件 RayQuery（D3D12/Vulkan）");
        sheet->SetPathInfo(3, info);
        const QPointF gpuPoint = sheet->PathCardRect(3).center();
        const int before = sheet->Index();
        QTest::mouseClick(sheet, Qt::LeftButton, Qt::NoModifier, gpuPoint.toPoint());
        CHECK(sheet->Index() == before);
        CHECK(sheet->Export().status.contains(QStringLiteral("不可用")));
    }

    // ------------------------------------------------ P0-9 real sample / N/A
    window.UpdateVelvetStats();
    CHECK(velvet->Hud()->Fps() == -1); // testing mode never presents a frame
    CHECK(velvet->Hud()->Current().vram < 0);
    CHECK(!velvet->Hud()->Current().backend.isEmpty());
    CHECK(sheet->LiveStats().fps == -1);

    // ------------------------------------------------ P0-10 real export
    {
        QTemporaryDir exportDir;
        CHECK(exportDir.isValid());
        const QString frames = exportDir.filePath(QStringLiteral("frames"));
        qt::VelvetExportRequest request;
        request.destination = std::filesystem::u8path(frames.toStdString());
        request.first = 0;
        request.last = 1;
        request.width = 64;
        request.height = 48;
        QString error;
        CHECK(window.StartVelvetExport(request, &error));
        CHECK(window.VelvetExportRunning());
        QElapsedTimer clock;
        clock.start();
        while (window.VelvetExportRunning() && clock.elapsed() < 60000) {
            app.processEvents();
            QThread::msleep(20);
        }
        window.PollVelvetExport();
        CHECK(!window.VelvetExportRunning());
        std::cerr << "export status: " << window.VelvetExportStatus().toStdString() << std::endl;
        CHECK(window.VelvetExportSucceeded());
        CHECK(window.VelvetExportStatus().contains(QStringLiteral("已导出")));
        CHECK(QFileInfo::exists(QDir(frames).filePath(QStringLiteral("sequence.json"))));
        CHECK(QDir(frames).entryList({QStringLiteral("frame_*.png")}).size() == 2);
        CHECK(sheet->Export().status.contains(QStringLiteral("已导出")));

        // The same destination now exists: the failure reason is surfaced.
        QString failed;
        window.PollVelvetExport();
        CHECK(window.StartVelvetExport(request, &failed));
        clock.restart();
        while (window.VelvetExportRunning() && clock.elapsed() < 60000) {
            app.processEvents();
            QThread::msleep(20);
        }
        window.PollVelvetExport();
        CHECK(!window.VelvetExportSucceeded());
        CHECK(window.VelvetExportStatus().contains(QStringLiteral("目标已存在")));
        CHECK(sheet->Export().statusError);
    }

    // ------------------------------------------------ P0-10 follow-up: editable export settings
    {
        auto* range = sheet->findChild<QLineEdit*>(QStringLiteral("velvet.export.range"));
        auto* size = sheet->findChild<QLineEdit*>(QStringLiteral("velvet.export.size"));
        auto* rate = sheet->findChild<QLineEdit*>(QStringLiteral("velvet.export.rate"));
        CHECK(range && size && rate);
        if (range && size && rate) {
            range->setText(QStringLiteral("0-0"));
            size->setText(QStringLiteral("16x16"));
            rate->setText(QStringLiteral("30"));
            QString error;
            CHECK(sheet->ApplyExportEdits(&error));
            CHECK(sheet->Export().last == 0 && sheet->Export().width == 16 &&
                  sheet->Export().height == 16);
            CHECK(sheet->Export().rateNumerator == 30 && sheet->Export().rateDenominator == 1);
            // An editor-side refresh must not overwrite what the user typed.
            window.UpdateVelvetRenderSheet();
            CHECK(sheet->Export().last == 0 && sheet->Export().width == 16);

            const auto before = sheet->Export();
            range->setText(QStringLiteral("50-10"));
            CHECK(!sheet->ApplyExportEdits(&error));
            CHECK(error.contains(QStringLiteral("起始帧")));
            CHECK(sheet->Export().first == before.first && sheet->Export().last == before.last);
            range->setText(QStringLiteral("0-0"));
            size->setText(QStringLiteral("0x16"));
            CHECK(!sheet->ApplyExportEdits(&error));
            CHECK(error.contains(QStringLiteral("分辨率")));
            size->setText(QStringLiteral("16x16"));
            rate->setText(QStringLiteral("0"));
            CHECK(!sheet->ApplyExportEdits(&error));
            CHECK(error.contains(QStringLiteral("帧率")));
            rate->setText(QStringLiteral("30"));
            CHECK(sheet->ApplyExportEdits(&error));

            // Edited values reach the real export through the panel's start button.
            QTemporaryDir editDir;
            CHECK(editDir.isValid());
            const QString target = editDir.filePath(QStringLiteral("edited"));
            sheet->SetDestination(target);
            sheet->onExportStart();
            CHECK(window.VelvetExportRunning());
            QElapsedTimer editClock;
            editClock.start();
            while (window.VelvetExportRunning() && editClock.elapsed() < 60000) {
                app.processEvents();
                QThread::msleep(20);
            }
            window.PollVelvetExport();
            CHECK(window.VelvetExportSucceeded());
            QFile manifest(QDir(target).filePath(QStringLiteral("sequence.json")));
            CHECK(manifest.open(QIODevice::ReadOnly));
            const auto json = QJsonDocument::fromJson(manifest.readAll()).object();
            CHECK(json.value(QStringLiteral("width")).toInt() == 16);
            CHECK(json.value(QStringLiteral("height")).toInt() == 16);
            CHECK(json.value(QStringLiteral("frames")).toInt() == 1);
            CHECK(json.value(QStringLiteral("fps")).toDouble() == 30.0);
        }
    }

    // ------------------------------------------------ P0-2/3/4 tutorial gating
    velvet->ShowEntry();
    velvet->StartCoach(0);
    app.processEvents();
    STEP("coach start");
    CHECK(velvet->CoachActive() && velvet->CoachStep() == 0);
    CHECK(!coach->NextEnabled()); // nothing done yet
    velvet->NextCoach();          // must be ignored
    CHECK(velvet->CoachStep() == 0);
    // The spotlight hole is removed from the overlay window and reaches the viewport.
    const QRectF hole = coach->Hole();
    CHECK(hole.isValid() && !hole.isEmpty());
    CHECK(hole.width() > coach->width() * 0.5);
    CHECK(coach->mask().isEmpty());
    CHECK(!coach->AcceptsPointer(hole.center()));
    CHECK(coach->AcceptsPointer(QPointF(60, coach->height() - 60))); // card/buttons stay clickable

    velvet->NotifyCameraTurned();
    CHECK(velvet->GoalMet(0) && coach->NextEnabled());
    velvet->NotifyCameraTurned(); // repeated gestures are harmless
    velvet->NextCoach();
    app.processEvents();
    STEP("coach done");
    CHECK(velvet->CoachStep() == 1);
    CHECK(!coach->NextEnabled());
    velvet->NextCoach();
    CHECK(velvet->CoachStep() == 1);
    velvet->NotifyCameraTurned(); // wrong step must not satisfy this one
    CHECK(!coach->NextEnabled());
    velvet->NotifyModelSelected(false);
    CHECK(!coach->NextEnabled());
    velvet->NotifyModelSelected(true);
    CHECK(velvet->GoalMet(1) && coach->NextEnabled());
    velvet->NextCoach();
    app.processEvents();
    CHECK(velvet->CoachStep() == 2);
    CHECK(!coach->NextEnabled());
    velvet->NotifyBoneDragged();
    CHECK(velvet->GoalMet(2) && coach->NextEnabled());
    velvet->NextCoach();
    app.processEvents();
    CHECK(!velvet->CoachActive());

    // ------------------------------------------------ P0-5 firstRun persistence
    {
        QString diagnostic;
        const auto saved = store.Load(diagnostic);
        CHECK(saved.firstRunSeen);
    }
    // A second takeover goes straight to the stage.
    window.DisableVelvetUi();
    app.processEvents();
    window.EnableVelvetUi();
    app.processEvents();
    CHECK(window.VelvetActive());
    CHECK(!window.VelvetUi()->Start()->isVisible());

    // ------------------------------------------------ P0-15 command palette
    {
        QAction saveAction(QStringLiteral("保存工程"));
        saveAction.setShortcut(QKeySequence::Save);
        QAction renderAction(QStringLiteral("渲染路径 · Ray-MMD"));
        std::vector<QAction*> actions{&saveAction, &renderAction};
        qt::CommandPalette palette(&window, actions);
        CHECK(palette.EntryCount() == 2);
        CHECK(palette.VisibleCount() == 2);
        palette.SetFilter(QStringLiteral("渲染"));
        CHECK(palette.VisibleCount() == 1);
        CHECK(palette.VisibleTexts().value(0).contains(QStringLiteral("Ray-MMD")));
        // Match the shortcut as the palette displays it: "Ctrl+S" on Windows/Linux
        // but the command (⌘) symbol on macOS.
        palette.SetFilter(QKeySequence(QKeySequence::Save).toString(QKeySequence::NativeText));
        CHECK(palette.VisibleCount() == 1);
        palette.ActivateVisible(0);
        CHECK(palette.Chosen() == &saveAction);
        palette.SetFilter(QStringLiteral("不存在的命令"));
        CHECK(palette.VisibleCount() == 0);
    }

    // ------------------------------------------------ P0-17 classic restore
    auto* container = window.findChild<QWidget*>(QStringLiteral("editor.viewportContainer"));
    CHECK(container != nullptr);
    velvet = window.VelvetUi();
    CHECK(velvet != nullptr);
    CHECK(container && velvet && container->parentWidget() == velvet);
    window.DisableVelvetUi();
    app.processEvents();
    CHECK(!window.VelvetActive());
    CHECK(window.minimumWidth() == 640 && window.minimumHeight() == 480);
    CHECK(window.menuBar()->isVisible());
    CHECK(window.centralWidget() && window.centralWidget()->isVisible());
    container = window.findChild<QWidget*>(QStringLiteral("editor.viewportContainer"));
    CHECK(container && container->parentWidget() == window.centralWidget());
    CHECK(window.RenderWindow() && window.RenderWindow()->width() > 100);

    // Re-entering must be idempotent, not stacked.
    window.EnableVelvetUi();
    auto* first = window.VelvetUi();
    window.EnableVelvetUi();
    CHECK(window.VelvetUi() == first);

    // ------------------------------------------------ P0-16 drop routing
    if (argc >= 3 && first) {
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(QString::fromLocal8Bit(argv[2]))});
        QDragEnterEvent enter(QPoint(120, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                              Qt::NoModifier);
        QApplication::sendEvent(first, &enter);
        CHECK(enter.isAccepted());
        QDropEvent drop(QPointF(120, 120), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(first, &drop);
        CHECK(drop.isAccepted());
        CHECK(window.Session().Document().models.size() == 1);
    }

    // ------------------------------------------------ render path UI sync
    {
        auto* sheet = window.VelvetUi() ? window.VelvetUi()->Render() : nullptr;
        CHECK(sheet != nullptr);
        QAction* legacyAction = window.findChild<QAction*>("menu.renderpath.legacy");
        QAction* rayAction = window.findChild<QAction*>("menu.renderpath.ray");
        CHECK(legacyAction && rayAction);
        window.SelectRenderPath(SceneRenderPath::Legacy, false);
        app.processEvents();
        CHECK(window.Session().DisplayOptions().renderPath == SceneRenderPath::Legacy);
        CHECK(legacyAction && legacyAction->isChecked() && rayAction && !rayAction->isChecked());
        CHECK(sheet && sheet->RequestedIndex() == int(SceneRenderPath::Legacy));

        // Wireframe forces Ray-MMD to fall back; the UI must show the request,
        // the effective path and the reason as three distinct facts.
        window.Session().SetWireframe(true);
        window.SelectRenderPath(SceneRenderPath::RayDefault, false);
        std::string reason;
        CHECK(window.RenderWindow()->PrepareFrame(64, 48, reason));
        app.processEvents();
        window.UpdateVelvetRenderSheet();
        window.UpdateVelvetStats();
        const auto& state = window.RenderWindow()->CurrentPathState();
        CHECK(state.prepared);
        CHECK(state.requested == SceneRenderPath::RayDefault);
        CHECK(state.active == SceneRenderPath::Legacy);
        CHECK(state.fallbackReason == "wireframe");
        CHECK(rayAction && rayAction->isChecked() && legacyAction && !legacyAction->isChecked());
        CHECK(sheet && sheet->RequestedIndex() == int(SceneRenderPath::RayDefault));
        CHECK(sheet && sheet->ActualIndex() == int(SceneRenderPath::Legacy));
        CHECK(sheet && sheet->PathFallback());
        CHECK(sheet && sheet->FallbackReason().contains(QStringLiteral("线框")));
        CHECK(window.VelvetUi()->Hud()->Current().path.contains(QStringLiteral("MMD 固定管线")));
        CHECK(window.VelvetUi()->Hud()->Current().fallbackReason.contains(QStringLiteral("线框")));
        CHECK(window.RequestedRenderPath() == SceneRenderPath::RayDefault);
        CHECK(window.EffectiveRenderPath() == SceneRenderPath::Legacy);
        // editor.json persists the user's request, never the fallback path.
        window.SelectRenderPath(SceneRenderPath::RayDefault, true);
        QString diagnostic;
        CHECK(store.Load(diagnostic).renderPath == int(SceneRenderPath::RayDefault));
        CHECK(window.EffectiveRenderPath() == SceneRenderPath::Legacy);

        window.Session().SetWireframe(false);
        window.SelectRenderPath(SceneRenderPath::Legacy, false);
        CHECK(window.RenderWindow()->PrepareFrame(64, 48, reason));
        app.processEvents();
        window.UpdateVelvetRenderSheet();
        window.UpdateVelvetStats();
        CHECK(sheet && !sheet->PathFallback());
        CHECK(window.VelvetUi()->Hud()->Current().fallbackReason.isEmpty());
        CHECK(window.RequestedRenderPath() == SceneRenderPath::Legacy);
        CHECK(window.EffectiveRenderPath() == SceneRenderPath::Legacy);

        // MDS_RENDER_PATH overrides the resolved request: menus and the sheet
        // highlight the path the renderer will actually use.
        qputenv("MDS_RENDER_PATH", "legacy");
        window.SelectRenderPath(SceneRenderPath::RayDefault, false);
        CHECK(window.RenderWindow()->PrepareFrame(64, 48, reason));
        app.processEvents();
        window.SelectRenderPath(SceneRenderPath::RayDefault, false);
        CHECK(window.RequestedRenderPath() == SceneRenderPath::Legacy);
        CHECK(window.EffectiveRenderPath() == SceneRenderPath::Legacy);
        CHECK(window.Session().DisplayOptions().renderPath == SceneRenderPath::RayDefault);
        CHECK(legacyAction && legacyAction->isChecked());
        CHECK(sheet && sheet->RequestedIndex() == int(SceneRenderPath::Legacy));
        qunsetenv("MDS_RENDER_PATH");
        window.SelectRenderPath(SceneRenderPath::RayDefault, false);
    }

    // ------------------------------------------------ local PMM import
    {
        CHECK(qt::EditorWindow::LocalImportFilter().contains(QStringLiteral("*.pmm")));
        CHECK(qt::EditorWindow::LocalImportFilter().contains(QStringLiteral("*.pmx")));
        QTemporaryDir temp;
        CHECK(temp.isValid());
        const QString pmm = temp.filePath(QStringLiteral("local-import.pmm"));
        // The dropped PMX above is in the scene; save it as a real PMM fixture.
        CHECK(window.Save(mikudancestudio::qt::Path(pmm)));
        qt::EditorSettingsStore secondStore(
            QDir(temp.path()).filePath(QStringLiteral("second.json")));
        qt::EditorWindow second(std::filesystem::absolute(argv[1]), true, nullptr,
                                std::optional<qt::EditorSettingsStore>(secondStore));
        // Before the first prepared frame the resolved request (environment
        // override included) is still reported to menus and the sheet.
        qputenv("MDS_RENDER_PATH", "legacy");
        CHECK(second.RequestedRenderPath() == SceneRenderPath::Legacy);
        CHECK(second.EffectiveRenderPath() == SceneRenderPath::Legacy);
        qunsetenv("MDS_RENDER_PATH");
        second.EnableVelvetUi();
        second.show();
        app.processEvents();
        CHECK(second.width() * 9 == second.height() * 16);
        QString importError;
        CHECK(second.ImportLocalPath(pmm, &importError));
        CHECK(second.Session().Path() == qt::Path(pmm));
        CHECK(!second.Session().Document().models.empty());
        CHECK(second.VelvetUi() && !second.VelvetUi()->Start()->isVisible());
        QString bad;
        CHECK(!second.ImportLocalPath(temp.filePath(QStringLiteral("notes.txt")), &bad));
        CHECK(bad.contains(QStringLiteral("不支持")));
        second.DisableVelvetUi();
        CHECK(second.minimumWidth() == 640 && second.minimumHeight() == 480);
    }

    // ------------------------------------------------ ui.mode persistence (P0-7 follow-up)
    {
        QString diagnostic;
        CHECK(window.UiMode() == QStringLiteral("velvet"));
        CHECK(store.Load(diagnostic).uiMode == QStringLiteral("velvet"));
        window.DisableVelvetUi();
        app.processEvents();
        CHECK(window.UiMode() == QStringLiteral("classic"));
        CHECK(store.Load(diagnostic).uiMode == QStringLiteral("classic"));

        // An explicit --ui outranks the stored mode.
        window.ApplyStartupUiMode(true, QStringLiteral("velvet"));
        CHECK(window.VelvetActive());
        CHECK(window.UiMode() == QStringLiteral("velvet"));
        window.DisableVelvetUi();
        app.processEvents();
        window.ApplyStartupUiMode(true, QStringLiteral("classic"));
        CHECK(!window.VelvetActive() && window.UiMode() == QStringLiteral("classic"));
        CHECK(store.Load(diagnostic).uiMode == QStringLiteral("classic"));

        // Without --ui, a saved velvet mode is restored at startup.
        auto saved = store.Load(diagnostic);
        saved.uiMode = QStringLiteral("velvet");
        CHECK(store.Save(saved, diagnostic));
        qt::EditorWindow second(std::filesystem::absolute(argv[1]), true, nullptr, store);
        CHECK(second.UiMode() == QStringLiteral("velvet"));
        second.ApplyStartupUiMode(false, QString());
        CHECK(second.VelvetActive());
        second.DisableVelvetUi();
        app.processEvents();
        CHECK(second.UiMode() == QStringLiteral("classic"));
        CHECK(store.Load(diagnostic).uiMode == QStringLiteral("classic"));
    }

    // ------------------------------------------------ close releases promoted overlays
    {
        // The stage chrome / HUD / coach are promoted to parentless tool
        // windows. Closing the editor must hide them so QApplication can emit
        // lastWindowClosed and the event loop can finish; otherwise the
        // process stays alive with visible overlay windows.
        window.EnableVelvetUi();
        window.show();
        window.VelvetUi()->ShowStage();
        app.processEvents();
        auto* velvet = window.VelvetUi();
        CHECK(velvet && velvet->OverlaysTopLevel());
        CHECK(velvet->Chrome()->isVisible() || velvet->Hud()->isVisible());
        window.close();
        app.processEvents();
        CHECK(!window.isVisible());
        CHECK(!velvet->Chrome()->isVisible());
        CHECK(!velvet->Hud()->isVisible());
        CHECK(!velvet->Coach()->isVisible());
    }

    std::cout << "qt_velvet_mode failures=" << failures << '\n';
    return failures ? 1 : 0;
}
