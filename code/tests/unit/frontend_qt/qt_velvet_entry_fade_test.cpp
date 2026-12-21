// W-578 / W787 hero -> right panel Ink fade band, revision v1.2
// (HERO_FADE_TRANSITION_SPEC_v1.2.md; CTO W787 / CTO_REVIEW_V12.md).
// Independent regression at StartScreen level (offscreen, real Qt raster
// painting). The implementation exposes the geometry oracle
// (ComputeHeroFadeGeometry / HeroFadeAlpha) and the per-widget before/after
// switch (SetHeroFadeEnabled) so the same widget state renders with and without
// the band.
//
// v1.2 covered:
//  - geometry: m=max(8,0.012W); oldX0=hero.x+0.94W+m; oldWidth=copyLeft-oldX0;
//    x0=max(hero.x+0.62W, copyLeft-2*oldWidth); xPeak=hero.right; xEnd=copyLeft;
//    peakAlpha=1.0. 1600x900 band 423..518px, 1280x800 band 152..185px
//    (1.8-2.2x the v1.0 band); wide viewports capped at 0.62W so the face core
//    stays untouched.
//  - alpha: rise A*smoothstep(t)^2; fall A*(1-e(t)) with e the C1
//    trapezoid-velocity ease (a=0.20, m=1.25); 0 at/outside x0 and xEnd;
//    alpha(xPeak)=1.0 and alpha(xPeak-1px)>=0.98 (no crop-edge remnant).
//  - softness: adjacent column alpha step <=0.03 (float and 8-bit) for the two
//    main viewports 1600x900/1280x800 and <=0.06 for the other five mandatory
//    viewports; 8-bit plateau runs (alpha8 16..240 <=3, 9..249 <=4).
//  - pixels: face-protection bbox x20-60%W/y15-50%H is byte-identical before/
//    after; so are the left-side anchors (left hand/heart/mic/left star/brooch)
//    and every column with alpha8==0 (in particular x<x0 and x>=copyLeft);
//    allowed right-side anchors (right star ring, right earphone, right hand)
//    are quantified against the v1.2 spec table. Peak columns (alpha8==255)
//    are full Ink (#0A060B) in the band region -> no image remnant at hero.right.
//  - no new hard edge at x0/hero.right/copyLeft: column-mean luminance step
//    growth <= 2/255 versus the band-off baseline.
//  - narrow/portrait (w<=900 or w<h) and missing hero: band-on == band-off.
//  - DPR: 1600x900 and 1280x800 at 1.25/1.5, plus tablet 1280x837 at DPR 3
//    (3840x2511): copy column / left of band / face box stay pixel-identical.
// Evidence (before/after PNGs incl. DPR PNGs, alpha CSV, metrics JSON) is
// written next to the binary under velvet-entry-fade/ (copied to
// out/evidence/w787-fade/ui-dev/).
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegion>
#include <QStringList>
#include <QTextStream>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace mikudancestudio::qt::velvet;

