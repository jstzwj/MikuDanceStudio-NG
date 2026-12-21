// Tablet adaptation baseline (docs/design/system/TABLET_SPEC.md v1.2 section 6.1).
//
// Stage 0 capability: offscreen audit of the Velvet entry page across the
// TABLET_SPEC device matrix, using the single-source HitRect()/EffectiveHitTier()
// contract (M1 hit-target framework) instead of raw painted rectangles.
//
//   * 16 TABLET_SPEC sizes x {first-run, resume} x {pointer input, touch input}
//   * tier expectations (TABLET_SPEC 6.1): narrow/portrait windows (w <= 900 or
//     w < h) are always touch; otherwise the last real input selects the tier.
//     touch tier: every HitRect >= 44, primary >= 48, distinct targets >= 8px
//     apart, no overlap, inside the window, and the hit rect covers the
//     painted/button rect (visuals never shrink to the hit size).
//     pointer tier: every HitRect >= 32, no overlap, inside the window.
//   * hard checks (never relaxed): touch -> widget activation routing and the
//     overlay AcceptsPointer() contract (transparent holes pass input through).
//   * layout form info (hero fraction/aspect, cards side-by-side, CTA after
//     hero) is recorded for the M2 entry-form work.
//
// Violations are recorded in a JSON audit and are fatal only with --strict (or
// MDS_TABLET_STRICT=1), so the daily acceptance stays green while milestones
// land; the milestone gate turns on per 项管/验收Agent scope.
//
// Desktop/offscreen can prove geometry, hit rectangles, tier switching, event
// routing and visual form. It cannot prove real touch precision/latency, OS
// gestures, soft keyboard/IME, real tablet GPU or mixed-DPI multi-monitor
// behaviour; those stay "unverified" and are never reported as passed.
//
// Usage:
//   qt_tablet_baseline_test -platform offscreen [--out=<audit.json>] [--strict]
// QT_SCALE_FACTOR is read at process start; CTest runs one process per DPI.

#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointingDevice>
#include <QPushButton>
#include <QScreen>
#include <QTest>
#include <QtGui/qtestsupport_gui.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <vector>

using namespace mikudancestudio::qt::velvet;

namespace {

int failures = 0;
int touchChecks = 0;
bool strictMode = false;

void fail_line(int line, const char* expr) {
    std::cerr << "FAIL line " << line << ": " << expr << '\n';
    ++failures;
}

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x))                                                                                  \
            fail_line(__LINE__, #x);                                                               \
    } while (false)

struct SizeCase {
    const char* name;
    int width;
    int height;
};

constexpr double kTouchMin = 44.0;   // TABLET_SPEC 6.1 touch tier: all targets
constexpr double kPrimaryMin = 48.0; // touch tier: main action
constexpr double kPointerMin = 32.0; // pointer tier: all targets
constexpr double kTouchGap = 8.0;    // touch tier: distinct targets

QString ExpectedMode(int w, int h) {
    if (w < 900)
        return QStringLiteral("compact_single_column");
    if (w >= h)
        return QStringLiteral("landscape_dual_column");
    if (w >= 600)
        return QStringLiteral("portrait_stacked");
    return QStringLiteral("compact_single_column");
}

QJsonObject RectJson(const QRectF& r) {
    QJsonObject o;
    o["x"] = std::round(r.x() * 100.0) / 100.0;
    o["y"] = std::round(r.y() * 100.0) / 100.0;
    o["w"] = std::round(r.width() * 100.0) / 100.0;
    o["h"] = std::round(r.height() * 100.0) / 100.0;
    return o;
}

bool PositiveOverlap(const QRectF& a, const QRectF& b) {
    const QRectF i = a.intersected(b);
    return i.width() > 0.5 && i.height() > 0.5;
}

void AddViolation(QJsonArray& violations, const QString& kind, const QString& control,
                  const QString& detail) {
    QJsonObject v;
    v["kind"] = kind;
    v["control"] = control;
    v["detail"] = detail;
    violations.append(v);
}

QStringList VisibleItems(bool resume) {
    if (resume)
        return {QStringLiteral("primary"), QStringLiteral("recent"), QStringLiteral("new"),
                QStringLiteral("openProject"), QStringLiteral("tutorial")};
    return {QStringLiteral("open"), QStringLiteral("stage"), QStringLiteral("classic"),
            QStringLiteral("primary"), QStringLiteral("remember")};
}

