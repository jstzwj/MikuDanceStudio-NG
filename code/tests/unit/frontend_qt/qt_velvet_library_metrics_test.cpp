// W-538 / W516-C (0.0.10 P0): touch-size metrics of the Velvet LibrarySheet.
// On the 480dpi tablet the close button used to measure 43.7x48.7dp (below the
// 44dp touch tier); it is now 48x48 logical at the sheet's design scale. The
// sheet is checked at the tablet/landscape runtime sizes (1280x800, 1180x820,
// 1600x900): the close button and the three primary actions must be visible,
// carry their stable names and stay >=44 logical px in both dimensions. The
// narrow 820x1180 window (where FitSheet scales the whole sheet down) is
// measured and reported as an observation, not asserted as a 0.0.10 gate.
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QPushButton>
#include <QTest>
#include <QWidget>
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

struct Metrics {
    int closeW = 0, closeH = 0;
    int openW = 0, openH = 0;
    int workspaceW = 0, workspaceH = 0;
    int modelW = 0, modelH = 0;
};

Metrics Measure(const QSize& size) {
    QWidget host;
    host.resize(size);
    host.show();
    QApplication::processEvents();
    LibrarySheet sheet(&host);
    sheet.resize(size);
    sheet.Open();
    QApplication::processEvents();
    Metrics m;
    auto* close = sheet.findChild<QPushButton*>(QStringLiteral("velvet.library.close"));
    auto* open = sheet.findChild<QPushButton*>(QStringLiteral("velvet.library.openProject"));
    auto* workspace =
        sheet.findChild<QPushButton*>(QStringLiteral("velvet.library.importWorkspace"));
    auto* model = sheet.findChild<QPushButton*>(QStringLiteral("velvet.library.importModel"));
    CHECK(close != nullptr);
    CHECK(open != nullptr);
    CHECK(workspace != nullptr);
    CHECK(model != nullptr);
    if (close) {
        CHECK(close->isVisible());
        CHECK(close->accessibleName() == QStringLiteral("关闭模型库"));
        m.closeW = close->width();
        m.closeH = close->height();
    }
    if (open) {
        CHECK(open->isVisible());
        m.openW = open->width();
        m.openH = open->height();
    }
    if (workspace) {
        CHECK(workspace->isVisible());
        m.workspaceW = workspace->width();
        m.workspaceH = workspace->height();
    }
    if (model) {
        CHECK(model->isVisible());
        m.modelW = model->width();
        m.modelH = model->height();
    }
    sheet.Close();
    QApplication::processEvents();
    return m;
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    // Tablet runtime sizes: every measured target must be >= 44x44 logical px.
    for (const QSize& size : {QSize(1280, 800), QSize(1180, 820), QSize(1600, 900)}) {
        const Metrics m = Measure(size);
        std::cerr << "size " << size.width() << "x" << size.height() << " close=" << m.closeW << "x"
                  << m.closeH << " openProject=" << m.openW << "x" << m.openH
                  << " importWorkspace=" << m.workspaceW << "x" << m.workspaceH
                  << " importModel=" << m.modelW << "x" << m.modelH << '\n';
        CHECK(m.closeW >= 44 && m.closeH >= 44);
        CHECK(m.openW >= 44 && m.openH >= 44);
        CHECK(m.workspaceW >= 44 && m.workspaceH >= 44);
        CHECK(m.modelW >= 44 && m.modelH >= 44);
        // The close button must not regress to the old 44x48 window-rounded size.
        CHECK(m.closeW >= 48 && m.closeH >= 48);
    }

    // Narrow window: FitSheet scales the whole design down; report only.
    for (const QSize& size : {QSize(820, 1180), QSize(1024, 768)}) {
        const Metrics m = Measure(size);
        const bool below44 =
            m.closeW < 44 || m.closeH < 44 || m.openH < 44 || m.workspaceH < 44 || m.modelH < 44;
        std::cerr << "narrow " << size.width() << "x" << size.height() << " close=" << m.closeW
                  << "x" << m.closeH << " openProject=" << m.openW << "x" << m.openH
                  << " importWorkspace=" << m.workspaceW << "x" << m.workspaceH
                  << " importModel=" << m.modelW << "x" << m.modelH
                  << " below44=" << (below44 ? "yes" : "no") << '\n';
    }

    if (failures) {
        std::cerr << "qt_velvet_library_metrics FAIL (" << failures << ")\n";
        return 1;
    }
    std::cout << "qt_velvet_library_metrics PASS\n";
    return 0;
}