namespace {

int gPass = 0;
std::vector<QString> gFailures;

void Check(bool ok, const QString& name, const QString& detail = {}) {
    if (ok) {
        ++gPass;
        return;
    }
    const QString line =
        detail.isEmpty() ? name : name + QStringLiteral(" [") + detail + QStringLiteral("]");
    gFailures.push_back(line);
    QTextStream(stdout) << "FAIL " << line << "\n";
}

constexpr qreal kPeakAlpha = 1.0;
constexpr qreal kMaxStepMain = 0.03;  // 1600x900, 1280x800 (CTO W787)
constexpr qreal kMaxStepOther = 0.06; // remaining mandatory viewports
constexpr int kInkR = 0x0A;
constexpr int kInkG = 0x06;
constexpr int kInkB = 0x0B;
constexpr qreal kFaceXLo = 0.20;
constexpr qreal kFaceXHi = 0.60;
constexpr qreal kFaceYLo = 0.15;
constexpr qreal kFaceYHi = 0.50;

struct Oracle {
    qreal x0 = 0.0;
    qreal xPeak = 0.0;
    qreal xEnd = 0.0;
    qreal peakAlpha = kPeakAlpha;
};

qreal Smooth(qreal t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// v1.2 rise: smoothstep(t)^2 (gently starts, zero slope at both ends).
qreal RiseShape(qreal t) {
    const qreal s = Smooth(t);
    return s * s;
}

// v1.2 fall ease: C1 trapezoid-velocity ramp, a=0.20, m=1.25.
qreal EaseFall(qreal t) {
    t = std::clamp(t, 0.0, 1.0);
    constexpr qreal a = 0.20;
    constexpr qreal m = 1.0 / (1.0 - a);
    if (t <= a)
        return m * t * t / (2.0 * a);
    if (t < 1.0 - a)
        return m * (t - a / 2.0);
    return 1.0 - m * (1.0 - t) * (1.0 - t) / (2.0 * a);
}

Oracle ExpectedGeometry(const QRectF& hero, qreal copyLeft) {
    Oracle o;
    const qreal w = hero.width();
    const qreal margin = std::max<qreal>(8.0, 0.012 * w);
    const qreal oldX0 = hero.x() + 0.94 * w + margin;
    const qreal oldWidth = copyLeft - oldX0;
    o.x0 = std::max(hero.x() + 0.62 * w, copyLeft - 2.0 * oldWidth);
    o.xPeak = hero.x() + w;
    o.xEnd = copyLeft;
    o.peakAlpha = kPeakAlpha;
    return o;
}

qreal ExpectedAlpha(qreal x, const Oracle& o) {
    if (x <= o.x0 || x >= o.xEnd || o.xPeak <= o.x0 || o.xEnd <= o.xPeak)
        return 0.0;
    if (x < o.xPeak)
        return o.peakAlpha * RiseShape((x - o.x0) / (o.xPeak - o.x0));
    return o.peakAlpha * (1.0 - EaseFall((x - o.xPeak) / (o.xEnd - o.xPeak)));
}

// Max |alpha(x+1) - alpha(x)| over consecutive integer pixel columns, sampled
// at column centres (the implementation paints column x with alpha at x+0.5).
qreal MaxAdjacentStepFloat(const Oracle& o) {
    const int from = int(std::floor(o.x0)) - 2;
    const int to = int(std::ceil(o.xEnd)) + 2;
    qreal maxStep = 0.0;
    for (int x = from; x < to; ++x) {
        const qreal a = ExpectedAlpha(x + 0.5, o);
        const qreal b = ExpectedAlpha(x + 1.5, o);
        maxStep = std::max(maxStep, qAbs(b - a));
    }
    return maxStep;
}

// Left-side / face protected boxes (asset fractions of the hero frame). All of
// them end at or before 64.4%W, so with x0 >= 62%W and 8-bit rounding their
// columns carry alpha8 == 0 in every viewport. They must stay pixel-identical.
struct ProtectedBox {
    const char* name;
    qreal x0;
    qreal y0;
    qreal x1;
    qreal y1;
};
const ProtectedBox kProtectedBoxes[] = {
    {"face-eyes-mouth", 0.29, 0.23, 0.59, 0.40}, {"left-hand", 0.163, 0.503, 0.33, 0.717},
    {"heart", 0.24, 0.464, 0.285, 0.50},         {"brooch", 0.497, 0.602, 0.644, 0.718},
    {"mic", 0.28, 0.365, 0.468, 0.456},          {"left-star", 0.113, 0.175, 0.164, 0.248},
};

double Luma(QRgb p) {
    return 0.2126 * qRed(p) + 0.7152 * qGreen(p) + 0.0722 * qBlue(p);
}

struct Viewport {
    int w;
    int h;
    bool mandatory; // one of the seven v1.2 mandatory viewports
    bool main;      // 1600x900 / 1280x800: alpha step gate <= 0.03
    // Quantified allowed right-side anchors (spec v1.2 §5): alpha at the
    // right star-ring right edge (70.3%W), right earphone right edge (71.3%W),
    // right-hand centre (79.1%W) and right-hand right edge (91.2%W).
    qreal starRightAlpha;
    qreal earRightAlpha;
    qreal handCentreAlpha;
    qreal handRightAlpha;
    // Band-width window for the two main viewports (px); 0/0 = no window gate.
    qreal minBand;
    qreal maxBand;
};
const Viewport kViewports[] = {
    {1600, 900, true, true, 0.0041, 0.0077, 0.1288, 0.7108, 423.0, 518.0},
    {1280, 800, true, true, 0.0000, 0.0000, 0.0000, 0.2246, 152.0, 185.0},
    {1800, 900, true, false, 0.0150, 0.0226, 0.1808, 0.7464, 0.0, 0.0},
    {2520, 1080, true, false, 0.0150, 0.0226, 0.1808, 0.7464, 0.0, 0.0},
    {2160, 1080, true, false, 0.0150, 0.0226, 0.1808, 0.7464, 0.0, 0.0},
    {1024, 768, true, false, 0.0000, 0.0000, 0.0000, 0.0764, 0.0, 0.0},
    {1180, 820, true, false, 0.0000, 0.0000, 0.0000, 0.0676, 0.0, 0.0},
    // Not in the mandatory list; geometry/alpha are still checked by formula.
    {1024, 576, false, false, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0},
};

QRect LogicalBox(const QRectF& hero, qreal x0, qreal y0, qreal x1, qreal y1, int w, int h) {
    const int l = std::max(0, int(std::floor(hero.x() + x0 * hero.width())));
    const int t = std::max(0, int(std::floor(hero.top() + y0 * hero.height())));
    const int r = std::min(w, int(std::ceil(hero.x() + x1 * hero.width())));
    const int b = std::min(h, int(std::ceil(hero.top() + y1 * hero.height())));
    return QRect(l, t, std::max(0, r - l), std::max(0, b - t));
}

int ChangedIn(const QImage& before, const QImage& after, const QRect& rawRect) {
    const QRect rect = rawRect.intersected(before.rect());
    int n = 0;
    for (int y = rect.top(); y <= rect.bottom(); ++y) {
        const QRgb* lb = reinterpret_cast<const QRgb*>(before.constScanLine(y));
        const QRgb* la = reinterpret_cast<const QRgb*>(after.constScanLine(y));
        for (int x = rect.left(); x <= rect.right(); ++x)
            if (lb[x] != la[x])
                ++n;
    }
    return n;
}

// Renders the widget at a fractional device-pixel-ratio into an image (the
// offscreen QPA used by CTest does not give us a DPR-scaled backing store).
QImage RenderAtDpr(QWidget& widget, qreal dpr) {
    const QSize px(int(std::ceil(widget.width() * dpr)), int(std::ceil(widget.height() * dpr)));
    QImage image(px, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    p.scale(dpr, dpr);
    widget.render(&p, QPoint(), QRegion(), QWidget::RenderFlags());
    p.end();
    return image.convertToFormat(QImage::Format_RGB32);
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QDir out(QCoreApplication::applicationDirPath() + QStringLiteral("/velvet-entry-fade"));
    out.mkpath(QStringLiteral("."));
    const QString heroPath = QDir(QCoreApplication::applicationDirPath())
                                 .filePath(QStringLiteral("../../res/assets/entry/character.png"));
    const bool haveHero = QFile::exists(heroPath);
    Check(haveHero, QStringLiteral("runtime temporary hero at res/assets/entry/character.png"),
          heroPath);
    QTextStream(stdout) << "qt_velvet_entry_fade v1.2 hero=" << heroPath
                        << " exists=" << (haveHero ? "yes" : "no") << "\n";

    QJsonArray metrics;
    QStringList csvRows;

    for (const Viewport& v : kViewports) {
        const QString tag = QStringLiteral("%1x%2").arg(v.w).arg(v.h);
        StartScreen start;
        Check(start.HeroFadeEnabled(), QStringLiteral("fade band is on by default"));
        if (haveHero)
            start.SetHeroImage(heroPath);
        start.resize(v.w, v.h);
        start.show();
        QApplication::processEvents();
        Check(start.HeroAvailable(), tag + QStringLiteral(": hero loaded"));
        const QRectF hero = start.HeroRect();
        const qreal copyLeft = start.CopyLeft();
        const Oracle expected = ExpectedGeometry(hero, copyLeft);
        const HeroFadeGeometry g = ComputeHeroFadeGeometry(hero, copyLeft);
        const qreal bandWidth = g.xEnd - g.x0;
        const qreal oldX0 =
            hero.x() + 0.94 * hero.width() + std::max<qreal>(8.0, 0.012 * hero.width());
        const qreal oldBandWidth = copyLeft - oldX0;
        const qreal widthRatio = oldBandWidth > 0 ? bandWidth / oldBandWidth : 0.0;

        // --- seam geometry oracle (v1.2) ---
        Check(qAbs(g.x0 - expected.x0) < 1e-6 && qAbs(g.xPeak - expected.xPeak) < 1e-6 &&
                  qAbs(g.xEnd - expected.xEnd) < 1e-6 && qAbs(g.peakAlpha - kPeakAlpha) < 1e-9,
              tag + QStringLiteral(": v1.2 geometry x0=max(hero.x+0.62W, copyLeft-2*oldWidth), "
                                   "xPeak=hero.right, xEnd=copyLeft, peakAlpha=1.0"),
              QStringLiteral("api=(%1,%2,%3,%4) expected=(%5,%6,%7,%8)")
                  .arg(g.x0, 0, 'f', 4)
                  .arg(g.xPeak, 0, 'f', 4)
                  .arg(g.xEnd, 0, 'f', 4)
                  .arg(g.peakAlpha, 0, 'f', 4)
                  .arg(expected.x0, 0, 'f', 4)
                  .arg(expected.xPeak, 0, 'f', 4)
                  .arg(expected.xEnd, 0, 'f', 4)
                  .arg(expected.peakAlpha, 0, 'f', 4));
        Check(g.xPeak > g.x0 && g.xEnd > g.xPeak,
              tag + QStringLiteral(": band has a rising and a falling segment"),
              QStringLiteral("x0=%1 xPeak=%2 xEnd=%3")
                  .arg(g.x0, 0, 'f', 2)
                  .arg(g.xPeak, 0, 'f', 2)
                  .arg(g.xEnd, 0, 'f', 2));
        Check(copyLeft > hero.right() + 0.75,
              tag + QStringLiteral(": copy column starts right of the hero"),
              QStringLiteral("heroRight=%1 copyLeft=%2")
                  .arg(hero.right(), 0, 'f', 2)
                  .arg(copyLeft, 0, 'f', 2));
        // v1.2 face protection: x0 never crosses the 0.62W cap and therefore
        // always starts right of the face-protection box (x20-60%W).
        Check(g.x0 >= hero.x() + 0.62 * hero.width() - 1e-9,
              tag + QStringLiteral(": x0 respects the 0.62W face-protection cap"),
              QStringLiteral("x0=%1 cap=%2")
                  .arg(g.x0, 0, 'f', 3)
                  .arg(hero.x() + 0.62 * hero.width(), 0, 'f', 3));
        Check(g.x0 > hero.x() + kFaceXHi * hero.width(),
              tag + QStringLiteral(": band starts right of the face-protection box (x<=60%W)"));

        // --- v1.2 band-width gates (main viewports) ---
        if (v.main) {
            Check(bandWidth >= v.minBand && bandWidth <= v.maxBand,
                  tag + QStringLiteral(": v1.2 band width in the CTO window [%1, %2]px")
                            .arg(v.minBand, 0, 'f', 0)
                            .arg(v.maxBand, 0, 'f', 0),
                  QStringLiteral("bandWidth=%1").arg(bandWidth, 0, 'f', 2));
            Check(widthRatio >= 1.8 && widthRatio <= 2.2,
                  tag + QStringLiteral(": v1.2 band is 1.8-2.2x the v1.0 band"),
                  QStringLiteral("ratio=%1 (old=%2)")
                      .arg(widthRatio, 0, 'f', 3)
                      .arg(oldBandWidth, 0, 'f', 2));
        }

        // --- alpha oracle ---
        Check(HeroFadeAlpha(g.x0 - 1.0, g) == 0.0 && HeroFadeAlpha(g.x0, g) == 0.0 &&
                  HeroFadeAlpha(g.xEnd, g) == 0.0 && HeroFadeAlpha(g.xEnd + 1.0, g) == 0.0,
              tag + QStringLiteral(": alpha is 0 at and outside x0/xEnd"));
        Check(qAbs(HeroFadeAlpha(g.xPeak, g) - kPeakAlpha) < 1e-9,
              tag + QStringLiteral(": alpha at xPeak (hero.right) equals 1.0"),
              QString::number(HeroFadeAlpha(g.xPeak, g), 'f', 6));
        const qreal alphaPeakMinus1 = HeroFadeAlpha(g.xPeak - 1.0, g);
        Check(alphaPeakMinus1 >= 0.98,
              tag + QStringLiteral(": alpha at hero.right-1px is >= 0.98 (no crop-edge remnant)"),
              QString::number(alphaPeakMinus1, 'f', 6));
        bool monotonic = true;
        qreal prev = -1.0;
        const int samples = 600;
        for (int i = 0; i <= samples; ++i) {
            const qreal x = g.x0 + (g.xPeak - g.x0) * i / samples;
            const qreal a = HeroFadeAlpha(x, g);
            if (a < prev - 1e-12)
                monotonic = false;
            prev = a;
        }
        prev = 2.0;
        for (int i = 0; i <= samples; ++i) {
            const qreal x = g.xPeak + (g.xEnd - g.xPeak) * i / samples;
            const qreal a = HeroFadeAlpha(x, g);
            if (a > prev + 1e-12)
                monotonic = false;
            prev = a;
        }
        Check(monotonic, tag + QStringLiteral(": alpha rises then falls monotonically"));
        // Endpoint / knee continuity: zero slope at x0/xEnd/xPeak; C1 knee at
        // the 20% trapezoid breakpoints of the fall.
        const qreal eps = 0.01;
        const qreal dStart = qAbs(HeroFadeAlpha(g.x0 + eps, g)) / eps;
        const qreal dEnd = qAbs(HeroFadeAlpha(g.xEnd - eps, g)) / eps;
        const qreal dPeakRise = qAbs(kPeakAlpha - HeroFadeAlpha(g.xPeak - eps, g)) / eps;
        const qreal dPeakFall = qAbs(kPeakAlpha - HeroFadeAlpha(g.xPeak + eps, g)) / eps;
        const qreal fall = g.xEnd - g.xPeak;
        const qreal kneeA = g.xPeak + 0.20 * fall;
        const qreal kneeB = g.xPeak + 0.80 * fall;
        const qreal kneeJumpA =
            qAbs(HeroFadeAlpha(kneeA + 1e-6, g) - HeroFadeAlpha(kneeA - 1e-6, g));
        const qreal kneeJumpB =
            qAbs(HeroFadeAlpha(kneeB + 1e-6, g) - HeroFadeAlpha(kneeB - 1e-6, g));
        Check(dStart < 0.01 && dEnd < 0.01 && dPeakRise < 0.01 && dPeakFall < 0.01 &&
                  kneeJumpA < 1e-5 && kneeJumpB < 1e-5,
              tag + QStringLiteral(": zero slope at the endpoints/peak and C1 knee continuity"),
              QStringLiteral("dStart=%1 dEnd=%2 dPeakRise=%3 dPeakFall=%4 kneeA=%5 kneeB=%6")
                  .arg(dStart, 0, 'g', 3)
                  .arg(dEnd, 0, 'g', 3)
                  .arg(dPeakRise, 0, 'g', 3)
                  .arg(dPeakFall, 0, 'g', 3)
                  .arg(kneeJumpA, 0, 'g', 3)
                  .arg(kneeJumpB, 0, 'g', 3));
        qreal maxFormulaErr = 0.0;
        const int xa = int(std::ceil(g.x0));
        const int xb = int(std::ceil(g.xEnd));
        for (int x = xa - 2; x <= xb + 2; ++x) {
            const qreal a = HeroFadeAlpha(x + 0.5, g);
            maxFormulaErr = std::max(maxFormulaErr, qAbs(a - ExpectedAlpha(x + 0.5, expected)));
        }
        Check(maxFormulaErr < 1e-9,
              tag + QStringLiteral(": per-pixel column alpha matches the v1.2 formula"),
              QString::number(maxFormulaErr, 'g', 3));

        // 8-bit column alpha as painted (column centre x+0.5, qRound(a*255)).
        QVector<int> a8(v.w, 0);
        for (int x = 0; x < v.w; ++x) {
            const qreal a = HeroFadeAlpha(x + 0.5, g);
            a8[x] = a <= 0.0 ? 0 : qRound(a * 255.0);
        }
        const qreal maxStepFloat = MaxAdjacentStepFloat(expected);
        qreal maxStep8 = 0.0;
        for (int x = xa - 1; x < xb; ++x) {
            const int left = (x >= 0 && x < v.w) ? a8[x] : 0;
            const int right = (x + 1 >= 0 && x + 1 < v.w) ? a8[x + 1] : 0;
            maxStep8 = std::max(maxStep8, qAbs(right - left) / 255.0);
        }
        const qreal stepGate = v.main ? kMaxStepMain : kMaxStepOther;
        if (v.mandatory) {
            Check(maxStepFloat <= stepGate + 1e-9,
                  tag + QStringLiteral(": adjacent column alpha step (float) <= %1")
                            .arg(stepGate, 0, 'f', 2),
                  QStringLiteral("maxStep=%1").arg(maxStepFloat, 0, 'f', 5));
            Check(maxStep8 <= stepGate + 1e-9,
                  tag + QStringLiteral(": adjacent column alpha step (8-bit) <= %1")
                            .arg(stepGate, 0, 'f', 2),
                  QStringLiteral("maxStep8=%1").arg(maxStep8, 0, 'f', 5));
        } else {
            QTextStream(stdout) << "NON-MANDATORY " << tag << " maxAdjacentAlphaStepFloat="
                                << QString::number(maxStepFloat, 'f', 5)
                                << " maxAdjacentAlphaStep8=" << QString::number(maxStep8, 'f', 5)
                                << " (not one of the seven mandatory viewports; observation)\n";
        }
        // 8-bit plateau runs: mid alpha8 16..240 <=3 columns, wider 9..249 <=4
        // columns (spec v1.2 §6 proxy check; the flatter ends are the formula's
        // zero-slope endpoints, not banding in the visible ramp).
        int midRun = 0;
        int wideRun = 0;
        {
            int cur = 0;
            int prevV = -1;
            for (int x = xa; x < xb; ++x) {
                const int av = a8[x];
                if (av >= 16 && av <= 240) {
                    cur = (av == prevV) ? cur + 1 : 1;
                    prevV = av;
                    midRun = std::max(midRun, cur);
                } else {
                    prevV = -1;
                    cur = 0;
                }
            }
            cur = 0;
            prevV = -1;
            for (int x = xa; x < xb; ++x) {
                const int av = a8[x];
                if (av >= 9 && av <= 249) {
                    cur = (av == prevV) ? cur + 1 : 1;
                    prevV = av;
                    wideRun = std::max(wideRun, cur);
                } else {
                    prevV = -1;
                    cur = 0;
                }
            }
        }
        if (v.mandatory) {
            Check(midRun <= 3 && wideRun <= 4,
                  tag + QStringLiteral(
                            ": 8-bit alpha plateau runs stay short (16..240 <=3, 9..249 <=4)"),
                  QStringLiteral("midRun=%1 wideRun=%2").arg(midRun).arg(wideRun));
        }

        // --- real paint: band off vs band on, same widget state ---
        start.SetHeroFadeEnabled(false);
        QApplication::processEvents();
        const QImage before = start.grab().toImage().convertToFormat(QImage::Format_RGB32);
        start.SetHeroFadeEnabled(true);
        QApplication::processEvents();
        Check(start.HeroFadeEnabled(), tag + QStringLiteral(": band re-enabled via seam"));
        const QImage after = start.grab().toImage().convertToFormat(QImage::Format_RGB32);
        before.save(out.filePath(QStringLiteral("before-%1.png").arg(tag)));
        after.save(out.filePath(QStringLiteral("after-%1.png").arg(tag)));
        if (before.size() != QSize(v.w, v.h) || after.size() != QSize(v.w, v.h)) {
            Check(false, tag + QStringLiteral(": grab pixel size equals logical size (DPR 1)"),
                  QStringLiteral("%1x%2 vs %3x%4")
                      .arg(before.width())
                      .arg(before.height())
                      .arg(v.w)
                      .arg(v.h));
            continue;
        }

        // --- per-pixel / per-column analysis ---
        int diffPixels = 0;
        int maxChannelDiff = 0;
        int firstChanged = -1;
        int lastChanged = -1;
        int changedInZeroAlpha = 0;
        int changedOverCopyLeft = 0;
        int brightened = 0;
        int overshoot = 0;
        const int copyStartCol = int(std::ceil(copyLeft));
        QVector<double> lumaBefore(v.w, 0.0);
        QVector<double> lumaAfter(v.w, 0.0);
        QVector<double> derived(v.w, -1.0); // median derived alpha per column
        int validCols = 0;
        for (int x = 0; x < v.w; ++x) {
            std::vector<double> samples;
            double sumB = 0.0;
            double sumA = 0.0;
            for (int y = 0; y < v.h; ++y) {
                const QRgb pb = before.pixel(x, y);
                const QRgb pa = after.pixel(x, y);
                const double lb = Luma(pb);
                const double la = Luma(pa);
                sumB += lb;
                sumA += la;
                if (pb == pa)
                    continue;
                ++diffPixels;
                maxChannelDiff =
                    std::max({maxChannelDiff, qAbs(qRed(pa) - qRed(pb)),
                              qAbs(qGreen(pa) - qGreen(pb)), qAbs(qBlue(pa) - qBlue(pb))});
                firstChanged = firstChanged < 0 ? x : std::min(firstChanged, x);
                lastChanged = std::max(lastChanged, x);
                if (a8[x] == 0)
                    ++changedInZeroAlpha;
                if (x >= copyStartCol)
                    ++changedOverCopyLeft;
                if (la > lb + 0.01)
                    ++brightened;
                const int b[3] = {qRed(pb), qGreen(pb), qBlue(pb)};
                const int f[3] = {qRed(pa), qGreen(pa), qBlue(pa)};
                const int ink[3] = {kInkR, kInkG, kInkB};
                for (int c = 0; c < 3; ++c) {
                    // A source-over Ink blend moves each channel from the
                    // band-off value towards Ink and never past it. (Ink is
                    // slightly lighter than pure black in R/B, so "only
                    // darkens" is not universally true near the black floor.)
                    if (f[c] < std::min(b[c], ink[c]) - 1 || f[c] > std::max(b[c], ink[c]) + 1)
                        ++overshoot;
                    if (qAbs(b[c] - ink[c]) >= 48)
                        samples.push_back(double(b[c] - f[c]) / double(b[c] - ink[c]));
                }
            }
            lumaBefore[x] = sumB / v.h;
            lumaAfter[x] = sumA / v.h;
            if (samples.size() >= 8) {
                std::sort(samples.begin(), samples.end());
                derived[x] = samples[samples.size() / 2];
                ++validCols;
            }
        }
        Check(diffPixels > 0 && firstChanged >= xa && lastChanged < xb,
              tag + QStringLiteral(": painted columns stay inside [x0,xEnd)"),
              QStringLiteral("changed=%1 cols %2..%3 band cols %4..%5")
                  .arg(diffPixels)
                  .arg(firstChanged)
                  .arg(lastChanged)
                  .arg(xa)
                  .arg(xb - 1));
        Check(changedInZeroAlpha == 0,
              tag + QStringLiteral(
                        ": columns with alpha==0 are pixel-identical (incl. x<=x0, x>=xEnd)"),
              QStringLiteral("changed pixels in zero-alpha columns=%1").arg(changedInZeroAlpha));
        Check(changedOverCopyLeft == 0,
              tag + QStringLiteral(": x>=copyLeft right column is pixel-identical (contrast kept)"),
              QStringLiteral("changed pixels=%1").arg(changedOverCopyLeft));
        Check(overshoot == 0,
              tag + QStringLiteral(": every changed pixel is a source-over Ink blend "
                                   "(moves towards Ink, never past it)"),
              QStringLiteral("overshoot=%1 brightened=%2").arg(overshoot).arg(brightened));

        // v1.2 face-protection bbox (x20-60%W / y15-50%H): pixel-identical.
        const QRect faceRect = LogicalBox(hero, kFaceXLo, kFaceYLo, kFaceXHi, kFaceYHi, v.w, v.h);
        const int faceChanged =
            faceRect.isValid() && !faceRect.isEmpty() ? ChangedIn(before, after, faceRect) : -1;
        Check(faceRect.width() > 0 && faceRect.height() > 0 && faceChanged == 0,
              tag + QStringLiteral(": face-protection bbox x20-60%W/y15-50%H is pixel-identical"),
              QStringLiteral("rect=%1,%2 %3x%4 changed=%5")
                  .arg(faceRect.x())
                  .arg(faceRect.y())
                  .arg(faceRect.width())
                  .arg(faceRect.height())
                  .arg(faceChanged));
        // Left-side anchors (face/left hand/heart/mic/left star/brooch) stay
        // pixel-identical in every mandatory viewport.
        int protectedChanged = 0;
        for (const ProtectedBox& box : kProtectedBoxes) {
            const QRect r = LogicalBox(hero, box.x0, box.y0, box.x1, box.y1, v.w, v.h);
            const int n = ChangedIn(before, after, r);
            protectedChanged += n;
            if (v.mandatory)
                Check(r.width() > 0 && r.height() > 0 && n == 0,
                      tag +
                          QStringLiteral(": protected anchor %1 is pixel-identical").arg(box.name),
                      QStringLiteral("changed=%1").arg(n));
        }

        // v1.2 allowed right-side anchors: quantify against the spec §5 table
        // (right star ring right edge 70.3%W, right earphone 71.3%W, right-hand
        // centre 79.1%W, right-hand right edge 91.2%W).
        const qreal starRight = HeroFadeAlpha(hero.x() + 0.703 * hero.width(), g);
        const qreal earRight = HeroFadeAlpha(hero.x() + 0.713 * hero.width(), g);
        const qreal handCentre = HeroFadeAlpha(hero.x() + 0.791 * hero.width(), g);
        const qreal handRight = HeroFadeAlpha(hero.x() + 0.912 * hero.width(), g);
        if (v.mandatory) {
            Check(qAbs(starRight - v.starRightAlpha) < 0.002 &&
                      qAbs(earRight - v.earRightAlpha) < 0.002 &&
                      qAbs(handCentre - v.handCentreAlpha) < 0.002 &&
                      qAbs(handRight - v.handRightAlpha) < 0.002,
                  tag + QStringLiteral(": allowed right-side anchors match the v1.2 spec table"),
                  QStringLiteral("star=%1/%2 ear=%3/%4 handC=%5/%6 handR=%7/%8")
                      .arg(starRight, 0, 'f', 4)
                      .arg(v.starRightAlpha, 0, 'f', 4)
                      .arg(earRight, 0, 'f', 4)
                      .arg(v.earRightAlpha, 0, 'f', 4)
                      .arg(handCentre, 0, 'f', 4)
                      .arg(v.handCentreAlpha, 0, 'f', 4)
                      .arg(handRight, 0, 'f', 4)
                      .arg(v.handRightAlpha, 0, 'f', 4));
        }

        // hero.right crop-edge remnant: the peak column (and every column with
        // 8-bit alpha 255) must be full Ink in the band region -> no image
        // remnant / vertical hard edge at the old crop line.
        int peakInkColumns = 0;
        int peakInkMismatch = 0;
        const int yFrom = std::min(v.h, 72);
        const int yTo = std::max(yFrom, v.h - 72);
        for (int x = xa; x < xb; ++x) {
            if (a8[x] != 255)
                continue;
            ++peakInkColumns;
            for (int y = yFrom; y < yTo; ++y) {
                const QRgb p = after.pixel(x, y);
                if (qRed(p) != kInkR || qGreen(p) != kInkG || qBlue(p) != kInkB)
                    ++peakInkMismatch;
            }
        }
        const int peakCol = std::clamp(int(std::floor(g.xPeak)), 0, v.w - 1);
        Check(peakInkColumns > 0 && peakInkMismatch == 0 && a8[peakCol] == 255,
              tag + QStringLiteral(": hero.right peak columns are full Ink (no image remnant)"),
              QStringLiteral("peakCol=%1 a8=%2 inkCols=%3 mismatch=%4")
                  .arg(peakCol)
                  .arg(a8[peakCol])
                  .arg(peakInkColumns)
                  .arg(peakInkMismatch));

        // Re-derived alpha versus the 8-bit formula alpha.
        qreal maxDerivedErr = 0.0;
        int derivedCols = 0;
        int worstCol = -1;
        qreal maxDerivedStep = 0.0;
        qreal prevDerived = -1.0;
        for (int x = 0; x < v.w; ++x) {
            if (a8[x] <= 0 || derived[x] < 0.0)
                continue;
            const qreal err = qAbs(derived[x] - a8[x] / 255.0);
            if (err > maxDerivedErr) {
                maxDerivedErr = err;
                worstCol = x;
            }
            if (prevDerived >= 0.0)
                maxDerivedStep = std::max(maxDerivedStep, qAbs(derived[x] - prevDerived));
            prevDerived = derived[x];
            ++derivedCols;
        }
        if (worstCol >= 0 && maxDerivedErr > 0.02 && v.mandatory) {
            QTextStream(stdout) << "derived-alpha outlier " << tag << " col=" << worstCol
                                << " a8=" << a8[worstCol] << " expected=" << (a8[worstCol] / 255.0)
                                << " derived=" << derived[worstCol] << "\n";
        }
        if (v.mandatory) {
            Check(derivedCols >= 8 && maxDerivedErr <= 0.02,
                  tag + QStringLiteral(": rendered alpha (re-derived from before/after pixels) "
                                       "matches the formula within 0.02"),
                  QStringLiteral("columns=%1 maxErr=%2")
                      .arg(derivedCols)
                      .arg(maxDerivedErr, 0, 'f', 5));
        } else {
            QTextStream(stdout) << "NON-MANDATORY " << tag << " derivedAlphaColumns=" << derivedCols
                                << " maxErr=" << QString::number(maxDerivedErr, 'f', 5)
                                << " (not one of the seven mandatory viewports; observation)\n";
        }

        // No new hard edge: column-mean luminance step at the band boundaries
        // does not grow versus the same boundary with the band off.
        const int boundaries[] = {xa, int(std::floor(g.xPeak)), int(std::ceil(g.xPeak)),
                                  int(std::floor(g.xEnd)), xb};
        double maxStepGrowth = -1e9;
        double boundaryBefore = 0.0;
        double boundaryAfter = 0.0;
        int worstBoundary = -1;
        for (int b : boundaries) {
            if (b <= 0 || b >= v.w)
                continue;
            const double sb = qAbs(lumaBefore[b] - lumaBefore[b - 1]);
            const double sa = qAbs(lumaAfter[b] - lumaAfter[b - 1]);
            if (sa - sb > maxStepGrowth) {
                maxStepGrowth = sa - sb;
                boundaryBefore = sb;
                boundaryAfter = sa;
                worstBoundary = b;
            }
        }
        Check(maxStepGrowth <= 2.0,
              tag + QStringLiteral(": no new hard edge at x0/hero.right/copyLeft "
                                   "(column-mean luminance step grows <= 2/255)"),
              QStringLiteral("worst boundary x=%1 before=%2 after=%3 growth=%4")
                  .arg(worstBoundary)
                  .arg(boundaryBefore, 0, 'f', 3)
                  .arg(boundaryAfter, 0, 'f', 3)
                  .arg(maxStepGrowth, 0, 'f', 3));

        // Column-mean luminance smoothness inside the band: largest adjacent
        // step of the after-column mean (reported; this is the visible-ramp
        // banding evidence requested by CTO W787 in addition to the alpha
        // plateau statistics).
        double maxAfterLumaStep = 0.0;
        for (int x = xa; x < xb; ++x) {
            maxAfterLumaStep = std::max(maxAfterLumaStep, qAbs(lumaAfter[x] - lumaAfter[x - 1]));
        }

        QTextStream(stdout) << "viewport " << tag << " hero=" << hero.left() << "," << hero.top()
                            << " " << hero.width() << "x" << hero.height()
                            << " copyLeft=" << copyLeft << " x0=" << g.x0 << " xPeak=" << g.xPeak
                            << " bandWidth=" << bandWidth << " widthRatio=" << widthRatio
                            << " maxStepF=" << maxStepFloat << " maxStep8=" << maxStep8
                            << " alphaPeak=" << HeroFadeAlpha(g.xPeak, g)
                            << " alphaPeakMinus1=" << alphaPeakMinus1
                            << " peakInkCols=" << peakInkColumns
                            << " peakInkMismatch=" << peakInkMismatch
                            << " faceChanged=" << faceChanged
                            << " protectedChanged=" << protectedChanged
                            << " firstChanged=" << firstChanged << " lastChanged=" << lastChanged
                            << " diffPixels=" << diffPixels << " maxChannelDiff=" << maxChannelDiff
                            << " derivedCols=" << derivedCols << " maxDerivedErr=" << maxDerivedErr
                            << " overshoot=" << overshoot << " worstDerivedCol=" << worstCol
                            << " stepGrowth=" << maxStepGrowth
                            << " maxAfterColLumaStep=" << maxAfterLumaStep << " midRun=" << midRun
                            << " wideRun=" << wideRun << "\n";
        QJsonObject o;
        o[QStringLiteral("viewport")] = tag;
        o[QStringLiteral("mandatory")] = v.mandatory;
        o[QStringLiteral("main")] = v.main;
        o[QStringLiteral("heroLeft")] = hero.left();
        o[QStringLiteral("heroTop")] = hero.top();
        o[QStringLiteral("heroWidth")] = hero.width();
        o[QStringLiteral("heroHeight")] = hero.height();
        o[QStringLiteral("copyLeft")] = copyLeft;
        o[QStringLiteral("x0")] = g.x0;
        o[QStringLiteral("x0PercentW")] = (g.x0 - hero.left()) / hero.width() * 100.0;
        o[QStringLiteral("xPeak")] = g.xPeak;
        o[QStringLiteral("xEnd")] = g.xEnd;
        o[QStringLiteral("peakAlpha")] = g.peakAlpha;
        o[QStringLiteral("bandWidth")] = bandWidth;
        o[QStringLiteral("oldX0")] = oldX0;
        o[QStringLiteral("oldBandWidth")] = oldBandWidth;
        o[QStringLiteral("widthRatio")] = widthRatio;
        o[QStringLiteral("risePx")] = g.xPeak - g.x0;
        o[QStringLiteral("fallPx")] = g.xEnd - g.xPeak;
        o[QStringLiteral("alphaPeak")] = HeroFadeAlpha(g.xPeak, g);
        o[QStringLiteral("alphaPeakMinus1")] = alphaPeakMinus1;
        o[QStringLiteral("maxAdjacentAlphaStepFloat")] = maxStepFloat;
        o[QStringLiteral("maxAdjacentAlphaStep8")] = maxStep8;
        o[QStringLiteral("maxAdjacentAlphaStepThreshold")] = stepGate;
        o[QStringLiteral("midPlateauMaxRun")] = midRun;
        o[QStringLiteral("widePlateauMaxRun")] = wideRun;
        o[QStringLiteral("alphaStarRight")] = starRight;
        o[QStringLiteral("alphaEarRight")] = earRight;
        o[QStringLiteral("alphaHandCentre")] = handCentre;
        o[QStringLiteral("alphaHandRight")] = handRight;
        o[QStringLiteral("firstChangedColumn")] = firstChanged;
        o[QStringLiteral("lastChangedColumn")] = lastChanged;
        o[QStringLiteral("diffPixels")] = diffPixels;
        o[QStringLiteral("maxChannelDiff")] = maxChannelDiff;
        o[QStringLiteral("overshootPixels")] = overshoot;
        o[QStringLiteral("worstDerivedAlphaColumn")] = worstCol;
        o[QStringLiteral("changedInZeroAlphaColumns")] = changedInZeroAlpha;
        o[QStringLiteral("changedOverCopyLeft")] = changedOverCopyLeft;
        o[QStringLiteral("faceBox")] = QJsonObject{{QStringLiteral("x"), faceRect.x()},
                                                   {QStringLiteral("y"), faceRect.y()},
                                                   {QStringLiteral("w"), faceRect.width()},
                                                   {QStringLiteral("h"), faceRect.height()}};
        o[QStringLiteral("faceBoxChangedPixels")] = faceChanged;
        o[QStringLiteral("protectedAnchorChangedPixels")] = protectedChanged;
        o[QStringLiteral("peakInkColumns")] = peakInkColumns;
        o[QStringLiteral("peakInkMismatchPixels")] = peakInkMismatch;
        o[QStringLiteral("derivedAlphaColumns")] = derivedCols;
        o[QStringLiteral("maxDerivedAlphaError")] = maxDerivedErr;
        o[QStringLiteral("maxDerivedAlphaStep")] = maxDerivedStep;
        o[QStringLiteral("maxBoundaryLuminanceStepGrowth")] = maxStepGrowth;
        o[QStringLiteral("worstBoundaryColumn")] = worstBoundary;
        o[QStringLiteral("maxAfterColumnMeanLumaStep")] = maxAfterLumaStep;
        metrics.append(o);

        if (v.w == 1600 && v.h == 900) {
            csvRows << QStringLiteral("x,x_center,formula_alpha,alpha8,before_luma,after_luma,"
                                      "derived_alpha,changed");
            for (int x = 0; x < v.w; ++x) {
                const qreal a =
                    g.x0 <= x + 0.5 && x + 0.5 < g.xEnd ? HeroFadeAlpha(x + 0.5, g) : 0.0;
                csvRows << QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8")
                               .arg(x)
                               .arg(x + 0.5, 0, 'f', 1)
                               .arg(a, 0, 'f', 6)
                               .arg(a8[x])
                               .arg(lumaBefore[x], 0, 'f', 3)
                               .arg(lumaAfter[x], 0, 'f', 3)
                               .arg(derived[x], 0, 'f', 5)
                               .arg(derived[x] < 0 ? 0 : 1);
            }
        }
        start.hide();
    }

    // --- DPR / tablet evidence: real Qt offscreen renders at fractional DPR ---
    QJsonArray dprMetrics;
    struct DprCase {
        int w;
        int h;
        qreal dpr;
        const char* label;
    };
    const DprCase kDprCases[] = {{1600, 900, 1.25, "1600x900@1.25"},
                                 {1600, 900, 1.5, "1600x900@1.5"},
                                 {1280, 800, 1.25, "1280x800@1.25"},
                                 {1280, 800, 1.5, "1280x800@1.5"},
                                 {1280, 837, 3.0, "1280x837@3.0-tablet"}};
    for (const DprCase& c : kDprCases) {
        const QString tag = QString::fromLatin1(c.label);
        StartScreen start;
        if (haveHero)
            start.SetHeroImage(heroPath);
        start.resize(c.w, c.h);
        start.show();
        QApplication::processEvents();
        const QRectF hero = start.HeroRect();
        const qreal copyLeft = start.CopyLeft();
        const HeroFadeGeometry g = ComputeHeroFadeGeometry(hero, copyLeft);
        start.SetHeroFadeEnabled(false);
        QApplication::processEvents();
        const QImage before = RenderAtDpr(start, c.dpr);
        start.SetHeroFadeEnabled(true);
        QApplication::processEvents();
        const QImage after = RenderAtDpr(start, c.dpr);
        // Stable file names (avoid arg-replace ambiguity): build explicitly.
        const QString stem =
            (c.dpr == 3.0) ? QStringLiteral("%1x%2@3").arg(c.w).arg(c.h)
                           : ((c.dpr == 1.25) ? QStringLiteral("%1x%2@1.25").arg(c.w).arg(c.h)
                                              : QStringLiteral("%1x%2@1.5").arg(c.w).arg(c.h));
        before.save(out.filePath(QStringLiteral("before-%1.png").arg(stem)));
        after.save(out.filePath(QStringLiteral("after-%1.png").arg(stem)));
        const QSize expectedPx(int(std::ceil(c.w * c.dpr)), int(std::ceil(c.h * c.dpr)));
        Check(before.size() == expectedPx && after.size() == expectedPx,
              tag + QStringLiteral(": offscreen DPR render size equals logical size * DPR"),
              QStringLiteral("%1x%2 vs %3x%4")
                  .arg(before.width())
                  .arg(before.height())
                  .arg(expectedPx.width())
                  .arg(expectedPx.height()));
        if (before.size() != expectedPx)
            continue;
        const int W = after.width();
        const int H = after.height();
        // Physical column p has its centre at logical x=(p+0.5)/dpr.
        const int copyStartPx = std::max(0, int(std::ceil(copyLeft * c.dpr - 0.5)));
        const int leftEndPx = std::min(W, std::max(0, int(std::floor(g.x0 * c.dpr - 0.5)) + 1));
        const int fx0 =
            std::max(0, int(std::ceil((hero.x() + kFaceXLo * hero.width()) * c.dpr - 0.5)));
        const int fx1 =
            std::min(W, int(std::floor((hero.x() + kFaceXHi * hero.width()) * c.dpr - 0.5)) + 1);
        const int fy0 =
            std::max(0, int(std::ceil((hero.top() + kFaceYLo * hero.height()) * c.dpr - 0.5)));
        const int fy1 =
            std::min(H, int(std::floor((hero.top() + kFaceYHi * hero.height()) * c.dpr - 0.5)) + 1);
        int changed = 0;
        for (int y = 0; y < H; ++y) {
            const QRgb* lb = reinterpret_cast<const QRgb*>(before.constScanLine(y));
            const QRgb* la = reinterpret_cast<const QRgb*>(after.constScanLine(y));
            for (int x = 0; x < W; ++x)
                if (lb[x] != la[x])
                    ++changed;
        }
        const int copyChanged = ChangedIn(before, after, QRect(copyStartPx, 0, W - copyStartPx, H));
        const int leftChanged = ChangedIn(before, after, QRect(0, 0, leftEndPx, H));
        const int faceChanged =
            (fx1 > fx0 && fy1 > fy0)
                ? ChangedIn(before, after, QRect(fx0, fy0, fx1 - fx0, fy1 - fy0))
                : -1;
        Check(changed > 0, tag + QStringLiteral(": DPR band changes pixels"),
              QString::number(changed));
        Check(copyChanged == 0,
              tag + QStringLiteral(": DPR x>=copyLeft physical columns are pixel-identical"),
              QStringLiteral("changed=%1 copyStartPx=%2").arg(copyChanged).arg(copyStartPx));
        Check(leftChanged == 0,
              tag + QStringLiteral(": DPR physical columns left of x0 are pixel-identical"),
              QStringLiteral("changed=%1 leftEndPx=%2").arg(leftChanged).arg(leftEndPx));
        Check(faceChanged == 0,
              tag + QStringLiteral(": DPR face-protection box pixels are identical"),
              QStringLiteral("changed=%1 rect=%2,%3 %4x%5")
                  .arg(faceChanged)
                  .arg(fx0)
                  .arg(fy0)
                  .arg(fx1 - fx0)
                  .arg(fy1 - fy0));
        QTextStream(stdout) << "dpr " << tag << " image=" << W << "x" << H << " changed=" << changed
                            << " copyChanged=" << copyChanged << " leftChanged=" << leftChanged
                            << " faceChanged=" << faceChanged << "\n";
        dprMetrics.append(
            QJsonObject{{QStringLiteral("case"), tag},
                        {QStringLiteral("logicalWidth"), c.w},
                        {QStringLiteral("logicalHeight"), c.h},
                        {QStringLiteral("dpr"), c.dpr},
                        {QStringLiteral("imageWidth"), W},
                        {QStringLiteral("imageHeight"), H},
                        {QStringLiteral("beforePng"), QStringLiteral("before-%1.png").arg(stem)},
                        {QStringLiteral("afterPng"), QStringLiteral("after-%1.png").arg(stem)},
                        {QStringLiteral("changedPixels"), changed},
                        {QStringLiteral("copyChangedPixels"), copyChanged},
                        {QStringLiteral("leftChangedPixels"), leftChanged},
                        {QStringLiteral("faceChangedPixels"), faceChanged},
                        {QStringLiteral("x0"), g.x0},
                        {QStringLiteral("xPeak"), g.xPeak},
                        {QStringLiteral("xEnd"), g.xEnd},
                        {QStringLiteral("bandWidth"), g.xEnd - g.x0},
                        {QStringLiteral("copyStartPx"), copyStartPx},
                        {QStringLiteral("leftEndPx"), leftEndPx}});
        start.hide();
    }

    // --- narrow / portrait: the band must not be painted at all ---
    const int narrowSizes[][2] = {{900, 800},   {820, 1180}, {837, 1280},
                                  {1024, 1366}, {390, 844},  {560, 800}};
    for (const auto& s : narrowSizes) {
        const int w = s[0];
        const int h = s[1];
        const QString tag = QStringLiteral("%1x%2").arg(w).arg(h);
        StartScreen start;
        if (haveHero)
            start.SetHeroImage(heroPath);
        start.resize(w, h);
        start.show();
        QApplication::processEvents();
        if (w > 900 && w >= h) {
            Check(false, tag + QStringLiteral(": narrow fixture must satisfy w<=900 || w<h"));
            start.hide();
            continue;
        }
        start.SetHeroFadeEnabled(false);
        QApplication::processEvents();
        const QImage before = start.grab().toImage().convertToFormat(QImage::Format_RGB32);
        start.SetHeroFadeEnabled(true);
        QApplication::processEvents();
        const QImage after = start.grab().toImage().convertToFormat(QImage::Format_RGB32);
        after.save(out.filePath(QStringLiteral("narrow-%1.png").arg(tag)));
        const bool same = before.size() == after.size() && before == after;
        Check(same,
              tag + QStringLiteral(": narrow/portrait -> no fade band (band-on == band-off)"));
        QTextStream(stdout) << "narrow " << tag << " bandOnEqualsBandOff=" << (same ? "yes" : "no")
                            << "\n";
        start.hide();
    }

    // --- missing hero: no band, layout keeps the painted background ---
    {
        StartScreen start;
        start.SetHeroImage(out.filePath(QStringLiteral("__missing_hero__.png")));
        start.resize(1600, 900);
        start.show();
        QApplication::processEvents();
        Check(!start.HeroAvailable(), QStringLiteral("missing hero: fallback engages"));
        start.SetHeroFadeEnabled(false);
        QApplication::processEvents();
        const QImage before = start.grab().toImage().convertToFormat(QImage::Format_RGB32);
        start.SetHeroFadeEnabled(true);
        QApplication::processEvents();
        const QImage after = start.grab().toImage().convertToFormat(QImage::Format_RGB32);
        Check(before == after, QStringLiteral("missing hero: no fade band is painted"));
        after.save(out.filePath(QStringLiteral("missing-hero-1600x900.png")));
        start.hide();
    }

    // --- seam idempotence ---
    {
        StartScreen start;
        Check(start.HeroFadeEnabled(), QStringLiteral("fresh StartScreen: fade enabled"));
        start.SetHeroFadeEnabled(false);
        start.SetHeroFadeEnabled(false);
        Check(!start.HeroFadeEnabled(), QStringLiteral("SetHeroFadeEnabled(false) sticks"));
        start.SetHeroFadeEnabled(true);
        Check(start.HeroFadeEnabled(), QStringLiteral("SetHeroFadeEnabled(true) restores"));
    }

    {
        QFile csv(out.filePath(QStringLiteral("fade-alpha-1600x900.csv")));
        if (csv.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
            QTextStream s(&csv);
            for (const QString& row : csvRows)
                s << row << "\n";
        }
        QJsonObject root;
        root[QStringLiteral("spec")] =
            QStringLiteral("HERO_FADE_TRANSITION_SPEC_v1.2.md (W787 CTO_REVIEW_V12)");
        root[QStringLiteral("maxAdjacentAlphaStepThresholds")] = QJsonObject{
            {QStringLiteral("main"), kMaxStepMain}, {QStringLiteral("other"), kMaxStepOther}};
        root[QStringLiteral("viewports")] = metrics;
        root[QStringLiteral("dpr")] = dprMetrics;
        root[QStringLiteral("pass")] = gPass;
        root[QStringLiteral("fail")] = int(gFailures.size());
        QFile json(out.filePath(QStringLiteral("fade-test-metrics.json")));
        if (json.open(QIODevice::WriteOnly | QIODevice::Truncate))
            json.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    }

    QTextStream(stdout) << "qt_velvet_entry_fade pass=" << gPass
                        << " fail=" << int(gFailures.size()) << "\n";
    for (const QString& f : gFailures)
        QTextStream(stdout) << "FAIL " << f << "\n";
    return gFailures.empty() ? 0 : 1;
}