// Painted / native-button geometry for an item; HitRect() must always cover it.
QRectF VisualRect(const StartScreen& s, const QString& id) {
    if (id == QStringLiteral("open") || id == QStringLiteral("openProject"))
        return s.OpenProjectRect();
    if (id == QStringLiteral("stage"))
        return s.StageCardRect();
    if (id == QStringLiteral("classic"))
        return s.ClassicCardRect();
    if (id == QStringLiteral("primary"))
        return s.PrimaryRect();
    if (id == QStringLiteral("remember"))
        return s.RememberRect();
    if (id == QStringLiteral("recent"))
        return s.RecentRect();
    if (id == QStringLiteral("new"))
        return s.NewProjectRect();
    return s.TutorialRect();
}

// ------------------------------------------------------------------ touch injection
struct TouchResult {
    bool supported = false;
    QString detail;
};

struct EventCounts {
    int touchBegin = 0;
    int touchUpdate = 0;
    int touchEnd = 0;
    int mousePress = 0;
    int mouseRelease = 0;
};

// Counts what actually arrives in the application event stream. Used to tell an
// injection problem (no touch event at all) from a routing problem (touch event
// arrives but never turns into a mouse press on the widget).
class TouchSpy final : public QObject {
public:
    EventCounts counts;
    void reset() { counts = {}; }
    bool eventFilter(QObject*, QEvent* e) override {
        switch (e->type()) {
        case QEvent::TouchBegin:
            ++counts.touchBegin;
            break;
        case QEvent::TouchUpdate:
            ++counts.touchUpdate;
            break;
        case QEvent::TouchEnd:
            ++counts.touchEnd;
            break;
        case QEvent::MouseButtonPress:
            ++counts.mousePress;
            break;
        case QEvent::MouseButtonRelease:
            ++counts.mouseRelease;
            break;
        default:
            break;
        }
        return false;
    }
};

QJsonObject CountsJson(const EventCounts& c) {
    QJsonObject o;
    o["touch_begin"] = c.touchBegin;
    o["touch_update"] = c.touchUpdate;
    o["touch_end"] = c.touchEnd;
    o["mouse_press"] = c.mousePress;
    o["mouse_release"] = c.mouseRelease;
    return o;
}

// A single auto-commit sequence that both presses and releases is dropped by
// Qt 6.8's offscreen touch synthesis (verified with a standalone probe: no
// QTouchEvent and no synthesized mouse event arrive). Commit the press and the
// release separately; each produces a touch begin/end and the widget receives
// the synthesized mouse press/release.
TouchResult TouchTap(QWidget* widget, const QPointF& localPos) {
    TouchResult result;
    if (!widget || !widget->windowHandle()) {
        result.detail = QStringLiteral("widget has no QWindow; call show() first");
        return result;
    }
    QPointingDevice* device = QTest::createTouchDevice();
    if (!device) {
        result.detail = QStringLiteral("QTest::createTouchDevice returned null");
        return result;
    }
    const QPoint pos = localPos.toPoint();
    {
        auto seq = QTest::touchEvent(widget, device, false);
        seq.press(0, pos);
        seq.commit();
    }
    QTest::qWait(20);
    {
        auto seq = QTest::touchEvent(widget, device, false);
        seq.release(0, pos);
        seq.commit();
    }
    QTest::qWait(30);
    result.supported = true;
    result.detail = QStringLiteral("injected");
    return result;
}

