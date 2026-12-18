#include "editor_window.hpp"
#include "mobile_editor.hpp"
#include <QApplication>
#include <QComboBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QStyleHints>
#include <QToolBox>
#include <QTest>
#include <iostream>
using namespace mikudancestudio;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << __LINE__ << ": " << #x << '\n';                                           \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)
int main(int argc, char** argv) {
    qputenv("MDS_TEST_MOBILE_UI", "1");
    QApplication app(argc, argv);
    CHECK(argc == 3);
    CHECK(QGuiApplication::platformName() == "offscreen");
    qt::EditorWindow window(std::filesystem::absolute(argv[2]), true);
    window.setMinimumSize(320, 240);
    window.resize(914, 411);
    window.show();
    app.processEvents();
    auto* mobile = window.findChild<QWidget*>("mobile.editor");
    auto* viewport = window.RenderWindow();
    CHECK(mobile && mobile->isVisible());
    CHECK(viewport->width() > 200 && viewport->height() > 150);
    auto* timeline = mobile->findChild<QPushButton*>("mobile.timeline");
    auto* controls = mobile->findChild<QPushButton*>("mobile.controls");
    CHECK(timeline && controls);
    QTest::mouseClick(timeline, Qt::LeftButton);
    app.processEvents();
    CHECK(timeline->isChecked() && !controls->isChecked());
    CHECK(window.TimelineWidget()->height() > 200);
    auto* frame = static_cast<QLineEdit*>(window.Control(panel::kCurrentFrameEdit));
    frame->setFocus();
    frame->selectAll();
    QTest::keyClicks(frame, "12");
    QTest::keyClick(frame, Qt::Key_Return);
    CHECK(window.Session().Document().timeline.currentFrame == 12);
    QTest::mouseClick(controls, Qt::LeftButton);
    app.processEvents();
    CHECK(!timeline->isChecked() && controls->isChecked());
    // Create lazy combo popups before counting widgets; a language/font change
    // can otherwise create them for the first time.
    for (auto* combo : mobile->findChildren<QComboBox*>())
        CHECK(combo->view());
    const int widgetCount = mobile->findChildren<QWidget*>().size();
    for (const auto& language : qt::Language::Available()) {
        CHECK(window.SetLanguage(language.code));
        window.Refresh();
        app.processEvents();
        CHECK(mobile->findChildren<QWidget*>().size() == widgetCount);
        CHECK(window.RenderWindow() == viewport);
    }
    CHECK(window.Open(std::filesystem::absolute(argv[1]) / "v2.pmm"));
    const auto* resource = window.Session().Assets().models.begin()->second.get();
    std::string reason;
    CHECK(window.Session().SelectModel(window.Session().Assets().models.begin()->first, reason));
    window.Refresh();
    app.processEvents();
    auto* tools = mobile->findChild<QToolBox*>();
    CHECK(tools && tools->count() >= 5);
    const auto tabs = tools->findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly);
    CHECK(tabs.size() == tools->count());
    for (auto* tab : tabs)
        CHECK(tab->height() >= 32);
    // All tabs plus one complete active panel must fit inside the scrollable
    // toolbox; otherwise following tabs cover the active panel's buttons.
    CHECK(tools->minimumHeight() >= tools->count() * 36 + 256);
    CHECK(qobject_cast<QScrollArea*>(tools->parentWidget()->parentWidget()));
    CHECK(!window.Control(panel::kBoneSelectRadio)->isHidden());
    CHECK(window.Control(panel::kPerspectiveCheckbox)->isHidden());
    CHECK(window.Session().Assets().models.begin()->second.get() == resource);
    window.resize(1280, 800);
    app.processEvents();
    CHECK(!mobile->isVisible());
    CHECK(window.Control(panel::kReadoutPosXEdit)->parentWidget() == window.centralWidget());
    CHECK(window.RenderWindow() == viewport);

    // The offscreen plugin has no system theme switch. Deliver the same notification
    // as Android, then check the existing widgets (including the hand-painted ones).
    auto& selection = window.Session().Selected();
    selection.keys = {{editor::Track::Bone, selection.model, 0, 0}};
    const auto revision = window.Session().Revision();
    const auto viewportSize = viewport->size();
    const auto paint = [](QWidget* widget) {
        QImage image(widget->size(), QImage::Format_RGB32);
        widget->render(&image, {}, {}, QWidget::DrawWindowBackground);
        return image;
    };
    const auto lightTimeline = paint(window.TimelineWidget());
    const auto lightCurve = paint(window.InterpolationWidget());
    CHECK(lightCurve.pixelColor(0, 0) == Qt::white);
    // The fixture's linear bone curve passes through the middle of the graph.
    CHECK(lightCurve.pixelColor(64, 62) == Qt::blue);
    app.styleHints()->colorSchemeChanged(Qt::ColorScheme::Dark);
    // The queued scheme handler posts a second notification to the widgets.
    CHECK(QTest::qWaitFor([&] { return frame->palette().base().color().lightness() < 64; }));
    const auto dark = frame->palette();
    CHECK(dark.text().color().lightness() > 180);
    CHECK(dark.button().color().lightness() < 100 && dark.buttonText().color().lightness() > 180);
    // Buttons hidden in compact mode must also inherit the new palette.
    for (int id : {panel::kCollapseBonePanelButton, panel::kPerspectiveCheckbox})
        CHECK(window.Control(id)->palette().button() == dark.button());
    const auto backdrop = paint(window.centralWidget());
    CHECK(backdrop.pixelColor(8, 97) == dark.base().color());
    CHECK(backdrop.pixelColor(8, 120) != backdrop.pixelColor(8, 97));
    const auto darkCurve = paint(window.InterpolationWidget());
    CHECK(darkCurve.pixelColor(0, 0) == dark.base().color());
    CHECK(darkCurve.pixelColor(64, 62) == dark.accent().color());
    CHECK(paint(window.TimelineWidget()).pixelColor(92, 2).lightness() <
          lightTimeline.pixelColor(92, 2).lightness());
    CHECK(window.RenderWindow() == viewport && viewport->size() == viewportSize);
    app.styleHints()->colorSchemeChanged(Qt::ColorScheme::Light);
    CHECK(QTest::qWaitFor([&] { return frame->palette().base().color() == Qt::white; }));
    CHECK(paint(window.centralWidget()).pixelColor(8, 97) == Qt::white);
    CHECK(paint(window.InterpolationWidget()) == lightCurve);
    CHECK(paint(window.TimelineWidget()) == lightTimeline);
    CHECK(window.Session().Revision() == revision && window.RenderWindow() == viewport);
    window.resize(914, 411);
    app.processEvents();
    CHECK(mobile->isVisible());
    app.styleHints()->colorSchemeChanged(Qt::ColorScheme::Dark);
    CHECK(QTest::qWaitFor([&] { return controls->palette().button() == dark.button(); }));
    CHECK(window.Control(panel::kBoneSelectRadio)->palette().button() == dark.button());
    CHECK(window.InterpolationWidget()->palette().base() == dark.base());
    CHECK(window.Session().Assets().models.begin()->second.get() == resource);
    CHECK(window.Session().Document().models.size() == 1);
    std::cout << "Mobile editor: drawer, frame editing, 15 languages, model mode, "
                 "size and theme transitions passed\n";
}
