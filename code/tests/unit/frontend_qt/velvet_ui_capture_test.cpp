// Renders every Velvet Stage state with real Qt widgets and asserts the state machine.
// Runs headless (offscreen QPA), writes PNGs next to the binary under velvet-ui/.
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QTextStream>
#include <algorithm>
#include <vector>
#include <cmath>

using mikudancestudio::qt::velvet::Dark;
using mikudancestudio::qt::velvet::Icon;
using mikudancestudio::qt::velvet::PaintIcon;
using mikudancestudio::qt::velvet::Rgb;
using mikudancestudio::qt::velvet::Text;
using mikudancestudio::qt::velvet::Ui;
using mikudancestudio::qt::velvet::VelvetShell;
namespace velvet = mikudancestudio::qt::velvet;

namespace {

struct Result {
    int pass = 0;
    std::vector<QString> failures;

    void Check(bool ok, const QString& name, const QString& detail = {}) {
        if (ok) {
            ++pass;
        } else {
            failures.push_back(detail.isEmpty()
                                   ? name
                                   : name + QStringLiteral(" [") + detail + QStringLiteral("]"));
        }
    }
};

void Save(QWidget& widget, const QDir& dir, const QString& name) {
    const QImage image = widget.grab().toImage();
    image.save(dir.filePath(name));
}

// W-562 temporary hero (round2 hero-v3, eyeY = 0.29; ENTRY_SPEC v3.0):
// same oracle as qt_velvet_mode_test - wide/4:3-fit eye-anchored slot, narrow
// whole 4:5 frame on top at y=72.
constexpr qreal kHeroEyeY = 0.29;
qreal HeroCopyLeft(qreal w, qreal h) {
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
QRectF HeroWideRect(qreal w, qreal h) {
    const qreal copyLeft = HeroCopyLeft(w, h);
    const qreal fitH = (copyLeft + w * 0.03 - 24.0) / 0.8;
    const qreal heroH = std::min(h * 1.08, fitH);
    return QRectF(-w * 0.03, h * 0.38 - kHeroEyeY * heroH, heroH * 0.8, heroH);
}
QRectF HeroNarrowRect(qreal w, qreal h) {
    const qreal heroW = std::min(w * 0.64, h * 0.448);
    const qreal heroH = heroW / 0.8;
    return QRectF((w - heroW) / 2.0, 72.0, heroW, heroH);
}
bool NearRect2(const QRectF& a, const QRectF& b, qreal tol = 0.75) {
    return qAbs(a.left() - b.left()) < tol && qAbs(a.top() - b.top()) < tol &&
           qAbs(a.width() - b.width()) < tol && qAbs(a.height() - b.height()) < tol;
}

// Renders one overlay at a fractional device-pixel-ratio scale (with no 1-bit
// window mask) and counts pixels whose alpha is strictly between transparent
// and opaque: those only exist when rounded corners are truly anti-aliased.
int AntiAliasedPixels(QWidget& widget, qreal dpr, QImage* out) {
    const QSize pixelSize(int(std::ceil(widget.width() * dpr)),
                          int(std::ceil(widget.height() * dpr)));
    QImage image(pixelSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    p.scale(dpr, dpr);
    widget.render(&p, QPoint(), QRegion(), QWidget::RenderFlags());
    p.end();
    if (out)
        *out = image;
    int partial = 0;
    for (int y = 0; y < image.height(); ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const int alpha = qAlpha(line[x]);
            if (alpha > 8 && alpha < 247)
                ++partial;
        }
    }
    return partial;
}

void PaintIconSheet(const QDir& dir) {
    QImage image(1600, 900, QImage::Format_ARGB32_Premultiplied);
    image.fill(Rgb(10, 6, 10));
    QPainter p(&image);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    Text(p, QRectF(80, 60, 900, 40), QStringLiteral("图标 · 魅力线条"), Ui(26, true),
         Rgb(248, 238, 242));
    Text(p, QRectF(80, 104, 1100, 24),
         QStringLiteral("24×24 网格 · 1.85 线宽 · 玫瑰金渐变 · 只做舞台感，不画身体"), Ui(12),
         Rgb(248, 238, 242, 140));
    const Icon icons[10] = {Icon::Pose,   Icon::Face, Icon::Camera, Icon::Light, Icon::Record,
                            Icon::Motion, Icon::Silk, Icon::Spark,  Icon::Heart, Icon::Hand};
    const QString names[10] = {QStringLiteral("姿势"), QStringLiteral("表情"),
                               QStringLiteral("镜头"), QStringLiteral("灯光"),
                               QStringLiteral("播放"), QStringLiteral("动作"),
                               QStringLiteral("材质"), QStringLiteral("更多"),
                               QStringLiteral("收藏"), QStringLiteral("拖动")};
    for (int i = 0; i < 10; ++i) {
        const int col = i % 5, row = i / 5;
        const QRectF cell(80 + col * 290, 170 + row * 330, 260, 300);
        p.setPen(QPen(Rgb(255, 255, 255, 26), 1));
        p.setBrush(Rgb(255, 143, 177, 14));
        p.drawRoundedRect(cell, 20, 20);
        PaintIcon(p, icons[i], QRectF(cell.center().x() - 38, cell.top() + 70, 76, 76),
                  Rgb(255, 159, 185), 1.9);
        Text(p, QRectF(cell.left(), cell.top() + 176, cell.width(), 24), names[i], Ui(14),
             Rgb(248, 238, 242), Qt::AlignCenter);
        Text(p, QRectF(cell.left(), cell.top() + 204, cell.width(), 20),
             QStringLiteral("24px · rose→lilac"), Ui(9), Rgb(248, 238, 242, 90), Qt::AlignCenter);
    }
    p.end();
    image.save(dir.filePath(QStringLiteral("09-icons.png")));
}

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QDir out(QCoreApplication::applicationDirPath() + QStringLiteral("/velvet-ui"));
    out.mkpath(QStringLiteral("."));

    Result r;
    VelvetShell shell;
    shell.resize(1600, 1000);
    shell.show();
    app.processEvents();

    r.Check(shell.Start()->isVisible(), QStringLiteral("entry visible at boot"));
    r.Check(!shell.Coach()->isVisible(), QStringLiteral("coach hidden at boot"));
    // Entry page: layout rects are shared by painting and hit testing, and the
    // missing hero bitmap hides the hero without moving anything.
    r.Check(!shell.HeroAvailable(), QStringLiteral("missing hero bitmap hides the hero"));
    r.Check(shell.Start()->StageCardRect().isValid() && shell.Start()->ClassicCardRect().isValid(),
            QStringLiteral("interface cards have layout rects"));
    r.Check(!shell.Start()->StageCardRect().intersects(shell.Start()->ClassicCardRect()),
            QStringLiteral("interface cards do not overlap"));
    r.Check(QRectF(shell.Start()->rect()).contains(shell.Start()->PrimaryRect()),
            QStringLiteral("primary CTA stays inside the entry page"));
    r.Check(shell.Start()->PrimaryLabel() == QStringLiteral("用示例开始"),
            QStringLiteral("first-run primary label"), shell.Start()->PrimaryLabel());
    shell.Start()->SetInterfaceChoice(1);
    r.Check(shell.Start()->PrimaryLabel() == QStringLiteral("进入经典界面"),
            QStringLiteral("classic card updates the primary label"),
            shell.Start()->PrimaryLabel());
    shell.Start()->SetInterfaceChoice(0);
    // H-8 / D9: no age marker in any string the entry page paints, and the
    // independence disclaimer stays in the footer.
    {
        bool forbidden = false;
        bool disclaimer = false;
        for (const QString& text : shell.Start()->VisibleTexts()) {
            if (text.contains(QStringLiteral("18+")) || text.contains(QStringLiteral("成人")) ||
                text.contains(QStringLiteral("成年")) || text.contains(QStringLiteral("年龄")))
                forbidden = true;
            if (text == QStringLiteral("独立项目 · 与 MikuMikuDance / Crypton 无隶属关系"))
                disclaimer = true;
        }
        r.Check(!forbidden, QStringLiteral("entry page has no 18+/age marker (H-8, D9)"));
        r.Check(disclaimer, QStringLiteral("entry page keeps the independence disclaimer"));
        r.Check(shell.Start()->HeroRect().right() < shell.Start()->PrimaryRect().left(),
                QStringLiteral("hero sits left of the copy column"));
        r.Check(shell.Start()->PrimaryRect().left() >= shell.width() * 0.52,
                QStringLiteral("copy column starts at 52%+ on the right"),
                QString::number(shell.Start()->PrimaryRect().left() / shell.width(), 'f', 2));
        r.Check(shell.Start()->RememberRect().height() >= 32,
                QStringLiteral("remember control has a 32px+ desktop hit area"));
    }

    shell.ShowEntry();
    app.processEvents();
    Save(shell, out, QStringLiteral("01-entry.png"));

    shell.StartCoach(0);
    app.processEvents();
    r.Check(shell.Coach()->isVisible(), QStringLiteral("coach opens"));
    r.Check(shell.Coach()->Title() == QStringLiteral("转动视角"), QStringLiteral("step 1 title"),
            shell.Coach()->Title());
    r.Check(!shell.Coach()->NextEnabled(), QStringLiteral("step 1 gated until camera turns"));
    shell.NextCoach();
    app.processEvents();
    r.Check(shell.CoachStep() == 0, QStringLiteral("next ignored before goal"),
            QString::number(shell.CoachStep()));
    r.Check(shell.Coach()->Hole().width() > shell.width() * 0.5,
            QStringLiteral("step 1 spotlight covers the stage"));
    r.Check(shell.Coach()->mask().isEmpty(), QStringLiteral("no 1-bit window mask on the coach"));
    r.Check(!shell.Coach()->AcceptsPointer(shell.Coach()->Hole().center()),
            QStringLiteral("spotlight hole passes input through"));
    r.Check(shell.Coach()->AcceptsPointer(QPointF(60, shell.height() - 60)),
            QStringLiteral("coach card stays clickable"));
    Save(shell, out, QStringLiteral("02-coach-1.png"));

    shell.NotifyCameraTurned();
    app.processEvents();
    r.Check(shell.Coach()->NextEnabled(), QStringLiteral("camera turn unlocks step 1"));
    Save(shell, out, QStringLiteral("02b-coach-1-done.png"));
    shell.NextCoach();
    app.processEvents();
    r.Check(shell.Coach()->Step() == 1, QStringLiteral("step index 1"));
    r.Check(shell.Coach()->Title() == QStringLiteral("点一下她"), QStringLiteral("step 2 title"),
            shell.Coach()->Title());
    r.Check(!shell.Coach()->NextEnabled(), QStringLiteral("step 2 gated until a model is picked"));
    Save(shell, out, QStringLiteral("03-coach-2.png"));

    shell.NotifyModelSelected(true);
    app.processEvents();
    r.Check(shell.Coach()->NextEnabled(), QStringLiteral("selection unlocks step 2"));
    shell.NextCoach();
    app.processEvents();
    r.Check(shell.Coach()->Title() == QStringLiteral("摆一个姿势"), QStringLiteral("step 3 title"),
            shell.Coach()->Title());
    r.Check(!shell.Coach()->NextEnabled(), QStringLiteral("step 3 gated until a joint drag"));
    Save(shell, out, QStringLiteral("04-coach-3.png"));

    shell.NotifyBoneDragged();
    app.processEvents();
    r.Check(shell.Coach()->NextEnabled(), QStringLiteral("joint drag unlocks step 3"));
    shell.NextCoach();
    app.processEvents();
    r.Check(!shell.Coach()->isVisible(), QStringLiteral("coach closes after step 3"));
    r.Check(shell.Hud()->isVisible(), QStringLiteral("hud visible on stage"));
    Save(shell, out, QStringLiteral("05-stage.png"));

    // The chrome overlay only owns its painted chrome, so the stage keeps input.
    auto* chrome = shell.Chrome();
    r.Check(chrome->mask().isEmpty(), QStringLiteral("no 1-bit window mask on the chrome"));
    r.Check(chrome->AcceptsPointer(chrome->DockRect().center()),
            QStringLiteral("dock accepts pointer input"));
    r.Check(!chrome->AcceptsPointer(QPointF(chrome->width() * 0.5, chrome->height() * 0.5)),
            QStringLiteral("empty stage stays outside the chrome hit area"));
    // Edge quality: at 100% / 125% / 150% DPR the rounded chrome must keep
    // partially transparent, anti-aliased boundary pixels (a 1-bit window mask
    // would have clipped them to hard steps).
    for (const qreal dpr : {1.0, 1.25, 1.5}) {
        QImage edge;
        const int partial = AntiAliasedPixels(*chrome, dpr, &edge);
        r.Check(
            partial > 20,
            QStringLiteral("chrome rounded edges stay anti-aliased at %1% DPR").arg(int(dpr * 100)),
            QString::number(partial));
        edge.save(out.filePath(QStringLiteral("edge-dpr-%1.png").arg(int(dpr * 100))));
    }
    {
        QImage coachEdge;
        const int partial = AntiAliasedPixels(*shell.Coach(), 1.25, &coachEdge);
        r.Check(partial > 20, QStringLiteral("coach spotlight hole stays anti-aliased at 125% DPR"),
                QString::number(partial));
        coachEdge.save(out.filePath(QStringLiteral("edge-coach-dpr-125.png")));
    }
    int docked = -1;
    shell.onDock = [&docked](int index) { docked = index; };
    QMouseEvent dockPress(QEvent::MouseButtonPress, chrome->DockHits().value(4).center(),
                          chrome->DockHits().value(4).center(), Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
    QApplication::sendEvent(chrome, &dockPress);
    app.processEvents();
    r.Check(docked == 4, QStringLiteral("dock click reaches the editor"), QString::number(docked));
    r.Check(chrome->DockActive() == 4, QStringLiteral("dock reflects the active button"));

    shell.OpenRender();
    app.processEvents();
    r.Check(shell.Render()->IsOpen(), QStringLiteral("render sheet opens"));
    r.Check(shell.Render()->Index() == 0, QStringLiteral("default path is Ray-MMD"),
            QString::number(shell.Render()->Index()));
    r.Check(shell.Render()->PathAvailable(0) && shell.Render()->PathAvailable(1) &&
                shell.Render()->PathAvailable(2),
            QStringLiteral("baseline and CPU paths are available"));
    Save(shell, out, QStringLiteral("06-render.png"));

    // P0-11: an unavailable path is not selectable and says why.
    velvet::RenderSheet::PathInfo gpu = shell.Render()->Path(3);
    gpu.available = false;
    gpu.reason = QStringLiteral("需要硬件 RayQuery（D3D12/Vulkan）");
    shell.Render()->SetPathInfo(3, gpu);
    const QPointF gpuPoint = shell.Render()->PathCardRect(3).center();
    QMouseEvent press(QEvent::MouseButtonPress, gpuPoint, gpuPoint, Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QApplication::sendEvent(shell.Render(), &press);
    app.processEvents();
    r.Check(shell.Render()->Index() == 0, QStringLiteral("unavailable path is not selected"),
            QString::number(shell.Render()->Index()));
    r.Check(shell.Render()->Export().status.contains(QStringLiteral("不可用")),
            QStringLiteral("unavailable path explains why"), shell.Render()->Export().status);
    r.Check(shell.Render()->Export().statusError, QStringLiteral("unavailable reason is an error"));
    // Available cards still switch.
    const QPointF cpuPoint = shell.Render()->PathCardRect(2).center();
    QMouseEvent cpuPress(QEvent::MouseButtonPress, cpuPoint, cpuPoint, Qt::LeftButton,
                         Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(shell.Render(), &cpuPress);
    app.processEvents();
    r.Check(shell.Render()->Index() == 2, QStringLiteral("available path switches"),
            QString::number(shell.Render()->Index()));
    r.Check(shell.Render()->PathName().contains(QStringLiteral("CPU")),
            QStringLiteral("CPU path name"), shell.Render()->PathName());

    // P0-9: the HUD and the sheet only show measured values; unknown is N/A.
    velvet::PerfHud::Stats stats;
    stats.fps = 57;
    stats.frameMs = 17.4;
    stats.low = 41;
    stats.vram = -1;
    stats.path = QStringLiteral("Ray-MMD");
    stats.backend = QStringLiteral("D3D11");
    stats.resolution = QStringLiteral("1920 × 1080");
    stats.rt = QStringLiteral("关");
    shell.Hud()->SetStats(stats);
    shell.Render()->SetLiveStats(stats);
    r.Check(shell.Hud()->Fps() == 57, QStringLiteral("hud shows the sampled fps"),
            QString::number(shell.Hud()->Fps()));
    r.Check(shell.Render()->LiveStats().frameMs > 17.0,
            QStringLiteral("sheet shows the sampled frame time"));
    r.Check(shell.Hud()->Current().vram < 0, QStringLiteral("unknown VRAM stays N/A"));
    velvet::RenderSheet::PathInfo measured = shell.Render()->Path(0);
    measured.measured = true;
    measured.fps = 57;
    measured.ms = 17.4;
    measured.low = 41;
    shell.Render()->SetPathInfo(0, measured);
    r.Check(shell.Render()->Path(0).measured, QStringLiteral("measured path reports metrics"));
    r.Check(!shell.Render()->Path(3).measured, QStringLiteral("unmeasured path stays unmeasured"));
    Save(shell, out, QStringLiteral("07-render-rt.png"));

    // P0-10: export state, progress and failure reason are visible.
    velvet::RenderSheet::ExportInfo info = shell.Render()->Export();
    info.first = 0;
    info.last = 120;
    info.width = 1920;
    info.height = 1080;
    info.destination = QStringLiteral("D:/tmp/velvet_frames");
    shell.Render()->SetExportInfo(info);
    r.Check(shell.Render()->Export().last == 120,
            QStringLiteral("export range comes from the model"));
    shell.Render()->SetExportRunning(true);
    shell.Render()->SetExportProgress(30, 121);
    shell.Render()->SetExportStatus(QStringLiteral("导出中 · 30 / 121"), false);
    r.Check(shell.Render()->Export().running, QStringLiteral("running state shown"));
    r.Check(shell.Render()->Export().done == 30 && shell.Render()->Export().total == 121,
            QStringLiteral("progress shown"));
    shell.Render()->SetExportRunning(false);
    shell.Render()->SetExportStatus(QStringLiteral("目标已存在，请换一个位置。"), true);
    r.Check(shell.Render()->Export().statusError, QStringLiteral("failure reason is an error"));
    r.Check(shell.Render()->Export().status.contains(QStringLiteral("目标已存在")),
            QStringLiteral("failure reason text"));
    shell.Render()->SetFormat(1);
    r.Check(shell.Render()->Format() == 1, QStringLiteral("format switch applies"));
    int exportStarts = 0, exportCancels = 0, destinationPicks = 0;
    shell.onExport = [&] { ++exportStarts; };
    shell.onExportCancel = [&] { ++exportCancels; };
    shell.onChooseDestination = [&] { ++destinationPicks; };
    shell.Render()->onExportStart();
    shell.Render()->onExportCancel();
    shell.Render()->onChooseDestination();
    r.Check(exportStarts == 1, QStringLiteral("export button reaches the editor"));
    r.Check(exportCancels == 1, QStringLiteral("cancel button reaches the editor"));
    r.Check(destinationPicks == 1, QStringLiteral("destination button reaches the editor"));

    // P0-10 follow-up: range / size / rate are editable and validated.
    {
        auto* range = shell.Render()->findChild<QLineEdit*>(QStringLiteral("velvet.export.range"));
        auto* size = shell.Render()->findChild<QLineEdit*>(QStringLiteral("velvet.export.size"));
        auto* rate = shell.Render()->findChild<QLineEdit*>(QStringLiteral("velvet.export.rate"));
        r.Check(range && size && rate, QStringLiteral("export fields exist"));
        r.Check(range && range->text() == QStringLiteral("0-120"),
                QStringLiteral("range field syncs state"), range ? range->text() : QString());
        r.Check(size && size->text() == QStringLiteral("1920x1080"),
                QStringLiteral("size field syncs state"), size ? size->text() : QString());
        r.Check(rate && rate->text() == QStringLiteral("30"),
                QStringLiteral("rate field syncs state"), rate ? rate->text() : QString());

        range->setText(QStringLiteral("10-20"));
        size->setText(QStringLiteral("1280x720"));
        rate->setText(QStringLiteral("30000/1001"));
        QString error;
        r.Check(shell.Render()->ApplyExportEdits(&error), QStringLiteral("valid edits accepted"),
                error);
        r.Check(shell.Render()->Export().first == 10 && shell.Render()->Export().last == 20,
                QStringLiteral("edited range stored"));
        r.Check(shell.Render()->Export().width == 1280 && shell.Render()->Export().height == 720,
                QStringLiteral("edited size stored"));
        r.Check(shell.Render()->Export().rateNumerator == 30000 &&
                    shell.Render()->Export().rateDenominator == 1001,
                QStringLiteral("edited rate stored"));
        r.Check(shell.Render()->Export().edited, QStringLiteral("edited flag set"));

        const auto before = shell.Render()->Export();
        range->setText(QStringLiteral("20-10"));
        r.Check(!shell.Render()->ApplyExportEdits(&error),
                QStringLiteral("reversed range rejected"));
        r.Check(error.contains(QStringLiteral("起始帧")), QStringLiteral("range error explains"),
                error);
        r.Check(shell.Render()->Export().last == before.last &&
                    shell.Render()->Export().width == before.width,
                QStringLiteral("rejected edit leaves ExportInfo unchanged"));

        range->setText(QStringLiteral("0-10"));
        size->setText(QStringLiteral("0x720"));
        r.Check(!shell.Render()->ApplyExportEdits(&error), QStringLiteral("zero width rejected"));
        size->setText(QStringLiteral("9000x720"));
        r.Check(!shell.Render()->ApplyExportEdits(&error),
                QStringLiteral("oversize width rejected"));
        size->setText(QStringLiteral("1280x720"));
        rate->setText(QStringLiteral("0"));
        r.Check(!shell.Render()->ApplyExportEdits(&error), QStringLiteral("zero rate rejected"));
        rate->setText(QStringLiteral("30000/1001"));
        range->setText(QStringLiteral("abc"));
        r.Check(!shell.Render()->ApplyExportEdits(&error),
                QStringLiteral("malformed range rejected"));

        range->setText(QStringLiteral("0-0"));
        size->setText(QStringLiteral("320x180"));
        rate->setText(QStringLiteral("24"));
        r.Check(shell.Render()->ApplyExportEdits(&error), QStringLiteral("edits valid again"),
                error);
        r.Check(error.isEmpty(), QStringLiteral("error clears after valid edit"));
        r.Check(shell.Render()->Export().last == 0 && shell.Render()->Export().rateNumerator == 24,
                QStringLiteral("second edit applied"));
        Save(shell, out, QStringLiteral("07b-render-edits.png"));
    }

    shell.OpenLibrary();
    app.processEvents();
    r.Check(shell.Library()->IsOpen(), QStringLiteral("library opens"));
    r.Check(shell.Library()->SiteCount() == 7, QStringLiteral("7 source sites"),
            QString::number(shell.Library()->SiteCount()));
    r.Check(shell.Library()->CardCount() == 0, QStringLiteral("no fake asset cards"));
    Save(shell, out, QStringLiteral("08-library.png"));

    shell.ToggleHud();
    r.Check(!shell.Hud()->isVisible(), QStringLiteral("F1 hides hud"));
    shell.ToggleHud();
    r.Check(shell.Hud()->isVisible(), QStringLiteral("F1 shows hud"));

    // Theme invariants: After-Dark tokens come from a single source and the
    // 12px information floor / CJK fallback are enforced by the font helpers.
    r.Check(Dark().rose == velvet::tokens::Rose(),
            QStringLiteral("theme rose comes from the After-Dark token"));
    r.Check(Dark().text3.alpha() == 168, QStringLiteral("text.tertiary is 0.66"),
            QString::number(Dark().text3.alpha()));
    r.Check(Ui(8).pixelSize() >= velvet::tokens::kMinInfoPx,
            QStringLiteral("UI fonts never drop below 12px"), QString::number(Ui(8).pixelSize()));
    r.Check(Ui(13).families().contains(QStringLiteral("Noto Sans SC")) ||
                Ui(13).families().contains(QStringLiteral("Microsoft YaHei UI")),
            QStringLiteral("sans fonts carry a CJK fallback"));

    // Aspect evidence: entry + stage at 1280x720, 1600x900 and 18:9 (1800x900).
    {
        VelvetShell aspect;
        aspect.resize(1280, 720);
        aspect.show();
        app.processEvents();
        // Runtime entry hero: res/assets/entry/character.png (Star-Note Riko
        // head close-up, 4:5). The concept SVG is only a fallback for stripped
        // checkouts; the runtime itself keeps loading entry/character.*.
        const QString runtimeHero =
            QDir(QCoreApplication::applicationDirPath())
                .filePath(QStringLiteral("../../res/assets/entry/character.png"));
        const QString heroFallback =
            QDir(QCoreApplication::applicationDirPath())
                .filePath(QStringLiteral("../../docs/design/entry/ui/assets/mio-hero.svg"));
        const QString heroSvg = QFile::exists(runtimeHero) ? runtimeHero : heroFallback;
        const bool haveHero = QFile::exists(heroSvg);
        if (haveHero)
            aspect.SetHeroImage(heroSvg);
        app.processEvents();
        r.Check(QFile::exists(runtimeHero), QStringLiteral("runtime entry hero bitmap ships"));
        if (QFile::exists(runtimeHero)) {
            r.Check(aspect.HeroAvailable(),
                    QStringLiteral("runtime Riko entry hero loads into StartScreen"));
            const QRectF hero = aspect.Start()->HeroRect();
            const QRectF expected = HeroWideRect(1280, 720);
            r.Check(NearRect2(hero, expected) &&
                        qAbs((hero.top() + kHeroEyeY * hero.height()) - 720 * 0.38) < 720 * 0.02 &&
                        hero.right() <= HeroCopyLeft(1280, 720) - 24.0 + 0.75,
                    QStringLiteral("temp hero slot (round2 hero-v3, eyeY 0.29): 4:5 eye-anchored "
                                   "at 38vh, left -3vw, >=24px before copy"));
        }
        r.Check(!haveHero || aspect.HeroAvailable(),
                QStringLiteral("concept hero layer loads for the capture"));
        r.Check(QRectF(aspect.Start()->rect()).contains(aspect.Start()->PrimaryRect()) &&
                    QRectF(aspect.Start()->rect()).contains(aspect.Start()->OpenProjectRect()),
                QStringLiteral("entry layout fits 1280x720 without clipping"));
        r.Check(!aspect.Start()->StageCardRect().intersects(aspect.Start()->ClassicCardRect()),
                QStringLiteral("entry cards stay separate at 1280x720"));
        Save(aspect, out, QStringLiteral("10-entry-1280x720.png"));
        aspect.ShowStage();
        app.processEvents();
        Save(aspect, out, QStringLiteral("11-stage-1280x720.png"));
        aspect.resize(1800, 900);
        app.processEvents();
        r.Check(QRectF(aspect.Start()->rect()).contains(aspect.Start()->PrimaryRect()),
                QStringLiteral("entry layout fits 18:9 (1800x900)"));
        Save(aspect, out, QStringLiteral("12-stage-1800x900.png"));
        aspect.ShowEntry();
        app.processEvents();
        Save(aspect, out, QStringLiteral("13-entry-1800x900.png"));
        aspect.resize(1600, 900);
        app.processEvents();
        r.Check(aspect.Start()->StageCardRect().left() - aspect.Start()->HeroRect().right() >= 24,
                QStringLiteral("hero/copy gap is at least 24px at 1600x900"),
                QString::number(aspect.Start()->StageCardRect().left() -
                                    aspect.Start()->HeroRect().right(),
                                'f', 1));
        Save(aspect, out, QStringLiteral("14-entry-1600x900.png"));
        // Minimum window, 21:9 and the return-visit variant.
        aspect.resize(1024, 576);
        app.processEvents();
        r.Check(QRectF(aspect.Start()->rect()).contains(aspect.Start()->PrimaryRect()) &&
                    QRectF(aspect.Start()->rect()).contains(aspect.Start()->OpenProjectRect()) &&
                    QRectF(aspect.Start()->rect()).contains(aspect.Start()->StageCardRect()) &&
                    QRectF(aspect.Start()->rect()).contains(aspect.Start()->ClassicCardRect()),
                QStringLiteral("entry layout fits 1024x576 without clipping"));
        Save(aspect, out, QStringLiteral("15-entry-1024x576.png"));
        aspect.resize(2520, 1080);
        app.processEvents();
        r.Check(QRectF(aspect.Start()->rect()).contains(aspect.Start()->PrimaryRect()) &&
                    aspect.Start()->HeroRect().right() < aspect.Start()->StageCardRect().left(),
                QStringLiteral("entry layout fits 21:9 (2520x1080)"));
        Save(aspect, out, QStringLiteral("16-entry-2520x1080.png"));
        aspect.resize(1600, 900);
        aspect.SetResumeAvailable(true, QStringLiteral("demo_project.pmm"));
        app.processEvents();
        r.Check(QRectF(aspect.Start()->rect()).contains(aspect.Start()->PrimaryRect()) &&
                    QRectF(aspect.Start()->rect()).contains(aspect.Start()->RecentRect()) &&
                    QRectF(aspect.Start()->rect()).contains(aspect.Start()->NewProjectRect()),
                QStringLiteral("return entry layout fits 1600x900"));
        r.Check(aspect.Start()->VisibleTexts().contains(QStringLiteral("最近工程")) &&
                    !aspect.Start()
                         ->VisibleTexts()
                         .join(QStringLiteral("|"))
                         .contains(QStringLiteral("18+")),
                QStringLiteral("return entry has no age marker"));
        Save(aspect, out, QStringLiteral("17-entry-return-1600x900.png"));
        aspect.SetResumeAvailable(false, {});
        app.processEvents();

        // Extra window classes requested by acceptance: 2160x1080 (18:9),
        // 1600x900 stage and the 1024x576 minimum stage.
        {
            VelvetShell shots;
            if (haveHero)
                shots.SetHeroImage(heroSvg);
            shots.resize(2160, 1080);
            shots.show();
            app.processEvents();
            r.Check(QRectF(shots.Start()->rect()).contains(shots.Start()->PrimaryRect()) &&
                        shots.Start()->HeroRect().right() < shots.Start()->StageCardRect().left(),
                    QStringLiteral("entry layout fits 2160x1080"));
            Save(shots, out, QStringLiteral("20-entry-2160x1080.png"));
            shots.ShowStage();
            app.processEvents();
            Save(shots, out, QStringLiteral("21-stage-2160x1080.png"));
            shots.resize(1600, 900);
            app.processEvents();
            Save(shots, out, QStringLiteral("22-stage-1600x900.png"));
            shots.resize(1024, 576);
            app.processEvents();
            Save(shots, out, QStringLiteral("23-stage-1024x576.png"));
        }

        // Narrow branches reserved by ENTRY_SPEC (<=900 / <=560) are below the
        // Qt minimum window width; render them directly for visual evidence.
        velvet::StartScreen narrow;
        if (haveHero)
            narrow.SetHeroImage(heroSvg);
        narrow.resize(900, 800);
        narrow.show();
        app.processEvents();
        r.Check(NearRect2(narrow.HeroRect(), HeroNarrowRect(900, 800)) &&
                    narrow.PrimaryRect().height() >= 44 && narrow.RememberRect().height() >= 44,
                QStringLiteral("<=900 entry: whole 4:5 hero on top (min(64vw,44.8vh) at y=72), "
                               "touch-sized controls"));
        Save(narrow, out, QStringLiteral("18-entry-900x800.png"));
        narrow.resize(390, 844);
        app.processEvents();
        r.Check(narrow.StageCardRect().bottom() < narrow.ClassicCardRect().top() &&
                    qAbs(narrow.PrimaryRect().width() - (narrow.width() - 44)) < 2,
                QStringLiteral("<=560 entry: single-column cards and full-width CTA"));
        Save(narrow, out, QStringLiteral("19-entry-390x844.png"));
        narrow.hide();
    }

    // W-562 temporary hero matrix (round2 hero-v3, eyeY = 0.29): geometry
    // assertions + screenshots at the 0.0.10 support sizes and the observation
    // sizes requested for the review (wide/4:3 fit/narrow/portrait).
    {
        const QString runtimeHero =
            QDir(QCoreApplication::applicationDirPath())
                .filePath(QStringLiteral("../../res/assets/entry/character.png"));
        const bool haveHero = QFile::exists(runtimeHero);
        r.Check(haveHero,
                QStringLiteral("temporary hero bitmap present at res/assets/entry/character.png"));
        struct HeroSize {
            int w;
            int h;
            const char* kind;
        };
        const HeroSize sizes[] = {{1600, 900, "wide16x9"}, {1280, 800, "wide16x10"},
                                  {1800, 900, "wide18x9"}, {2520, 1080, "wide21x9"},
                                  {1024, 576, "min16x9"},  {1024, 768, "fit4x3"},
                                  {1180, 820, "fit4x3"},   {820, 1180, "narrow"},
                                  {837, 1280, "narrow"},   {1024, 1366, "portrait"}};
        VelvetShell heroShell;
        if (haveHero)
            heroShell.SetHeroImage(runtimeHero);
        for (const HeroSize& s : sizes) {
            heroShell.resize(s.w, s.h);
            heroShell.show();
            heroShell.ShowEntry();
            app.processEvents();
            auto* start = heroShell.Start();
            const QRectF page(0, 0, s.w, s.h);
            const QRectF hero = start->HeroRect();
            const bool narrow = s.w <= 900;
            const qreal copyLeft = HeroCopyLeft(s.w, s.h);
            QTextStream(stdout) << "hero-matrix " << s.kind << " " << s.w << "x" << s.h
                                << " hero=" << hero.left() << "," << hero.top() << " "
                                << hero.width() << "x" << hero.height()
                                << " eye=" << (hero.top() + kHeroEyeY * hero.height())
                                << " copyLeft=" << copyLeft << "\n";
            const bool heroInPage =
                narrow ? page.contains(hero)
                       : (hero.left() >= -s.w * 0.03 - 0.75 && hero.left() < 0 &&
                          hero.right() <= s.w + 0.75 && hero.top() >= -0.75 && hero.top() < s.h);
            r.Check(heroInPage && qAbs(hero.width() / hero.height() - 0.8) < 0.01,
                    QStringLiteral("hero %1x%2: 4:5 frame in place (wide bleeds -3vw left)")
                        .arg(s.w)
                        .arg(s.h));
            if (s.w == 1024 && s.h == 1366) {
                // ENTRY_SPEC §2 expects the stacked branch for width < height;
                // current Qt layout still takes the wide branch (w <= 900 is
                // narrow). 0.0.10 supports landscape >=1280x800 only -> record
                // the observation without gating.
                QTextStream(stdout) << "hero-matrix portrait 1024x1366 observation: spec=stacked, "
                                       "current=wide-two-column (not a 0.0.10 supported size)\n";
            } else if (narrow) {
                const QRectF expected = HeroNarrowRect(s.w, s.h);
                r.Check(NearRect2(hero, expected) && hero.top() >= 72.0 - 0.75,
                        QStringLiteral("hero %1x%2: narrow whole 4:5 at y=72, min(64vw,44.8vh)")
                            .arg(s.w)
                            .arg(s.h));
                // Narrow copy column is still the deferred/old form and can
                // overlap the new hero; 0.0.10 supports landscape >=1280x800
                // only (W-558; D-2 / W-15 M2 is 0.0.11), so this is recorded
                // as an observation and reported to 项管 as narrow未达.
                const bool overlap = hero.intersects(start->OpenProjectRect()) ||
                                     hero.intersects(start->StageCardRect()) ||
                                     hero.intersects(start->ClassicCardRect()) ||
                                     hero.intersects(start->PrimaryRect()) ||
                                     hero.intersects(start->RememberRect());
                const bool below = hero.bottom() + 12.0 <= start->PrimaryRect().top() + 0.75;
                QTextStream(stdout)
                    << "hero-matrix narrow " << s.w << "x" << s.h
                    << " observation: overlapsHero=" << (overlap ? "yes" : "no")
                    << " ctaBelowHero=" << (below ? "yes" : "no") << " heroBottom=" << hero.bottom()
                    << " primaryTop=" << start->PrimaryRect().top()
                    << " (known-unfixed narrow overlap; not a 0.0.10 supported size)\n";
            } else {
                const QRectF expected = HeroWideRect(s.w, s.h);
                const qreal eyeLine = hero.top() + kHeroEyeY * hero.height();
                r.Check(NearRect2(hero, expected) && qAbs(eyeLine - s.h * 0.38) < s.h * 0.02,
                        QStringLiteral("hero %1x%2: eye-anchored slot (eyeY 0.29, eye line 38vh)")
                            .arg(s.w)
                            .arg(s.h));
                r.Check(hero.right() <= copyLeft - 24.0 + 0.75 &&
                            !hero.intersects(start->OpenProjectRect()) &&
                            !hero.intersects(start->StageCardRect()) &&
                            !hero.intersects(start->ClassicCardRect()) &&
                            !hero.intersects(start->PrimaryRect()) &&
                            !hero.intersects(start->RememberRect()),
                        QStringLiteral("hero %1x%2: >=24px before copy, clear of buttons/cards")
                            .arg(s.w)
                            .arg(s.h),
                        QStringLiteral("heroRight=%1 copyLeft=%2")
                            .arg(hero.right(), 0, 'f', 1)
                            .arg(copyLeft, 0, 'f', 1));
            }
            Save(heroShell, out, QStringLiteral("hero-%1x%2.png").arg(s.w).arg(s.h));
        }
        heroShell.hide();
    }

    PaintIconSheet(out);

    QFile report(out.filePath(QStringLiteral("report.txt")));
    if (report.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream s(&report);
        s << "pass=" << r.pass << " fail=" << int(r.failures.size()) << "\n";
        for (const auto& f : r.failures)
            s << "FAIL " << f << "\n";
    }
    QTextStream(stdout) << "velvet_ui_capture pass=" << r.pass << " fail=" << int(r.failures.size())
                        << "\n";
    for (const auto& f : r.failures)
        QTextStream(stdout) << "FAIL " << f << "\n";
    return r.failures.empty() ? 0 : 1;
}