QJsonObject AuditEntry(StartScreen& screen, const SizeCase& c, bool resume) {
    screen.resize(c.width, c.height);
    screen.SetResumeAvailable(resume, resume ? QStringLiteral("demo_project.pmm") : QString());
    screen.show();
    QCoreApplication::processEvents();

    const QRectF page(0, 0, c.width, c.height);
    const bool alwaysTouch = c.width <= 900 || c.width < c.height;
    const QStringList items = VisibleItems(resume);
    QJsonArray violations;
    QJsonArray tierAudits;

    for (const bool touchInput : {false, true}) {
        screen.SetLastInputTouch(touchInput);
        QCoreApplication::processEvents();
        const HitTier tier = screen.EffectiveHitTier();
        const bool tierIsTouch = tier == HitTier::Touch;
        const bool expectedTouch = alwaysTouch || touchInput;
        const QString tierName =
            touchInput ? QStringLiteral("touch_input") : QStringLiteral("pointer_input");

        QJsonObject tierObj;
        tierObj["tier"] = tierName;
        tierObj["expected_tier"] =
            expectedTouch ? QStringLiteral("touch") : QStringLiteral("pointer");
        tierObj["effective_tier"] =
            tierIsTouch ? QStringLiteral("touch") : QStringLiteral("pointer");
        tierObj["forced_by_narrow_or_portrait"] = alwaysTouch;
        tierObj["tier_matches_expected"] = (tierIsTouch == expectedTouch);
        if (tierIsTouch != expectedTouch) {
            AddViolation(
                violations, QStringLiteral("tier_mismatch"), tierName,
                QStringLiteral("EffectiveHitTier()=%1, expected %2")
                    .arg(tierIsTouch ? QStringLiteral("touch") : QStringLiteral("pointer"),
                         expectedTouch ? QStringLiteral("touch") : QStringLiteral("pointer")));
        }

        QJsonArray controlAudit;
        std::vector<QPair<QString, QRectF>> hitRects;
        for (const QString& id : items) {
            const QRectF hit = screen.HitRect(id);
            const QRectF visual = VisualRect(screen, id);
            QJsonObject item;
            item["name"] = id;
            item["hit_rect"] = RectJson(hit);
            item["visual_rect"] = RectJson(visual);

            if (!hit.isValid() || hit.width() <= 0.0 || hit.height() <= 0.0) {
                AddViolation(violations, QStringLiteral("hit_empty"), id,
                             QStringLiteral("%1: HitRect is empty").arg(tierName));
            } else {
                const double needSide = tierIsTouch ? kTouchMin : kPointerMin;
                const double needHeight =
                    (id == QStringLiteral("primary") && tierIsTouch) ? kPrimaryMin : needSide;
                if (hit.width() < needSide - 0.5 || hit.height() < needHeight - 0.5) {
                    const QString kind =
                        !tierIsTouch
                            ? QStringLiteral("hit_below_pointer_min")
                            : ((id == QStringLiteral("primary") && hit.height() < kPrimaryMin - 0.5)
                                   ? QStringLiteral("hit_primary_below_48")
                                   : QStringLiteral("hit_below_touch_min"));
                    AddViolation(violations, kind, id,
                                 QStringLiteral("%1 hit %2x%3, need %4x%5")
                                     .arg(tierName)
                                     .arg(hit.width(), 0, 'f', 1)
                                     .arg(hit.height(), 0, 'f', 1)
                                     .arg(needSide, 0, 'f', 1)
                                     .arg(needHeight, 0, 'f', 1));
                }
                const QRectF clipped = hit.intersected(page);
                const bool inside = hit.left() >= -0.5 && hit.top() >= -0.5 &&
                                    hit.right() <= page.width() + 0.5 &&
                                    hit.bottom() <= page.height() + 0.5 &&
                                    std::abs(clipped.width() - hit.width()) < 0.5 &&
                                    std::abs(clipped.height() - hit.height()) < 0.5;
                if (!inside) {
                    AddViolation(violations, QStringLiteral("hit_out_of_bounds"), id,
                                 QStringLiteral("%1 hit (%2,%3 %4x%5) leaves %6x%7 page")
                                     .arg(tierName)
                                     .arg(hit.x(), 0, 'f', 1)
                                     .arg(hit.y(), 0, 'f', 1)
                                     .arg(hit.width(), 0, 'f', 1)
                                     .arg(hit.height(), 0, 'f', 1)
                                     .arg(c.width)
                                     .arg(c.height));
                }
                if (visual.isValid() && !visual.isEmpty()) {
                    const bool covers = hit.left() <= visual.left() + 0.51 &&
                                        hit.right() >= visual.right() - 0.51 &&
                                        hit.top() <= visual.top() + 0.51 &&
                                        hit.bottom() >= visual.bottom() - 0.51;
                    if (!covers) {
                        AddViolation(violations, QStringLiteral("hit_misses_visual"), id,
                                     QStringLiteral("%1 HitRect does not cover the visual rect")
                                         .arg(tierName));
                    }
                }
            }
            hitRects.push_back({id, hit});
            controlAudit.append(item);
        }

        for (size_t i = 0; i < hitRects.size(); ++i) {
            for (size_t j = i + 1; j < hitRects.size(); ++j) {
                const QRectF& a = hitRects[i].second;
                const QRectF& b = hitRects[j].second;
                if (a.isEmpty() || b.isEmpty())
                    continue;
                if (PositiveOverlap(a, b)) {
                    AddViolation(
                        violations, QStringLiteral("hit_overlap"), hitRects[i].first,
                        QStringLiteral("%1: overlaps %2").arg(tierName, hitRects[j].first));
                }
                if (tierIsTouch) {
                    const qreal dx =
                        std::max<qreal>({a.left() - b.right(), b.left() - a.right(), 0.0});
                    const qreal dy =
                        std::max<qreal>({a.top() - b.bottom(), b.top() - a.bottom(), 0.0});
                    const qreal gap = std::max(dx, dy);
                    if (gap < kTouchGap - 0.5) {
                        AddViolation(violations, QStringLiteral("hit_gap_below_8"),
                                     hitRects[i].first,
                                     QStringLiteral("%1: gap %2px to %3 (< 8)")
                                         .arg(tierName)
                                         .arg(gap, 0, 'f', 1)
                                         .arg(hitRects[j].first));
                    }
                }
            }
        }
        tierObj["controls"] = controlAudit;
        tierAudits.append(tierObj);
    }

    QJsonObject record;
    record["name"] = QString::fromLatin1(c.name);
    record["width"] = c.width;
    record["height"] = c.height;
    record["resume"] = resume;
    record["expected_mode"] = ExpectedMode(c.width, c.height);
    record["tiers"] = tierAudits;
    record["violations"] = violations;

    QJsonObject form;
    const QRectF hero = screen.HeroRect();
    form["hero_width_fraction"] = std::round(hero.width() / c.width * 1000.0) / 1000.0;
    form["hero_aspect_w_over_h"] =
        hero.height() > 0.0 ? std::round(hero.width() / hero.height() * 1000.0) / 1000.0 : 0.0;
    form["hero_top"] = std::round(hero.top() * 100.0) / 100.0;
    form["cards_side_by_side"] =
        !resume && (std::abs(screen.StageCardRect().top() - screen.ClassicCardRect().top()) < 0.5);
    form["cards_stacked"] =
        !resume && (screen.StageCardRect().bottom() <= screen.ClassicCardRect().top() + 0.5);
    form["cta_after_hero"] = screen.PrimaryRect().top() >= hero.bottom() - 0.5;
    record["form"] = form;
    return record;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const QString platform = QGuiApplication::platformName();
    if (platform != QStringLiteral("offscreen")) {
        std::cerr << "qt_tablet_baseline must run with -platform offscreen (got "
                  << platform.toStdString() << ")\n";
        return 1;
    }

    QString outPath;
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == QStringLiteral("--strict"))
            strictMode = true;
        else if (arg.startsWith(QStringLiteral("--out=")))
            outPath = arg.mid(QStringLiteral("--out=").size());
    }
    if (qEnvironmentVariable("MDS_TABLET_STRICT") == QStringLiteral("1"))
        strictMode = true;
    if (outPath.isEmpty())
        outPath = qEnvironmentVariable("MDS_TABLET_AUDIT_OUT");

    const SizeCase cases[] = {
        {"ipad_10_9_landscape", 1180, 820},      {"ipad_pro_11_landscape", 1194, 834},
        {"ipad_pro_12_9_landscape", 1366, 1024}, {"ipad_mini_landscape", 1133, 744},
        {"android_1280_landscape", 1280, 800},   {"android_1200_landscape", 1200, 800},
        {"ipad_10_9_portrait", 820, 1180},       {"ipad_pro_11_portrait", 834, 1194},
        {"ipad_pro_12_9_portrait", 1024, 1366},  {"ipad_mini_portrait", 744, 1133},
        {"android_1280_portrait", 800, 1280},    {"android_1200_portrait", 800, 1200},
        {"compact_split_590", 590, 760},         {"compact_min_507", 507, 640},
        {"desktop_1600x900", 1600, 900},         {"desktop_1280x720", 1280, 720},
    };

    QJsonArray sizeRecords;
    int auditViolations = 0;
    int gatingViolations = 0;
    int tiersChecked = 0;
    QJsonObject byKind;
    const QStringList gatingKinds = {
        QStringLiteral("tier_mismatch"),         QStringLiteral("hit_empty"),
        QStringLiteral("hit_below_touch_min"),   QStringLiteral("hit_primary_below_48"),
        QStringLiteral("hit_below_pointer_min"), QStringLiteral("hit_out_of_bounds"),
        QStringLiteral("hit_overlap"),           QStringLiteral("hit_gap_below_8"),
        QStringLiteral("hit_misses_visual"),
    };

    {
        StartScreen screen;
        for (const SizeCase& c : cases) {
            for (const bool resume : {false, true}) {
                const QJsonObject record = AuditEntry(screen, c, resume);
                sizeRecords.append(record);
                tiersChecked += record["tiers"].toArray().size();
                const QJsonArray violations = record["violations"].toArray();
                auditViolations += violations.size();
                for (const QJsonValue& v : violations) {
                    const QString kind = v.toObject()["kind"].toString();
                    byKind[kind] = byKind.value(kind).toInt() + 1;
                    const bool gating = gatingKinds.contains(kind);
                    if (gating)
                        ++gatingViolations;
                    if (strictMode && gating) {
                        std::cerr << "STRICT violation [" << kind.toStdString() << "] " << c.name
                                  << (resume ? " resume" : " first-run") << ": "
                                  << v.toObject()["control"].toString().toStdString() << " "
                                  << v.toObject()["detail"].toString().toStdString() << '\n';
                        ++failures;
                    }
                }
            }
        }
        screen.hide();
    }

    // ------------------------------------------------ touch injection (hard checks)
    // A finger tap must reach the real controls at the HitRect centre (not the
    // painted-rect guess) at desktop, landsscape-tablet and portrait-tablet
    // viewports; the touch tier must be in force after a TouchBegin.
    QJsonArray touchRecords;
    {
        StartScreen screen;
        TouchSpy spy;
        QCoreApplication::instance()->installEventFilter(&spy);
        struct TouchCase {
            const char* name;
            int w;
            int h;
        };
        const TouchCase touchCases[] = {
            {"desktop_1600x900", 1600, 900},
            {"tablet_landscape_1180x820", 1180, 820},
            {"tablet_portrait_800x1280", 800, 1280},
        };
        for (const TouchCase& tc : touchCases) {
            screen.resize(tc.w, tc.h);
            screen.SetResumeAvailable(false, {});
            screen.show();
            QCoreApplication::processEvents();

            QJsonObject rec;
            rec["name"] = QString::fromLatin1(tc.name);
            screen.SetLastInputTouch(true);
            QCoreApplication::processEvents();
            rec["tier_before_touch"] = screen.EffectiveHitTier() == HitTier::Touch
                                           ? QStringLiteral("touch")
                                           : QStringLiteral("pointer");
            rec["accept_touch_events"] = screen.testAttribute(Qt::WA_AcceptTouchEvents);
            rec["has_window_handle"] = screen.windowHandle() != nullptr;

            // 1. Primary button (native QPushButton under the primary HitRect).
            int started = 0;
            screen.onStart = [&started] { ++started; };
            spy.reset();
            TouchTap(&screen, screen.HitRect(QStringLiteral("primary")).center());
            rec["primary_tap_activated"] = started == 1;
            rec["primary_events"] = CountsJson(spy.counts);
            rec["tier_after_touch"] = screen.EffectiveHitTier() == HitTier::Touch
                                          ? QStringLiteral("touch")
                                          : QStringLiteral("pointer");
            touchChecks += 1;
            CHECK(started == 1);
            CHECK(screen.EffectiveHitTier() == HitTier::Touch);
            screen.onStart = nullptr;

            // 2. Painted cards are hit-tested in mousePressEvent via HitRect.
            screen.SetInterfaceChoice(0);
            screen.SetLastInputTouch(true);
            spy.reset();
            TouchTap(&screen, screen.HitRect(QStringLiteral("classic")).center());
            rec["classic_card_tap_selected"] = screen.InterfaceChoice() == 1;
            rec["classic_events"] = CountsJson(spy.counts);
            touchChecks += 1;
            CHECK(screen.InterfaceChoice() == 1);
            screen.SetLastInputTouch(true);
            TouchTap(&screen, screen.HitRect(QStringLiteral("stage")).center());
            CHECK(screen.InterfaceChoice() == 0);

            // 3. Remember toggle (painted hit region).
            const bool before = screen.RememberChoice();
            screen.SetLastInputTouch(true);
            spy.reset();
            TouchTap(&screen, screen.HitRect(QStringLiteral("remember")).center());
            rec["remember_tap_toggled"] = screen.RememberChoice() != before;
            rec["remember_events"] = CountsJson(spy.counts);
            touchChecks += 1;
            CHECK(screen.RememberChoice() != before);
            screen.SetRememberChoice(true);

            touchRecords.append(rec);
            screen.hide();
        }
        QCoreApplication::instance()->removeEventFilter(&spy);
    }

    // ------------------------------------------------ overlay routing contract (hard)
    QJsonObject overlayAudit;
    {
        CoachOverlay coach;
        coach.resize(800, 600);
        coach.show();
        QCoreApplication::processEvents();
        const QRectF hole(100, 100, 200, 150);
        coach.SetStep(0, hole);
        QCoreApplication::processEvents();
        overlayAudit["coach_hole_passes_through"] = !coach.AcceptsPointer(hole.center());
        overlayAudit["coach_outside_accepts"] = coach.AcceptsPointer(QPointF(700, 40));
        CHECK(!coach.AcceptsPointer(hole.center()));
        CHECK(coach.AcceptsPointer(QPointF(700, 40)));
        coach.hide();

        ChromeOverlay chrome;
        chrome.resize(800, 600);
        chrome.show();
        QCoreApplication::processEvents();
        bool dockHit = false;
        for (const QRectF& hit : chrome.DockHits()) {
            if (hit.isValid() && !hit.isEmpty()) {
                overlayAudit["chrome_dock_accepts"] = chrome.AcceptsPointer(hit.center());
                CHECK(chrome.AcceptsPointer(hit.center()));
                dockHit = true;
                break;
            }
        }
        overlayAudit["chrome_dock_present"] = dockHit;
        overlayAudit["chrome_empty_area_rejects"] = !chrome.AcceptsPointer(QPointF(500, 500));
        CHECK(dockHit);
        CHECK(!chrome.AcceptsPointer(QPointF(500, 500)));
        chrome.hide();
    }

    QJsonObject summary;
    summary["sizes_checked"] = sizeRecords.size();
    summary["tiers_checked"] = tiersChecked;
    summary["audit_violations"] = auditViolations;
    summary["gating_violations"] = gatingViolations;
    summary["violations_by_kind"] = byKind;
    summary["touch_checks"] = touchChecks;
    summary["hard_failures"] = failures;
    summary["strict"] = strictMode;

    QJsonObject report;
    report["spec"] = QStringLiteral("docs/design/system/TABLET_SPEC.md v1.2 section 6.1");
    report["stage"] = QStringLiteral("stage0-hitrect-tier-audit");
    report["platform"] = platform;
    report["device_pixel_ratio"] = QGuiApplication::primaryScreen()
                                       ? QGuiApplication::primaryScreen()->devicePixelRatio()
                                       : 0.0;
    report["scale_factor_env"] = qEnvironmentVariable("QT_SCALE_FACTOR");
    report["generated_at"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    report["strict"] = strictMode;
    report["sizes"] = sizeRecords;
    report["touch_injection"] = touchRecords;
    report["overlay_routing"] = overlayAudit;
    report["summary"] = summary;
    QJsonArray pending;
    pending.append(QStringLiteral(
        "stage (M3): left rail 84 / dock 340 / transport 78, portrait toolbar/timeline, HUD, sheets, dialogs, timeline row/keyframe HitRect audits"));
    pending.append(QStringLiteral(
        "touch gestures: drag/slider commit once, long-press 450ms secondary with button alternative, two-finger; rotation/split state preservation"));
    pending.append(QStringLiteral(
        "long-text truncation with full-name access, font size floors (body>=14/meta>=12), contrast, light/dark viewport"));
    pending.append(QStringLiteral(
        "visual baseline @DPR 2/@DPR 3 screenshots; Android emulator landscape profile as an optional non-daily gate"));
    pending.append(QStringLiteral(
        "real device: touch precision/latency, OS gestures, soft keyboard/IME, GPU frame time/thermals, mixed-DPI multi-monitor - not provable offscreen; recorded as unverified"));
    report["pending"] = pending;

    const QByteArray json = QJsonDocument(report).toJson(QJsonDocument::Indented);
    if (!outPath.isEmpty()) {
        QDir().mkpath(QFileInfo(outPath).absolutePath());
        QFile file(outPath);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(json);
            file.close();
        } else {
            std::cerr << "cannot write audit: " << outPath.toStdString() << '\n';
            ++failures;
        }
    }
    std::cout << "TABLET_AUDIT_JSON_BEGIN\n" << json.constData() << "\nTABLET_AUDIT_JSON_END\n";

    std::cout << "tablet baseline: sizes=" << sizeRecords.size() << " tiers=" << tiersChecked
              << " audit_violations=" << auditViolations
              << " gating_violations=" << gatingViolations << " touch_checks=" << touchChecks
              << " hard_failures=" << failures << " strict=" << (strictMode ? "true" : "false")
              << " dpr="
              << (QGuiApplication::primaryScreen()
                      ? QGuiApplication::primaryScreen()->devicePixelRatio()
                      : 0.0)
              << '\n';
    return failures == 0 ? 0 : 1;
}
