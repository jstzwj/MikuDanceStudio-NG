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
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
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
#include <algorithm>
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

// ENTRY_SPEC v3.0 temporary hero (round2 hero-v3, eyeY = 0.29): wide and 4:3
// fit slots are anchored on the eye line at 38vh (top = 38vh - 0.29H);
// H = min(108vh, (copyLeft + 3vw - 24px) / 0.8), W = 0.8H, left = -3vw.
// Copy-column left fractions follow ENTRY_SPEC §2 (21:9 54%, 18:9 55%,
// <=1080 53%, <=1280 55%, else 58%). Narrow (w <= 900) shows the whole 4:5
// frame on top: W = min(64vw, 44.8vh), centred, top 72.
constexpr qreal kHeroEyeY = 0.29;
qreal ExpectedCopyLeft(qreal w, qreal h) {
    const qreal aspect = h > 0 ? w / h : 1.8;
    if (aspect >= 21.0 / 9.0 - 0.01)
        return w * 0.54;
    if (aspect >= 17.0 / 9.0 - 0.01)
        return w * 0.55;
    if (w <= 1080.0)
        return w * 0.53;
    if (w <= 1280.0)
        return w * 0.55;
    return w * 0.58;
}
QRectF ExpectedWideHero(qreal w, qreal h) {
    const qreal copyLeft = ExpectedCopyLeft(w, h);
    const qreal fitH = (copyLeft + w * 0.03 - 24.0) / 0.8;
    const qreal heroH = std::min(h * 1.08, fitH);
    return QRectF(-w * 0.03, h * 0.38 - kHeroEyeY * heroH, heroH * 0.8, heroH);
}
QRectF ExpectedNarrowHero(qreal w, qreal h) {
    const qreal heroW = std::min(w * 0.64, h * 0.448);
    const qreal heroH = heroW / 0.8;
    return QRectF((w - heroW) / 2.0, 72.0, heroW, heroH);
}
bool NearRect(const QRectF& a, const QRectF& b, qreal tol = 0.75) {
    return qAbs(a.left() - b.left()) < tol && qAbs(a.top() - b.top()) < tol &&
           qAbs(a.width() - b.width()) < tol && qAbs(a.height() - b.height()) < tol;
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    STEP("start");
    // W-332 (Chief W307): Android first launch defaults to Velvet; the desktop
    // stays classic; an explicitly saved classic is preserved; a missing or
    // invalid saved uiMode falls back to the platform default.
    {
        using namespace qt;
        CHECK(DefaultUiModeForPlatform(true) == QStringLiteral("velvet"));
        CHECK(DefaultUiModeForPlatform(false) == QStringLiteral("classic"));
        CHECK(EditorSettings{}.uiMode == QStringLiteral("classic")); // desktop test host
        QTemporaryDir uiModeDir;
        CHECK(uiModeDir.isValid());
        const QString file = QDir(uiModeDir.path()).filePath(QStringLiteral("editor.json"));
        EditorSettingsStore modeStore(file);
        QString diagnostic;
        {
            EditorSettings saved;
            saved.uiMode = QStringLiteral("classic");
            CHECK(modeStore.Save(saved, diagnostic));
        }
        CHECK(modeStore.Load(diagnostic).uiMode == QStringLiteral("classic"));
        {
            QFile json(file);
            CHECK(json.open(QIODevice::WriteOnly));
            json.write("{\"uiMode\":\"bogus\"}");
        }
        CHECK(modeStore.Load(diagnostic).uiMode == QStringLiteral("classic"));
        {
            QFile json(file);
            CHECK(json.open(QIODevice::WriteOnly));
            json.write("{\"firstRunSeen\":false}");
        }
        CHECK(modeStore.Load(diagnostic).uiMode == QStringLiteral("classic"));
        EditorSettingsStore missingStore(
            QDir(uiModeDir.path()).filePath(QStringLiteral("missing.json")));
        CHECK(missingStore.Load(diagnostic).uiMode == QStringLiteral("classic"));
    }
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
    // W-388 / W-358: the classic NG application menu's first entry switches to
    // the Velvet stage directly (never the entry picker) and persists uiMode.
    {
        QAction* switchToVelvet = window.findChild<QAction*>(QStringLiteral("ng.switchToVelvet"));
        CHECK(switchToVelvet != nullptr);
        QMenu* appMenu = window.findChild<QMenu*>(QStringLiteral("menu.application"));
        CHECK(appMenu != nullptr);
        if (switchToVelvet) {
            CHECK(switchToVelvet->text() == QStringLiteral("切换到新界面（Velvet）"));
            CHECK(switchToVelvet->menuRole() == QAction::NoRole);
            if (appMenu)
                CHECK(!appMenu->actions().isEmpty() &&
                      appMenu->actions().first() == switchToVelvet);
        }
    }
    // The switch itself always lands on the Velvet stage and persists uiMode.
    {
        const QString switchPath =
            QDir(directory.path()).filePath(QStringLiteral("switch-settings.json"));
        qt::EditorSettingsStore switchStore(switchPath);
        qt::EditorWindow classicSwitch(std::filesystem::absolute(argv[1]), true, nullptr,
                                       std::optional<qt::EditorSettingsStore>(switchStore));
        classicSwitch.resize(1600, 1000);
        classicSwitch.show();
        app.processEvents();
        CHECK(!classicSwitch.VelvetActive());
        QAction* switchToVelvet =
            classicSwitch.findChild<QAction*>(QStringLiteral("ng.switchToVelvet"));
        CHECK(switchToVelvet != nullptr);
        if (switchToVelvet) {
            switchToVelvet->trigger();
            app.processEvents();
            CHECK(classicSwitch.VelvetActive());
            CHECK(classicSwitch.VelvetUi() && !classicSwitch.VelvetUi()->Start()->isVisible());
            QString switchDiagnostic;
            CHECK(switchStore.Load(switchDiagnostic).uiMode == QStringLiteral("velvet"));
            classicSwitch.DisableVelvetUi();
            app.processEvents();
            CHECK(!classicSwitch.VelvetActive());
        }
    }
    // W-403: the command palette has a visible, accessible close button, and
    // Esc closes it without executing any command.
    {
        qt::CommandPalette palette(nullptr, std::vector<QAction*>{});
        palette.show();
        app.processEvents();
        CHECK(palette.isVisible());
        QPushButton* close = palette.CloseButton();
        CHECK(close != nullptr);
        if (close) {
            CHECK(close->accessibleName() == QStringLiteral("关闭命令面板"));
            CHECK(close->objectName() == QStringLiteral("commandPalette.close"));
            CHECK(close->width() >= 44 && close->height() >= 44);
            CHECK(close->isVisible());
            QTest::mouseClick(close, Qt::LeftButton);
            app.processEvents();
            CHECK(!palette.isVisible());
            CHECK(palette.Chosen() == nullptr);
        }
        palette.show();
        app.processEvents();
        QTest::keyClick(&palette, Qt::Key_Escape);
        app.processEvents();
        CHECK(!palette.isVisible());
    }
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
    // U-2 (W-281): the Velvet window never shows the light system surface on
    // first frame / resize; the palette is Velvet-only (classic restores it).
    CHECK(window.autoFillBackground());
    CHECK(window.palette().color(QPalette::Window) == qt::velvet::tokens::Ink());
    CHECK(velvet->Start()->isVisible()); // first run shows the entry screen
    CHECK(!velvet->Start()->ResumeAvailable());
    CHECK(window.windowTitle().contains(QStringLiteral("Velvet")));
    // Temporary hero (round2 hero-v3, eyeY = 0.29; W-558/W561, ENTRY_SPEC
    // v3.0) ships in res/assets/entry and is loaded by the real editor startup:
    // 1600x900 wide slot H = min(108vh, (copyLeft + 3vw - 24px) / 0.8),
    // W = 0.8H, left -3vw, eye line at 38vh (top = 38vh - 0.29H), 24px gap
    // before the copy column.
    CHECK(velvet->HeroAvailable());
    {
        auto* heroStart = velvet->Start();
        const QSize size = heroStart->size();
        const QRectF hero = heroStart->HeroRect();
        const QRectF expected = ExpectedWideHero(size.width(), size.height());
        const qreal eyeLine = hero.top() + kHeroEyeY * hero.height();
        const qreal copyLeft = ExpectedCopyLeft(size.width(), size.height());
        CHECK(NearRect(hero, expected));
        CHECK(qAbs(hero.width() / hero.height() - 0.8) < 0.01);
        CHECK(hero.left() < 0);
        CHECK(qAbs(eyeLine - size.height() * 0.38) < size.height() * 0.02);
        CHECK(hero.right() <= copyLeft - 24.0 + 0.75);
        CHECK(heroStart->PrimaryRect().left() >= copyLeft - 0.75);
        CHECK(hero.right() < heroStart->PrimaryRect().left());
        std::cerr << "hero " << size.width() << "x" << size.height() << " rect=" << hero.left()
                  << "," << hero.top() << " " << hero.width() << "x" << hero.height()
                  << " eye=" << eyeLine << " copyLeft=" << copyLeft << "\n";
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
                              {{1280, 800}, false},  {{1024, 768}, false},  {{1180, 820}, false},
                              {{1600, 900}, true},   {{1280, 720}, true},   {{1280, 800}, true}};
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
            } else {
                CHECK(page.contains(screen.RecentRect()));
                CHECK(page.contains(screen.NewProjectRect()));
                CHECK(screen.TitleText() == QStringLiteral("回到你的舞台"));
                CHECK(screen.PrimaryLabel().contains(QStringLiteral("demo_project.pmm")));
            }
            // ENTRY_SPEC v3.0 temporary hero (eyeY = 0.29): wide (16:9/16:10/
            // 18:9/21:9/minimum) and 4:3 fit (1024x768/1180x820) share the
            // eye-anchored slot; the eye line is 38vh +/- 2vh; the 4:5 frame
            // stays >=24px before the copy column (4:3 fit lands exactly on 24).
            {
                const QRectF hero = screen.HeroRect();
                const QRectF expected = ExpectedWideHero(c.size.width(), c.size.height());
                const qreal eyeLine = hero.top() + kHeroEyeY * hero.height();
                const qreal copyLeft = ExpectedCopyLeft(c.size.width(), c.size.height());
                CHECK(NearRect(hero, expected));
                CHECK(qAbs(hero.width() / hero.height() - 0.8) < 0.01);
                CHECK(qAbs(hero.left() + c.size.width() * 0.03) < 0.75);
                CHECK(eyeLine >= c.size.height() * 0.36 && eyeLine <= c.size.height() * 0.40);
                CHECK(hero.right() <= copyLeft - 24.0 + 0.75);
                CHECK(!hero.intersects(screen.PrimaryRect()));
                CHECK(!hero.intersects(screen.OpenProjectRect()) &&
                      !hero.intersects(screen.RememberRect()));
                if (!c.resume) {
                    CHECK(screen.StageCardRect().left() + 0.75 >= hero.right() + 24.0);
                    CHECK(!hero.intersects(screen.StageCardRect()) &&
                          !hero.intersects(screen.ClassicCardRect()));
                } else {
                    CHECK(!hero.intersects(screen.RecentRect()) &&
                          !hero.intersects(screen.NewProjectRect()));
                }
                std::cerr << "entry " << c.size.width() << "x" << c.size.height()
                          << (c.resume ? " resume" : " first") << " hero=" << hero.left() << ","
                          << hero.top() << " " << hero.width() << "x" << hero.height()
                          << " eye=" << eyeLine << " copyLeft=" << copyLeft << "\n";
            }
            for (const QString& text : screen.VisibleTexts()) {
                CHECK(!text.contains(QStringLiteral("18+")) &&
                      !text.contains(QStringLiteral("成人")) &&
                      !text.contains(QStringLiteral("成年")) &&
                      !text.contains(QStringLiteral("年龄")));
            }
        }
        // Narrow (w <= 900): whole 4:5 hero frame on top (min(64vw, 44.8vh)),
        // centred at y=72, never cover-cropped. The hero frame itself is gated.
        // The narrow copy column is still the deferred/old form and can
        // overlap the new hero at narrow sizes; per W-558 / product scope
        // narrow and portrait are observation-only for 0.0.10 (0.0.10 supports
        // landscape >= 1280x800; D-2 / W-15 M2 is 0.0.11), so overlaps and
        // "copy below hero" are printed as observations, not gated here (they
        // are reported to 项管 as narrow未达).
        int narrowOverlapCases = 0;
        int narrowBelowCases = 0;
        for (const QSize& size : {QSize(900, 800), QSize(820, 1180), QSize(837, 1280)}) {
            for (bool resume : {false, true}) {
                screen.resize(size);
                screen.SetResumeAvailable(resume,
                                          resume ? QStringLiteral("demo_project.pmm") : QString());
                QApplication::processEvents();
                const QRectF page(0, 0, size.width(), size.height());
                const QRectF hero = screen.HeroRect();
                CHECK(NearRect(hero, ExpectedNarrowHero(size.width(), size.height())));
                CHECK(qAbs(hero.width() / hero.height() - 0.8) < 0.01);
                CHECK(page.contains(hero));
                CHECK(hero.top() >= 72.0 - 0.75);
                CHECK(screen.PrimaryRect().height() >= 44);
                if (!resume)
                    CHECK(screen.RememberRect().height() >= 44);
                CHECK(page.contains(screen.PrimaryRect()));
                const bool overlap = hero.intersects(screen.OpenProjectRect()) ||
                                     hero.intersects(screen.StageCardRect()) ||
                                     hero.intersects(screen.ClassicCardRect()) ||
                                     hero.intersects(screen.PrimaryRect()) ||
                                     hero.intersects(screen.SecondaryRect()) ||
                                     hero.intersects(screen.RememberRect());
                const bool below = hero.bottom() + 12.0 <= screen.PrimaryRect().top() + 0.75;
                if (overlap)
                    ++narrowOverlapCases;
                if (below)
                    ++narrowBelowCases;
                std::cerr << "narrow " << size.width() << "x" << size.height()
                          << (resume ? " resume" : " first") << " hero=" << hero.left() << ","
                          << hero.top() << " " << hero.width() << "x" << hero.height()
                          << " heroBottom=" << hero.bottom()
                          << " openTop=" << screen.OpenProjectRect().top()
                          << " primaryTop=" << screen.PrimaryRect().top()
                          << " rememberTop=" << screen.RememberRect().top()
                          << " overlapsHero=" << (overlap ? "yes" : "no")
                          << " ctaBelowHero=" << (below ? "yes" : "no") << "\n";
            }
        }
        std::cerr << "narrow observation: overlapsHero=" << narrowOverlapCases
                  << "/6 ctaBelowHero=" << narrowBelowCases
                  << "/6 (known-unfixed narrow overlap; 0.0.10 does not support narrow sizes; "
                     "D-2 / W-15 M2 0.0.11)\n";
        // 1024x1366 portrait: ENTRY_SPEC §2 puts it in the stacked branch
        // (width < height), while the current Qt layout still takes the wide
        // branch (only w <= 900 is narrow). 0.0.10 supports landscape
        // >=1280x800 only, so this is recorded as an observation, not gated.
        screen.resize(1024, 1366);
        screen.SetResumeAvailable(false, {});
        QApplication::processEvents();
        std::cerr << "portrait 1024x1366 observation: hero=" << screen.HeroRect().left() << ","
                  << screen.HeroRect().top() << " " << screen.HeroRect().width() << "x"
                  << screen.HeroRect().height() << " copyLeft=" << ExpectedCopyLeft(1024, 1366)
                  << " (spec: stacked; current: wide two-column)\n";
        screen.resize(900, 800);
        screen.SetResumeAvailable(false, {});
        QApplication::processEvents();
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

    // W-15 M1 T3 (TABLET_SPEC v1.2 §6.1): entry dual-tier hit targets. The hit
    // layer grows to >=44 (primary >=48) in the touch tier and keeps >=32 in
    // the pointer tier without touching painted/button geometry. Narrow or
    // portrait windows are touch-first; real input switches the tier.
    {
        using namespace qt::velvet;
        StartScreen hit;
        int opens = 0, continues = 0, news = 0, tutorials = 0;
        hit.onOpenProject = [&opens] { ++opens; };
        hit.onContinue = [&continues] { ++continues; };
        hit.onNewProject = [&news] { ++news; };
        hit.onTutorial = [&tutorials] { ++tutorials; };
        hit.show();
        const auto visualOf = [&hit](const QString& id) -> QRectF {
            if (id == QStringLiteral("open") || id == QStringLiteral("openProject"))
                return hit.OpenProjectRect();
            if (id == QStringLiteral("stage"))
                return hit.StageCardRect();
            if (id == QStringLiteral("classic"))
                return hit.ClassicCardRect();
            if (id == QStringLiteral("primary"))
                return hit.PrimaryRect();
            if (id == QStringLiteral("remember"))
                return hit.RememberRect();
            if (id == QStringLiteral("recent"))
                return hit.RecentRect();
            if (id == QStringLiteral("new"))
                return hit.NewProjectRect();
            return hit.TutorialRect();
        };
        const auto audit = [&hit, &visualOf](int w, int h, bool resume, bool touchInput) {
            hit.resize(w, h);
            hit.SetResumeAvailable(resume, resume ? QStringLiteral("demo_project.pmm") : QString{});
            hit.SetLastInputTouch(touchInput);
            QApplication::processEvents();
            const bool narrow = w <= 900 || w < h;
            const HitTier tier = hit.EffectiveHitTier();
            CHECK(tier == ((narrow || touchInput) ? HitTier::Touch : HitTier::Pointer));
            const qreal minH = tier == HitTier::Touch ? 44.0 : 32.0;
            const QStringList items =
                resume ? QStringList{QStringLiteral("primary"), QStringLiteral("recent"),
                                     QStringLiteral("new"), QStringLiteral("openProject"),
                                     QStringLiteral("tutorial")}
                       : QStringList{QStringLiteral("open"), QStringLiteral("stage"),
                                     QStringLiteral("classic"), QStringLiteral("primary"),
                                     QStringLiteral("remember")};
            QVector<QRectF> rects;
            for (const QString& id : items) {
                const QRectF r = hit.HitRect(id);
                const qreal wanted =
                    (id == QStringLiteral("primary") && tier == HitTier::Touch) ? 48.0 : minH;
                CHECK(r.isValid());
                CHECK(r.height() >= wanted - 0.01);
                CHECK(r.width() >= minH - 0.01);
                CHECK(r.left() >= -0.01 && r.top() >= -0.01 && r.right() <= w + 0.01 &&
                      r.bottom() <= h + 0.01);
                // The visual extent stays inside the hit rectangle: the extra
                // region is pure hit expansion, never a repaint.
                const QRectF visual = visualOf(id);
                CHECK(visual.isValid());
                CHECK(r.left() <= visual.left() + 0.51);
                CHECK(r.right() >= visual.right() - 0.51);
                CHECK(r.top() <= visual.top() + 0.51);
                CHECK(r.bottom() >= visual.bottom() - 0.51);
                rects << r;
            }
            for (int i = 0; i < rects.size(); ++i) {
                for (int j = i + 1; j < rects.size(); ++j) {
                    const QRectF& a = rects[i];
                    const QRectF& b = rects[j];
                    const qreal dx =
                        std::max<qreal>({a.left() - b.right(), b.left() - a.right(), 0.0});
                    const qreal dy =
                        std::max<qreal>({a.top() - b.bottom(), b.top() - a.bottom(), 0.0});
                    CHECK(!a.intersects(b));
                    if (tier == HitTier::Touch)
                        CHECK(std::max(dx, dy) >= 8.0 - 0.01);
                }
            }
        };
        audit(1600, 900, false, false);
        audit(1600, 900, false, true);
        audit(1600, 900, true, false);
        audit(1600, 900, true, true);
        audit(1280, 720, false, true);
        audit(1024, 576, false, true);
        audit(1024, 576, true, true);
        audit(1024, 768, false, true);
        audit(820, 1180, false, false);  // narrow: touch tier forced
        audit(1024, 1366, false, false); // portrait: touch tier forced

        // Pointer -> touch -> pointer: hit geometry changes, visuals and focus
        // state do not.
        hit.resize(1600, 900);
        hit.SetResumeAvailable(true, QStringLiteral("demo_project.pmm"));
        QApplication::processEvents();
        hit.SetLastInputTouch(false);
        const QRectF primaryVisual = hit.PrimaryRect();
        const QRectF tutorialVisual = hit.TutorialRect();
        const QRectF pointerTutorial = hit.HitRect(QStringLiteral("tutorial"));
        const QRectF pointerPrimary = hit.HitRect(QStringLiteral("primary"));
        CHECK(pointerTutorial == tutorialVisual);
        CHECK(pointerPrimary == primaryVisual);
        CHECK(pointerPrimary.height() < 48.0);
        hit.setFocus();
        QTest::keyClick(&hit, Qt::Key_Tab);
        const QString focusedBefore = hit.FocusedItem();
        CHECK(!focusedBefore.isEmpty());
        hit.SetLastInputTouch(true);
        CHECK(hit.EffectiveHitTier() == HitTier::Touch);
        CHECK(hit.PrimaryRect() == primaryVisual && hit.TutorialRect() == tutorialVisual);
        CHECK(hit.FocusedItem() == focusedBefore);
        const QRectF touchTutorial = hit.HitRect(QStringLiteral("tutorial"));
        const QRectF touchPrimary = hit.HitRect(QStringLiteral("primary"));
        CHECK(touchTutorial.height() >= 44.0 && touchPrimary.height() >= 48.0);
        CHECK(touchTutorial != pointerTutorial);
        hit.SetLastInputTouch(false);
        CHECK(hit.HitRect(QStringLiteral("tutorial")) == pointerTutorial);

        // Touch-tier boundary activation: centre and all four hit-rect corners
        // fire; a point 2px outside the hit rectangle does not. A real mouse
        // press is pointer evidence for the NEXT input, not for itself.
        hit.SetLastInputTouch(true);
        QApplication::processEvents();
        const auto clickTouch = [&hit](const QPointF& point) {
            hit.SetLastInputTouch(true);
            QTest::mouseClick(&hit, Qt::LeftButton, Qt::NoModifier, point.toPoint());
            QApplication::processEvents();
            hit.SetLastInputTouch(true);
        };
        const QStringList resumeItems{QStringLiteral("primary"), QStringLiteral("recent"),
                                      QStringLiteral("new"), QStringLiteral("openProject"),
                                      QStringLiteral("tutorial")};
        const auto expectedDelta = [&](const QString& id, int opensBefore, int continuesBefore,
                                       int newsBefore, int tutorialsBefore) {
            if (id == QStringLiteral("primary") || id == QStringLiteral("recent"))
                return continues == continuesBefore + 1 && opens == opensBefore &&
                       news == newsBefore && tutorials == tutorialsBefore;
            if (id == QStringLiteral("new"))
                return news == newsBefore + 1 && opens == opensBefore &&
                       continues == continuesBefore && tutorials == tutorialsBefore;
            if (id == QStringLiteral("openProject"))
                return opens == opensBefore + 1 && continues == continuesBefore &&
                       news == newsBefore && tutorials == tutorialsBefore;
            return tutorials == tutorialsBefore + 1 && opens == opensBefore &&
                   continues == continuesBefore && news == newsBefore;
        };
        for (const QString& id : resumeItems) {
            const QRectF r = hit.HitRect(id);
            CHECK(r.height() >= (id == QStringLiteral("primary") ? 48.0 : 44.0) - 0.01);
            const QPointF points[] = {
                r.center(),
                QPointF(r.left() + 1.0, r.top() + 1.0),
                QPointF(r.right() - 1.0, r.top() + 1.0),
                QPointF(r.left() + 1.0, r.bottom() - 1.0),
                QPointF(r.right() - 1.0, r.bottom() - 1.0),
            };
            for (const QPointF& point : points) {
                const int o = opens, c = continues, n = news, t = tutorials;
                clickTouch(point);
                CHECK(expectedDelta(id, o, c, n, t));
            }
        }
        // 2px outside the hit rectangles: no activation.
        {
            const QRectF t = hit.HitRect(QStringLiteral("tutorial"));
            const int before = tutorials;
            hit.SetLastInputTouch(true);
            QTest::mouseClick(&hit, Qt::LeftButton, Qt::NoModifier,
                              QPointF(t.center().x(), t.bottom() + 2.5).toPoint());
            QApplication::processEvents();
            CHECK(tutorials == before);
            const QRectF p = hit.HitRect(QStringLiteral("primary"));
            const int continuesBefore = continues;
            hit.SetLastInputTouch(true);
            QTest::mouseClick(&hit, Qt::LeftButton, Qt::NoModifier,
                              QPointF(p.center().x(), p.top() - 2.5).toPoint());
            QApplication::processEvents();
            CHECK(continues == continuesBefore);
        }
        // Real mouse/keyboard switch back to the pointer tier: the old touch
        // expansion ring is no longer a hit target, the button centre still is.
        {
            hit.SetLastInputTouch(true);
            const QRectF t = hit.HitRect(QStringLiteral("tutorial"));
            CHECK(t.height() >= 44.0);
            const int before = tutorials;
            QTest::mouseClick(&hit, Qt::LeftButton, Qt::NoModifier,
                              QPointF(t.center().x(), t.top() + 1.0).toPoint());
            QApplication::processEvents();
            CHECK(tutorials == before + 1); // this press still used the touch tier
            CHECK(hit.EffectiveHitTier() == HitTier::Pointer);
            const QRectF pTutorial = hit.HitRect(QStringLiteral("tutorial"));
            CHECK(pTutorial == tutorialVisual);
            // Pointer tier: the same ring point is outside the hit rectangle.
            hit.SetLastInputTouch(false);
            const int mid = tutorials;
            QTest::mouseClick(&hit, Qt::LeftButton, Qt::NoModifier,
                              QPointF(t.center().x(), t.top() + 1.0).toPoint());
            QApplication::processEvents();
            CHECK(tutorials == mid);
            // Keyboard input is pointer evidence too.
            hit.SetLastInputTouch(true);
            QTest::keyClick(&hit, Qt::Key_Tab);
            CHECK(hit.EffectiveHitTier() == HitTier::Pointer);
            // The button centre still activates in the pointer tier.
            const int tail = tutorials;
            QTest::mouseClick(&hit, Qt::LeftButton, Qt::NoModifier, pTutorial.center().toPoint());
            QApplication::processEvents();
            CHECK(tutorials == tail + 1);
        }
        hit.hide();
    }

    auto* chrome = velvet->Chrome();
    auto* coach = velvet->Coach();
    auto* hud = velvet->Hud();
    const QRectF dock = chrome->DockRect();
    STEP("layers");

    // U-1 (W-281): the project/camera capsules are solid Hud(216) with a Strong
    // border (previously 50% alpha glass), so the 12px text stays legible on a
    // bright viewport. Sample the painted capsule fill away from any glyphs.
    {
        const QImage shot = chrome->grab().toImage();
        CHECK(shot.width() > 130 && shot.height() > 45);
        if (shot.width() > 130 && shot.height() > 45) {
            CHECK(shot.pixelColor(122, 39).alpha() >= 200); // project capsule
            CHECK(shot.pixelColor(280, 39).alpha() >= 200); // camera capsule
        }
    }

    // U-3 (W-281): Velvet uses its own After-Dark menu and modal instead of the
    // OS-light QMenu / QMessageBox. Keyboard selection, Esc and the default
    // focus / inline error reused by W-29's dialogs.
    {
        using namespace qt::velvet;
        AfterDarkMenu menu;
        menu.SetItems({
            {QStringLiteral("命令面板…"), QStringLiteral("Ctrl+K"), false, false},
            {QStringLiteral("模型库…"), QString(), false, false},
            {QStringLiteral("退出"), QString(), true, false},
        });
        menu.OpenAt(QPoint(100, 100));
        QApplication::processEvents();
        CHECK(menu.isVisible());
        CHECK(menu.ItemRect(0).isValid() && menu.ItemRect(2).isValid());
        CHECK(!menu.ItemRect(0).intersects(menu.ItemRect(1)));
        QTest::keyClick(&menu, Qt::Key_Down);
        QTest::keyClick(&menu, Qt::Key_Down);
        QTest::keyClick(&menu, Qt::Key_Return);
        QApplication::processEvents();
        CHECK(menu.Chosen() == 1);
        CHECK(!menu.isVisible());

        AfterDarkModal modal;
        modal.SetTitle(QStringLiteral("未保存的更改"));
        modal.SetMessage(QStringLiteral("当前工程有未保存的更改。"));
        modal.SetDetail(QStringLiteral("demo_project.pmm"));
        modal.SetInlineError(QStringLiteral("保存失败：无法写入文件"));
        modal.SetActions({
            {QStringLiteral("保存并继续"), AfterDarkRole::Primary, true},
            {QStringLiteral("不保存，继续打开"), AfterDarkRole::Danger, false},
            {QStringLiteral("取消"), AfterDarkRole::Normal, false},
        });
        CHECK(modal.Title() == QStringLiteral("未保存的更改"));
        CHECK(modal.InlineError().contains(QStringLiteral("保存失败")));
        CHECK(modal.ActionButton(0) && modal.ActionButton(1) && modal.ActionButton(2));
        CHECK(modal.ActionButton(0)->isDefault());
        CHECK(modal.ActionButton(0)->objectName() == QStringLiteral("afterDark.action0"));
        CHECK(modal.ActionButton(1)->objectName() == QStringLiteral("afterDark.action1"));
        CHECK(modal.ActionButton(2)->objectName() == QStringLiteral("afterDark.action2"));
        CHECK(modal.ActionButton(0)->accessibleName() == QStringLiteral("保存并继续"));
        CHECK(modal.ActionButton(2)->accessibleName() == QStringLiteral("取消"));
        CHECK(!modal.ActionButton(1)->isDefault() && !modal.ActionButton(2)->isDefault());
        modal.show();
        QApplication::processEvents();
        CHECK(modal.isVisible());
        if (modal.ActionButton(2))
            QTest::mouseClick(modal.ActionButton(2), Qt::LeftButton);
        QApplication::processEvents();
        CHECK(modal.Chosen() == 2);
        modal.SetInlineError({});
        modal.show();
        QApplication::processEvents();
        QTest::keyClick(&modal, Qt::Key_Escape);
        QApplication::processEvents();
        CHECK(modal.Chosen() == -1);
        CHECK(!modal.isVisible());
    }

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
    CHECK(window.palette().color(QPalette::Window) != qt::velvet::tokens::Ink());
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
        // W-429/S13: local model import is models only; projects open through
        // the W-29 "打开工程…" flow instead of the model library import.
        CHECK(!qt::EditorWindow::LocalImportFilter().contains(QStringLiteral("*.pmm")));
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

    // W591: the embedded viewport QWindow can be left hidden while its
    // container widget is still visible (Android BACK/focus transition after a
    // modal dialog closed left the stage black; ShowEntry/ShowStage alone did
    // not bring it back). Refresh() must re-show the window.
    {
        window.EnableVelvetUi();
        window.show();
        if (window.VelvetUi())
            window.VelvetUi()->ShowStage();
        app.processEvents();
        auto* viewport = window.RenderWindow();
        CHECK(viewport != nullptr);
        if (viewport) {
            CHECK(viewport->isVisible());
            viewport->hide();
            app.processEvents();
            CHECK(!viewport->isVisible());
            window.Refresh();
            app.processEvents();
            CHECK(viewport->isVisible());
            // A hidden container (background/classic) must not be forced.
            viewport->hide();
            window.hide();
            app.processEvents();
            window.Refresh();
            CHECK(!viewport->isVisible());
            window.show();
            app.processEvents();
        }
    }

    std::cout << "qt_velvet_mode failures=" << failures << '\n';
    return failures ? 1 : 0;
}
