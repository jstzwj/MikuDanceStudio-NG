#include "velvet_widgets.hpp"

#include <QDesktopServices>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainterPath>
#include <QRadialGradient>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QUrl>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <limits>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#endif

namespace mikudancestudio::qt::velvet {
namespace {

using tokens::kMinInfoPx;

constexpr int kSheetDesignW = 1180;
constexpr int kSheetDesignH = 760;

void Scrim(QPainter& p, const QRectF& r, int alpha) {
    QColor color = tokens::Ink();
    color.setAlpha(alpha);
    p.fillRect(r, color);
}

QString Num(double v, int digits = 0) {
    return digits ? QString::number(v, 'f', digits) : QString::number(qRound(v));
}

// A HUD that must never swallow clicks at the native level.
void MakeClickThrough(QWidget* widget) {
    if (!widget)
        return;
    widget->setAttribute(Qt::WA_TransparentForMouseEvents, true);
#ifdef Q_OS_WIN
    const auto hwnd = reinterpret_cast<HWND>(widget->winId());
    if (!hwnd)
        return;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
#endif
}

QString StyleButton(const QColor& top, const QColor& bottom, const QColor& text, int radius, int px,
                    bool bold) {
    return QStringLiteral(
               "QPushButton{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 %1,stop:1 %2);"
               "color:%3;border:0;border-radius:%4px;font-size:%5px;%6}"
               "QPushButton:hover{background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 %7,stop:1 "
               "%2);}"
               "QPushButton:focus{border:2px solid %8;}")
        .arg(top.name(), bottom.name(), text.name())
        .arg(radius)
        .arg(std::max(px, kMinInfoPx))
        .arg(bold ? QStringLiteral("font-weight:600;") : QString())
        .arg(top.lighter(112).name(), tokens::Focus().name());
}

QString StyleGlassButton(const QColor& text, int radius, int px) {
    const QColor fill = tokens::Raised();
    return QStringLiteral(
               "QPushButton{background:rgba(%1,%2,%3,%4);color:%5;border:1px solid %6;"
               "border-radius:%7px;font-size:%8px;padding:0 10px;}"
               "QPushButton:hover{background:rgba(255,255,255,26);}"
               "QPushButton:disabled{background:rgba(255,255,255,8);color:rgba(248,238,242,90);"
               "border-color:rgba(255,255,255,18);}"
               "QPushButton:focus{border:2px solid %9;}")
        .arg(fill.red())
        .arg(fill.green())
        .arg(fill.blue())
        .arg(fill.alpha())
        .arg(text.name())
        .arg(tokens::Strong().name(QColor::HexArgb))
        .arg(radius)
        .arg(std::max(px, kMinInfoPx))
        .arg(tokens::Focus().name());
}

QString StyleTextButton(const QColor& text, int px) {
    return QStringLiteral("QPushButton{background:transparent;color:%1;border:0;font-size:%2px;"
                          "text-align:left;padding:0;}"
                          "QPushButton:hover{color:%3;}"
                          "QPushButton:focus{color:%4;text-decoration:underline;}")
        .arg(text.name())
        .arg(std::max(px, kMinInfoPx))
        .arg(tokens::RoseSoft().name(), tokens::Focus().name());
}

QStringList StepTitles() {
    return {QStringLiteral("转动视角"), QStringLiteral("点一下她"), QStringLiteral("摆一个姿势")};
}
QStringList StepEyebrows() {
    return {QStringLiteral("第 1 步 · 看清她"), QStringLiteral("第 2 步 · 认住她"),
            QStringLiteral("第 3 步 · 动起来")};
}
QStringList StepDescs() {
    return {QStringLiteral("按住鼠标右键左右拖动，把镜头转到她的正面。滚轮可以推近拉远。"),
            QStringLiteral("用鼠标点角色。镜头会飞过去，脚下亮起选中环，选中的对象才能继续操作。"),
            QStringLiteral("按住 Q 出现轮盘，拖手腕、脚踝或腰。松手时这个动作会被记下来。")};
}
QStringList StepGoals() {
    return {QStringLiteral("目标：把镜头转到她的正面"), QStringLiteral("目标：选中舞台上的角色"),
            QStringLiteral("目标：拖动一个关节")};
}
QStringList NextLabels() {
    return {QStringLiteral("下一步 · 转视角"), QStringLiteral("下一步 · 点角色"),
            QStringLiteral("开始玩 · 摆姿势")};
}

// The sheets are designed on a 1180x760 canvas. Instead of stretching the
// canvas non-uniformly (which distorts text and hairline strokes), the whole
// card is scaled uniformly to fit the window and the surrounding scrim fills
// the rest. Geometry is mapped through the same fit for hit testing.
struct SheetFit {
    qreal scale = 1.0;
    QPointF origin;
    QRectF card;
};
SheetFit FitSheet(int width, int height, int margin = 12) {
    const qreal aw = std::max(1, width - margin * 2);
    const qreal ah = std::max(1, height - margin * 2);
    const qreal s = std::min({1.0, aw / kSheetDesignW, ah / kSheetDesignH});
    const qreal cw = kSheetDesignW * s;
    const qreal ch = kSheetDesignH * s;
    const QPointF o((width - cw) / 2.0, (height - ch) / 2.0);
    return {s, o, QRectF(o.x(), o.y(), cw, ch)};
}
QRectF MapRect(const SheetFit& fit, const QRectF& design) {
    return QRectF(fit.origin.x() + design.x() * fit.scale, fit.origin.y() + design.y() * fit.scale,
                  design.width() * fit.scale, design.height() * fit.scale);
}
QRect MapRectInt(const SheetFit& fit, const QRectF& design) {
    return MapRect(fit, design).toAlignedRect();
}

// ---------------------------------------------------------------------------
// Entry page (ENTRY_SPEC v2.1): oversized hero visual on the LEFT, copy column
// on the RIGHT, no age badge anywhere. Layout is expressed with logical-pixel
// anchors (docs/design/entry/ui/UI_DEV_ENTRY_HANDOFF.md) and never scales the
// whole canvas; painting and hit testing share the same rects.
// ---------------------------------------------------------------------------
QColor WithAlpha(const QColor& color, int alpha) {
    QColor out(color);
    out.setAlpha(alpha);
    return out;
}

QString EntryEyebrow(bool resume) {
    return resume ? QStringLiteral("欢迎回来") : QStringLiteral("第一次启动");
}
QString EntryLead(bool resume) {
    return resume ? QStringLiteral("舞台的灯，交给你来点。旧工程、旧动作都还在，继续上一次的舞台，"
                                   "或开始新的作品。")
                  : QStringLiteral("随时可以切换，不会影响工程。");
}
QString EntryNote(bool resume) {
    return resume ? QStringLiteral("最近工程只记录在本机，不会上传。")
                  : QStringLiteral("演示数据：示例工程为空场景；舞台界面只展示界面，"
                                   "不自动加载示例角色。");
}
const QString kEntryFooter = QStringLiteral("独立项目 · 与 MikuMikuDance / Crypton 无隶属关系");
const QString kStageTitle = QStringLiteral("舞台界面");
const QString kStageDesc = QStringLiteral("在画面里直接摆姿势、打光、播放，随时展开时间轴。");
const QString kClassicTitle = QStringLiteral("经典界面");
const QString kClassicDesc = QStringLiteral("沿用熟悉的 MMD 布局、面板与快捷键。");
const QString kRecommended = QStringLiteral("推荐");
const QString kSchematic = QStringLiteral("缩略图为版式示意，不代表实际界面。");
const QString kRememberText = QStringLiteral("记住我的选择");
const QString kOpenLabel = QStringLiteral("打开工程 →");

struct EntryLayout {
    bool narrow = false;  // <= 900: hero top-left behind UI, copy right-aligned flow
    bool phone = false;   // <= 560: single-column cards, full-width CTA
    bool tiny = false;    // <= 1080
    bool compact = false; // <= 1280
    bool wide18 = false;  // aspect >= 17/9
    bool wide21 = false;  // aspect >= 21/9
    bool dense = false;   // short window (1024x576) compresses vertical rhythm only
    int titlePx = 50;
    int leadPx = 15;
    int brandPx = 20;
    qreal edge = 48;
    qreal cardH = 150;
    qreal thumbH = 78;
    int cardPad = 10;
    QRectF brandMark, brandName, brandTag, footer;
    QRectF eyebrow, title, lead;
    QRectF openLink;
    QRectF stageCard, classicCard, schematic;
    QRectF primary, remember, newProject, openProject, tutorial;
    QRectF demoNote;
    QRectF recentHead, recentRow;
    QRectF hero;
    qreal copyLeft = 0;
};

EntryLayout ComputeEntryLayout(qreal w, qreal h, bool resume, const QString& primaryLabel) {
    EntryLayout l;
    l.narrow = w <= 900.0;
    l.phone = w <= 560.0;
    l.tiny = !l.narrow && w <= 1080.0;
    l.compact = !l.narrow && !l.tiny && w <= 1280.0;
    const qreal aspect = h > 0 ? w / h : 1.8;
    l.wide21 = !l.narrow && aspect >= 21.0 / 9.0 - 0.01;
    l.wide18 = !l.narrow && !l.wide21 && aspect >= 17.0 / 9.0 - 0.01;
    l.edge = l.narrow ? 22.0 : (w <= 1280.0 ? 36.0 : 48.0);
    l.brandPx = l.phone ? 17 : 20;
    const qreal titlePx =
        l.narrow ? std::clamp(w * 0.086, 30.0, 38.0) : std::clamp(w * 0.037, 38.0, 54.0);
    l.titlePx = qRound(titlePx);
    l.dense = h < 640 || (l.phone && h < 880);

    // Top bar: monogram + wordmark + sub. No age badge on the entry page.
    l.brandMark = QRectF(l.edge, 24, 36, 36);
    l.brandName = QRectF(l.edge + 48, 21, 340, 28);
    l.brandTag = QRectF(l.edge + 48, 50, 340, 16);
    // Footer: only the independence disclaimer.
    l.footer = QRectF(l.edge, h - 20 - 18, w - 2 * l.edge, 18);

    // Hero slot: head close-up on the left, oversized, bleeds off the
    // left/top/bottom edges. The runtime slot is fixed (4:5 frame, display
    // height 108vh, left -3vw, top -4vh) for the current Riko close-up asset
    // (docs/design/brand/ip/riko/entry-hero/EXPORT_SPEC.md §4.2 plan B): the
    // eye line stays at ~44% of the window and the star ring / sticker / hands /
    // brooch remain in frame at 16:9, 18:9, 21:9 and the 1024x576 minimum. The
    // bitmap is cover-cropped into this frame (top-center), never stretched; a
    // future re-draw replaces the bitmap in the same slot without moving UI.
    constexpr qreal kHeroAspect = 4.0 / 5.0;
    if (l.narrow) {
        // <=900: head close-up frame 1:1 at the top-left, 82vw wide.
        const qreal heroW = w * 0.82;
        l.hero = QRectF(-w * 0.20, 66, heroW, heroW);
    } else {
        const qreal heroH = h * 1.08;
        l.hero = QRectF(-w * 0.03, -h * 0.04, heroH * kHeroAspect, heroH);
    }

    // Copy column on the right.
    qreal copyX = 0, copyW = 0;
    if (l.narrow) {
        copyW = std::min<qreal>(w - 2 * l.edge, 560);
        copyX = w - l.edge - copyW;
    } else {
        qreal frac = 0.58, right = 56, maxW = 620;
        if (l.wide21) {
            frac = 0.54;
            right = 56;
            maxW = 1000;
        } else if (l.wide18) {
            frac = 0.55;
            right = 48;
            maxW = 720;
        } else if (l.tiny) {
            frac = 0.53;
            right = 56;
            maxW = 600;
        } else if (l.compact) {
            frac = 0.55;
            right = 40;
            maxW = 580;
        }
        copyX = w * frac;
        copyW = std::max<qreal>(160, std::min<qreal>(maxW, w - copyX - right));
    }
    l.copyLeft = copyX;

    const int linkH = l.narrow ? 44 : 32;
    const int primaryH = l.narrow ? 48 : 46;
    const int rememberH = l.narrow ? 44 : 32;
    const int ghostH = l.narrow ? 44 : 38;
    l.thumbH = l.phone ? 64 : (l.narrow ? 70 : (l.dense ? 56 : 78));
    l.cardPad = l.narrow ? 12 : 10;

    const qreal gapTop = l.dense ? 8 : 16;
    const qreal gapTitle = l.dense ? 8 : 12;
    const qreal gapLinks = l.dense ? 10 : 18;
    const qreal gapChoices = l.dense ? 12 : 20;
    const qreal gapCta = l.dense ? 10 : 14;
    const qreal gapNote = l.dense ? 8 : 14;
    const qreal gapReturnCta = l.dense ? 12 : 22;
    const qreal gapRecent = l.dense ? 12 : 24;
    const qreal gapSecondary = l.dense ? 12 : 20;

    // ---- measure ----
    const qreal eyebrowH = 16;
    const qreal titleH = std::ceil(l.titlePx * 1.14);
    const qreal leadW = l.narrow ? std::min(copyW, w * 0.56) : std::min(copyW, 26.0 * 15.0);
    const QFontMetrics leadFm(Ui(l.leadPx));
    const qreal leadH = std::max<qreal>(
        25, leadFm.boundingRect(QRect(0, 0, int(leadW), 2000), Qt::TextWordWrap, EntryLead(resume))
                    .height() +
                2);
    const QFontMetrics linkFm(Ui(13));
    const qreal openLinkW = std::min<qreal>(copyW, linkFm.horizontalAdvance(kOpenLabel) + 6);
    const qreal openLinkH = linkH;

    const bool singleColumn = l.phone;
    const qreal cardW = singleColumn ? copyW : std::max<qreal>(120, (copyW - 12.0) / 2.0);
    const QFontMetrics descFm(Ui(14));
    const qreal descH1 = descFm
                             .boundingRect(QRect(0, 0, int(cardW - 2 * l.cardPad - 8), 2000),
                                           Qt::TextWordWrap, kStageDesc)
                             .height();
    const qreal descH2 = descFm
                             .boundingRect(QRect(0, 0, int(cardW - 2 * l.cardPad - 8), 2000),
                                           Qt::TextWordWrap, kClassicDesc)
                             .height();
    l.cardH =
        std::ceil(l.cardPad * 2 + l.thumbH + 8 + 23 + 4 + std::max({descH1, descH2, 22.0})) + 2;
    const qreal cardsH = singleColumn ? (l.cardH * 2 + 12) : l.cardH;

    const QFontMetrics primaryFm(Ui(15, true));
    const qreal primaryMin = resume ? 292.0 : 220.0;
    const qreal primaryW =
        l.phone ? copyW
                : std::min<qreal>(
                      copyW,
                      std::max<qreal>(primaryMin, primaryFm.horizontalAdvance(primaryLabel) + 56));
    const QFontMetrics rememberFm(Ui(13));
    const qreal rememberW = 8 + 17 + 8 + rememberFm.horizontalAdvance(kRememberText) + 8;
    const bool rememberInline = !l.phone && primaryW + 18 + rememberW <= copyW;

    const QFontMetrics noteFm(Ui(12));
    const qreal noteW = std::min<qreal>(copyW, 440);
    const qreal noteTextH =
        noteFm.boundingRect(QRect(0, 0, int(noteW - 24), 2000), Qt::TextWordWrap, EntryNote(resume))
            .height();
    const qreal noteH = std::max<qreal>(18, noteTextH) + 2;

    const QFontMetrics ghostFm(Ui(13));
    const qreal wNew =
        std::max<qreal>(88, ghostFm.horizontalAdvance(QStringLiteral("新建工程")) + 30);
    const qreal wOpen =
        std::max<qreal>(104, ghostFm.horizontalAdvance(QStringLiteral("打开工程…")) + 30);
    const QString tutorialLabel = QStringLiteral("新手教程 · 90 秒");
    const qreal wTutorial = std::max<qreal>(120, linkFm.horizontalAdvance(tutorialLabel) + 10);

    const qreal topLimit = l.narrow ? 88 : 76;
    const qreal bottomLimit = h - 44;
    const qreal avail = std::max<qreal>(100, bottomLimit - topLimit);

    // ---- vertical composition (relative to 0, centered afterwards) ----
    qreal y = 0;
    const qreal narrowTextW = std::min(copyW, w * 0.56);
    const qreal textX = l.narrow ? copyX + copyW - narrowTextW : copyX;
    const qreal textW = l.narrow ? narrowTextW : copyW;
    l.eyebrow = QRectF(textX, y, textW, eyebrowH);
    y += eyebrowH + gapTop;
    l.title = QRectF(textX, y, textW, titleH);
    y += titleH + gapTitle;
    l.lead = QRectF(textX, y, leadW, leadH);
    y += leadH;

    if (!resume) {
        const qreal openY = y + gapLinks;
        l.openLink = l.narrow ? QRectF(copyX + copyW - openLinkW, openY, openLinkW, openLinkH)
                              : QRectF(copyX, openY, openLinkW, openLinkH);
        y = openY + openLinkH + gapChoices;
        if (singleColumn) {
            l.stageCard = QRectF(copyX, y, cardW, l.cardH);
            y += l.cardH + 12;
            l.classicCard = QRectF(copyX, y, cardW, l.cardH);
            y += l.cardH;
        } else {
            l.stageCard = QRectF(copyX, y, cardW, l.cardH);
            l.classicCard = QRectF(copyX + cardW + 12, y, cardW, l.cardH);
            y += cardsH;
        }
        y += 7;
        l.schematic = QRectF(copyX, y, copyW, 17);
        y += 17 + gapCta;
        if (rememberInline) {
            l.primary = QRectF(copyX, y, primaryW, primaryH);
            l.remember = QRectF(copyX + primaryW + 18, y + (primaryH - rememberH) / 2.0, rememberW,
                                rememberH);
            y += primaryH;
        } else {
            l.primary = QRectF(copyX, y, l.phone ? copyW : primaryW, primaryH);
            y += primaryH + 8;
            l.remember = QRectF(copyX, y, std::min(copyW, rememberW), rememberH);
            y += rememberH;
        }
        y += gapNote;
        l.demoNote = QRectF(copyX, y, noteW, noteH);
        y += noteH;
    } else {
        y += gapReturnCta;
        l.primary = QRectF(copyX, y, l.phone ? copyW : primaryW, primaryH);
        y += primaryH + gapRecent;
        const qreal recentW = std::min<qreal>(copyW, 470);
        l.recentHead = QRectF(copyX, y, recentW, 20);
        y += 20 + 2;
        l.recentRow = QRectF(copyX, y, recentW, l.narrow ? 48 : 44);
        y += l.recentRow.height() + gapSecondary;
        qreal sx = copyX;
        qreal sy = y;
        l.newProject = QRectF(sx, sy, wNew, ghostH);
        sx += wNew + 12;
        l.openProject = QRectF(sx, sy, wOpen, ghostH);
        sx += wOpen + 12;
        if (sx + wTutorial > copyX + copyW) {
            sx = copyX;
            sy += ghostH + 8;
        }
        l.tutorial = QRectF(sx, sy, wTutorial, linkH);
        y = sy + std::max<int>(ghostH, linkH);
        y += gapNote;
        l.demoNote = QRectF(copyX, y, noteW, noteH);
        y += noteH;
    }

    // Center the copy block vertically between header and footer.
    const qreal used = y;
    const qreal offset = topLimit + std::max<qreal>(0, (avail - used) * 0.45);
    const auto shift = [offset](QRectF& r) {
        if (!r.isNull())
            r.translate(0, offset);
    };
    shift(l.eyebrow);
    shift(l.title);
    shift(l.lead);
    if (!resume) {
        shift(l.openLink);
        shift(l.stageCard);
        shift(l.classicCard);
        shift(l.schematic);
        shift(l.remember);
    } else {
        shift(l.recentHead);
        shift(l.recentRow);
        shift(l.newProject);
        shift(l.openProject);
        shift(l.tutorial);
    }
    shift(l.primary);
    shift(l.demoNote);
    return l;
}

} // namespace

// ---------------------------------------------------------------- StartScreen
StartScreen::StartScreen(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    start_ = new QPushButton(this);
    start_->setStyleSheet(StyleButton(tokens::RoseSoft(), tokens::Rose(), tokens::TextOnRose(),
                                      tokens::kRadiusCard, 15, true));
    start_->setCursor(Qt::PointingHandCursor);
    resume_ = new QPushButton(QStringLiteral("打开工程…"), this);
    resume_->setStyleSheet(StyleGlassButton(tokens::Text(), 11, 13));
    resume_->setCursor(Qt::PointingHandCursor);
    newProject_ = new QPushButton(QStringLiteral("新建工程"), this);
    newProject_->setStyleSheet(StyleGlassButton(tokens::Text(), 11, 13));
    newProject_->setCursor(Qt::PointingHandCursor);
    tutorial_ = new QPushButton(QStringLiteral("新手教程 · 90 秒"), this);
    tutorial_->setStyleSheet(StyleTextButton(tokens::TextSecondary(), 13));
    tutorial_->setCursor(Qt::PointingHandCursor);
    // Keyboard focus is modelled by StartScreen itself so the Tab order follows
    // the spec (cards and links are painted, not native controls).
    for (QPushButton* button : {start_, resume_, newProject_, tutorial_})
        button->setFocusPolicy(Qt::NoFocus);
    connect(start_, &QPushButton::clicked, this, [this] {
        if (resumeAvailable_) {
            if (onContinue)
                onContinue();
            return;
        }
        if (choice_ == 0) {
            if (onStart)
                onStart();
        } else if (onClassic) {
            onClassic();
        }
    });
    connect(resume_, &QPushButton::clicked, this, [this] {
        if (onOpenProject)
            onOpenProject();
    });
    connect(newProject_, &QPushButton::clicked, this, [this] {
        if (onNewProject)
            onNewProject();
    });
    connect(tutorial_, &QPushButton::clicked, this, [this] {
        if (onTutorial)
            onTutorial();
    });
    start_->setText(PrimaryLabel());
    resume_->hide();
    newProject_->hide();
    tutorial_->hide();
}

QString StartScreen::PrimaryLabel() const {
    if (resumeAvailable_)
        return resumeLabel_.isEmpty() ? QStringLiteral("继续上次的舞台")
                                      : QStringLiteral("继续：") + resumeLabel_;
    return choice_ == 0 ? QStringLiteral("用示例开始") : QStringLiteral("进入经典界面");
}

QString StartScreen::TitleText() const {
    return resumeAvailable_ ? QStringLiteral("回到你的舞台") : QStringLiteral("选择你的界面");
}

QStringList StartScreen::FocusItems() const {
    if (resumeAvailable_)
        return {QStringLiteral("primary"), QStringLiteral("recent"), QStringLiteral("new"),
                QStringLiteral("openProject"), QStringLiteral("tutorial")};
    return {QStringLiteral("open"), QStringLiteral("stage"), QStringLiteral("classic"),
            QStringLiteral("primary"), QStringLiteral("remember")};
}

QString StartScreen::FocusedItem() const {
    const QStringList items = FocusItems();
    return focusIndex_ >= 0 && focusIndex_ < items.size() ? items.at(focusIndex_) : QString();
}

QRectF StartScreen::FocusRingRect() const {
    const QString item = FocusedItem();
    if (item.isEmpty())
        return {};
    if (item == QStringLiteral("open"))
        return openRect_.adjusted(-4, -4, 4, 4);
    if (item == QStringLiteral("stage"))
        return stageCard_.adjusted(-2, -2, 2, 2);
    if (item == QStringLiteral("classic"))
        return classicCard_.adjusted(-2, -2, 2, 2);
    if (item == QStringLiteral("primary"))
        return primaryRect_.adjusted(-2, -2, 2, 2);
    if (item == QStringLiteral("remember"))
        return rememberRect_.adjusted(-2, -2, 2, 2);
    if (item == QStringLiteral("recent"))
        return recentRect_.adjusted(-2, -2, 2, 2);
    if (item == QStringLiteral("new"))
        return newRect_.adjusted(-2, -2, 2, 2);
    if (item == QStringLiteral("openProject"))
        return secondaryRect_.adjusted(-2, -2, 2, 2);
    if (item == QStringLiteral("tutorial"))
        return tutorialRect_.adjusted(-2, -2, 2, 2);
    return {};
}

void StartScreen::ActivateItem(const QString& item) {
    if (item == QStringLiteral("open") || item == QStringLiteral("openProject")) {
        if (onOpenProject)
            onOpenProject();
    } else if (item == QStringLiteral("stage")) {
        SetInterfaceChoice(0);
    } else if (item == QStringLiteral("classic")) {
        SetInterfaceChoice(1);
    } else if (item == QStringLiteral("primary")) {
        if (resumeAvailable_) {
            if (onContinue)
                onContinue();
            return;
        }
        if (choice_ == 0) {
            if (onStart)
                onStart();
        } else if (onClassic) {
            onClassic();
        }
    } else if (item == QStringLiteral("remember")) {
        SetRememberChoice(!rememberChoice_);
    } else if (item == QStringLiteral("recent")) {
        if (onContinue)
            onContinue();
    } else if (item == QStringLiteral("new")) {
        if (onNewProject)
            onNewProject();
    } else if (item == QStringLiteral("tutorial")) {
        if (onTutorial)
            onTutorial();
    }
}

QStringList StartScreen::VisibleTexts() const {
    QStringList texts;
    texts << QStringLiteral("MikuDanceStudio NG") << QStringLiteral("AFTER DARK · 01")
          << EntryEyebrow(resumeAvailable_) << TitleText() << EntryLead(resumeAvailable_)
          << PrimaryLabel();
    if (!resumeAvailable_) {
        texts << kOpenLabel << kStageTitle << kStageDesc << kRecommended << kClassicTitle
              << kClassicDesc << kSchematic << kRememberText;
    } else {
        texts << QStringLiteral("最近工程") << resumeLabel_ << QStringLiteral("新建工程")
              << QStringLiteral("打开工程…") << QStringLiteral("新手教程 · 90 秒");
    }
    texts << EntryNote(resumeAvailable_) << kEntryFooter;
    return texts;
}

void StartScreen::SetResumeAvailable(bool available, const QString& label) {
    resumeAvailable_ = available;
    resumeLabel_ = label;
    focusIndex_ = -1;
    focusVisible_ = false;
    start_->setText(PrimaryLabel());
    Layout();
    update();
}

void StartScreen::SetHeroImage(const QString& path) {
    QPixmap pix;
    if (!path.isEmpty())
        pix.load(path);
    hero_ = pix;
    Layout();
    update();
}

void StartScreen::SetInterfaceChoice(int choice) {
    choice_ = std::clamp(choice, 0, 1);
    start_->setText(PrimaryLabel());
    Layout();
    update();
}

void StartScreen::SetRememberChoice(bool remember) {
    rememberChoice_ = remember;
    update();
}

void StartScreen::Layout() {
    const EntryLayout l = ComputeEntryLayout(width(), height(), resumeAvailable_, PrimaryLabel());
    stageCard_ = l.stageCard;
    classicCard_ = l.classicCard;
    rememberRect_ = l.remember;
    openRect_ = resumeAvailable_ ? l.openProject : l.openLink;
    primaryRect_ = l.primary;
    secondaryRect_ = resumeAvailable_ ? l.openProject : l.openLink;
    tutorialRect_ = l.tutorial;
    newRect_ = l.newProject;
    recentRect_ = l.recentRow;
    heroRect_ = l.hero;
    start_->setGeometry(l.primary.toAlignedRect());
    resume_->setGeometry(l.openProject.toAlignedRect());
    newProject_->setGeometry(l.newProject.toAlignedRect());
    tutorial_->setGeometry(l.tutorial.toAlignedRect());
    resume_->setVisible(resumeAvailable_);
    newProject_->setVisible(resumeAvailable_);
    tutorial_->setVisible(resumeAvailable_);
}

void StartScreen::resizeEvent(QResizeEvent*) {
    Layout();
}

void StartScreen::PaintBackground(QPainter& p) {
    const EntryLayout l = ComputeEntryLayout(width(), height(), resumeAvailable_, PrimaryLabel());
    const qreal w = width(), h = height();
    const QRectF full = rect();
    p.fillRect(full, tokens::Ink());

    QLinearGradient bg(0, 0, w * 0.45, h);
    bg.setColorAt(0.0, tokens::Ink2());
    bg.setColorAt(0.55, tokens::Ink());
    bg.setColorAt(1.0, tokens::Ink2().darker(120));
    p.fillRect(full, bg);

    // Wine radial glow on the left (~27% 32%).
    QRadialGradient wine(w * 0.27, h * 0.32, std::max(w, h) * 0.62);
    wine.setColorAt(0.0, WithAlpha(tokens::Velvet(), 235));
    wine.setColorAt(0.36, WithAlpha(tokens::Wine(), 158));
    wine.setColorAt(0.72, WithAlpha(tokens::Wine(), 0));
    p.fillRect(full, wine);
    // Top-right rose and bottom-left champagne accents.
    QRadialGradient roseGlow(w * 0.90, h * 0.12, std::max(w, h) * 0.42);
    roseGlow.setColorAt(0.0, WithAlpha(tokens::Rose(), 26));
    roseGlow.setColorAt(0.70, WithAlpha(tokens::Rose(), 0));
    p.fillRect(full, roseGlow);
    QRadialGradient champagne(w * 0.14, h * 0.88, std::max(w, h) * 0.40);
    champagne.setColorAt(0.0, WithAlpha(tokens::Champagne(), 26));
    champagne.setColorAt(0.70, WithAlpha(tokens::Champagne(), 0));
    p.fillRect(full, champagne);

    // Full-width curtains: vertical wine/velvet folds.
    const int folds = 12;
    const qreal foldW = w / folds;
    for (int i = 0; i < folds; ++i) {
        const qreal x = i * foldW;
        QLinearGradient fold(x, 0, x + foldW, 0);
        const QColor peak =
            (i % 2 == 0) ? WithAlpha(tokens::Velvet(), 76) : WithAlpha(tokens::Wine(), 88);
        fold.setColorAt(0.0, QColor(0, 0, 0, 0));
        fold.setColorAt(0.5, peak);
        fold.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.fillRect(QRectF(x, 0, foldW, h), fold);
    }

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    // Spotlight beam from the upper left, rotated ~7 degrees (hidden on phones).
    if (!l.phone) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.translate(w * 0.04, -h * 0.18);
        p.rotate(7.0);
        QPainterPath beam;
        const qreal bw = w * 0.58, bh = h * 1.38;
        beam.moveTo(bw * 0.40, 0);
        beam.lineTo(bw * 0.60, 0);
        beam.lineTo(bw, bh);
        beam.lineTo(0, bh);
        beam.closeSubpath();
        QLinearGradient g(0, 0, 0, bh);
        g.setColorAt(0.0, WithAlpha(tokens::Champagne(), 52));
        g.setColorAt(0.45, WithAlpha(tokens::RoseSoft(), 26));
        g.setColorAt(0.78, WithAlpha(tokens::RoseSoft(), 0));
        p.fillPath(beam, g);
        p.restore();
    }
    // Floor glow bottom-left.
    QRadialGradient floor(w * 0.25, h * 0.95, w * 0.24);
    floor.setColorAt(0.0, WithAlpha(tokens::RoseSoft(), 50));
    floor.setColorAt(0.46, WithAlpha(tokens::RoseSoft(), 14));
    floor.setColorAt(0.72, WithAlpha(tokens::RoseSoft(), 0));
    p.fillRect(QRectF(0, h * 0.62, w * 0.5, h * 0.38), floor);
    p.restore();
}

void StartScreen::PaintScrim(QPainter& p) {
    const EntryLayout l = ComputeEntryLayout(width(), height(), resumeAvailable_, PrimaryLabel());
    const qreal w = width(), h = height();
    // Scrim: right side dark (copy column), left stays bright for the hero.
    p.save();
    if (l.narrow) {
        QLinearGradient side(w, 0, 0, 0);
        side.setColorAt(0.0, WithAlpha(tokens::Ink(), 242));
        side.setColorAt(0.42, WithAlpha(tokens::Ink(), 235));
        side.setColorAt(0.56, WithAlpha(tokens::Ink(), 204));
        side.setColorAt(0.74, WithAlpha(tokens::Ink(), 92));
        side.setColorAt(0.92, WithAlpha(tokens::Ink(), 0));
        p.fillRect(QRectF(0, 0, w, h), side);
        // Head close-up on narrow layouts: only the lower part is faded into
        // Ink for the footer/cards. The full-height vertical ramp of the old
        // full-body placeholder crushed the bright character's face (which now
        // sits around 56-69% of the window in the 1:1 frame).
        QLinearGradient bottom(0, h, 0, h * 0.62);
        bottom.setColorAt(0.0, WithAlpha(tokens::Ink(), 242));
        bottom.setColorAt(1.0, WithAlpha(tokens::Ink(), 0));
        p.fillRect(QRectF(0, h * 0.62, w, h * 0.38), bottom);
    } else {
        QLinearGradient side(w, 0, 0, 0);
        side.setColorAt(0.0, WithAlpha(tokens::Ink(), 249));
        side.setColorAt(0.32, WithAlpha(tokens::Ink(), 242));
        side.setColorAt(0.50, WithAlpha(tokens::Ink(), 204));
        side.setColorAt(0.68, WithAlpha(tokens::Ink(), 77));
        side.setColorAt(0.84, WithAlpha(tokens::Ink(), 0));
        p.fillRect(QRectF(0, 0, w, h), side);
        if (l.tiny) {
            // Slightly wider ramp for the <=1080 window class.
            QLinearGradient wide(w, 0, 0, 0);
            wide.setColorAt(0.0, WithAlpha(tokens::Ink(), 249));
            wide.setColorAt(0.44, WithAlpha(tokens::Ink(), 242));
            wide.setColorAt(0.62, WithAlpha(tokens::Ink(), 194));
            wide.setColorAt(0.82, WithAlpha(tokens::Ink(), 77));
            wide.setColorAt(1.0, WithAlpha(tokens::Ink(), 41));
            p.fillRect(QRectF(0, 0, w, h), wide);
        }
    }
    // Top .74 -> 0 over 18% and bottom .86 -> 0 over 26%.
    QLinearGradient top(0, 0, 0, h * 0.18);
    top.setColorAt(0.0, WithAlpha(tokens::Ink(), 189));
    top.setColorAt(1.0, WithAlpha(tokens::Ink(), 0));
    p.fillRect(QRectF(0, 0, w, h * 0.18), top);
    QLinearGradient bottom(0, h, 0, h * 0.74);
    bottom.setColorAt(0.0, WithAlpha(tokens::Ink(), 219));
    bottom.setColorAt(1.0, WithAlpha(tokens::Ink(), 0));
    p.fillRect(QRectF(0, h * 0.74, w, h * 0.26), bottom);
    // Radial vignette centred at 28% 22%.
    QRadialGradient vignette(w * 0.28, h * 0.22, std::max(w, h) * 0.75);
    vignette.setColorAt(0.46, WithAlpha(tokens::Ink(), 0));
    vignette.setColorAt(1.0, WithAlpha(tokens::Ink(), 112));
    p.fillRect(QRectF(0, 0, w, h), vignette);
    p.restore();
}

void StartScreen::PaintHero(QPainter& p) {
    const EntryLayout l = ComputeEntryLayout(width(), height(), resumeAvailable_, PrimaryLabel());
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    // hero-glow behind the character, left side only. It may extend right to
    // fill the 52-58% visual hero area on wide windows, but never reaches the
    // copy column (hard stop 24px before copyLeft).
    QRadialGradient halo(l.hero.x() + l.hero.width() * 0.42, l.hero.y() + l.hero.height() * 0.28,
                         l.hero.width() * 1.05);
    halo.setColorAt(0.0, WithAlpha(tokens::RoseSoft(), 72));
    halo.setColorAt(0.48, WithAlpha(tokens::Rose(), 24));
    halo.setColorAt(0.72, WithAlpha(tokens::Rose(), 0));
    const qreal haloRight =
        l.narrow ? std::min(width() * 0.70, l.hero.right() + 16)
                 : std::max<qreal>(0, std::min(l.copyLeft - 24, l.hero.right() + width() * 0.10));
    p.fillRect(QRectF(0, 0, haloRight, height()), halo);
    // hero-floor shadow (hidden on narrow layouts).
    if (!l.narrow) {
        QRadialGradient shadow(l.hero.center().x() + l.hero.width() * 0.05, height() * 0.985,
                               std::min(width() * 0.46, l.hero.width() * 0.85) * 0.55);
        shadow.setColorAt(0.0, WithAlpha(tokens::Ink(), 214));
        shadow.setColorAt(0.46, WithAlpha(tokens::Ink(), 102));
        shadow.setColorAt(0.72, WithAlpha(tokens::Ink(), 0));
        p.fillRect(QRectF(0, height() - height() * 0.14, width() * 0.62, height() * 0.14), shadow);
    }
    if (!hero_.isNull()) {
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QRectF frame = l.hero;
        const qreal frameAspect = frame.width() / std::max<qreal>(1, frame.height());
        const qreal imgAspect = hero_.width() / qreal(std::max(1, hero_.height()));
        QRectF source(0, 0, hero_.width(), hero_.height());
        // Fixed hero frame + cover crop anchored top-center (ENTRY_SPEC §3.2):
        // never stretch, keep the face/upper body in frame.
        if (imgAspect > frameAspect) {
            const qreal srcW = hero_.height() * frameAspect;
            source = QRectF((hero_.width() - srcW) / 2.0, 0, srcW, hero_.height());
        } else if (imgAspect < frameAspect) {
            const qreal srcH = std::min<qreal>(hero_.height(), hero_.width() / frameAspect);
            source = QRectF(0, 0, hero_.width(), srcH);
        }
        p.drawPixmap(frame, hero_, source);
    }
    p.restore();
}

void StartScreen::PaintContent(QPainter& p) {
    const Theme& t = Dark();
    const EntryLayout l = ComputeEntryLayout(width(), height(), resumeAvailable_, PrimaryLabel());

    // Top bar: monogram + wordmark + sub. No age badge on the entry page.
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    QLinearGradient mark(l.brandMark.topLeft(), l.brandMark.bottomRight());
    mark.setColorAt(0.0, tokens::RoseSoft().lighter(112));
    mark.setColorAt(0.55, tokens::Rose());
    mark.setColorAt(1.0, tokens::Rose().darker(140));
    p.setPen(Qt::NoPen);
    p.setBrush(mark);
    p.drawEllipse(l.brandMark);
    Text(p, l.brandMark, QStringLiteral("M"), Display(20, true), tokens::TextOnRose(),
         Qt::AlignCenter);
    Text(p, l.brandName, QStringLiteral("MikuDanceStudio NG"), Display(l.brandPx, true), t.text,
         Qt::AlignLeft | Qt::AlignVCenter);
    Text(p, l.brandTag, QStringLiteral("AFTER DARK · 01"), Ui(12, true), tokens::Champagne(),
         Qt::AlignLeft | Qt::AlignVCenter);
    p.restore();

    const Qt::Alignment textAlign =
        l.narrow ? (Qt::AlignRight | Qt::AlignVCenter) : (Qt::AlignLeft | Qt::AlignVCenter);
    // Eyebrow with 28px champagne rule (desktop) / plain right-aligned (narrow).
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    if (!l.narrow) {
        p.fillRect(QRectF(l.eyebrow.left(), l.eyebrow.center().y() - 0.5, 28, 1),
                   WithAlpha(tokens::Champagne(), 166));
        Text(p, l.eyebrow.adjusted(40, 0, 0, 0), EntryEyebrow(resumeAvailable_), Ui(12, true),
             tokens::Champagne(), Qt::AlignLeft | Qt::AlignVCenter);
    } else {
        Text(p, l.eyebrow, EntryEyebrow(resumeAvailable_), Ui(12, true), tokens::Champagne(),
             Qt::AlignRight | Qt::AlignVCenter);
    }
    p.restore();

    // Title / lead.
    Text(p, l.title, TitleText(), Display(l.titlePx, true), t.text, textAlign);
    Text(p, l.lead, EntryLead(resumeAvailable_), Ui(l.leadPx), t.text2,
         (l.narrow ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignTop | Qt::TextWordWrap);

    if (!resumeAvailable_) {
        // Open-project link (with a champagne underline).
        const QString linkText = kOpenLabel;
        Text(p, l.openLink, linkText, Ui(13), t.text2,
             (l.narrow ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
        const QFontMetrics fm(Ui(13));
        const qreal linkW = fm.horizontalAdvance(linkText);
        const qreal underlineX = l.narrow ? l.openLink.right() - linkW : l.openLink.left();
        p.fillRect(QRectF(underlineX, l.openLink.bottom() - 4, linkW, 1),
                   WithAlpha(tokens::Champagne(), 82));

        // Interface selection cards (whole card clickable, visuals and hit rects
        // come from the same layout).
        auto card = [&](const QRectF& r, const QString& title, const QString& desc, bool selected,
                        const QString& badgeText, bool classicThumb) {
            QPainterPath path;
            path.addRoundedRect(r, 16, 16);
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);
            QLinearGradient cardBg(r.topLeft(), r.bottomLeft());
            if (selected) {
                cardBg.setColorAt(0.0, WithAlpha(tokens::Velvet(), 224));
                cardBg.setColorAt(1.0, WithAlpha(tokens::Ink(), 220));
            } else {
                cardBg.setColorAt(0.0, WithAlpha(tokens::Raised(), 166));
                cardBg.setColorAt(1.0, WithAlpha(tokens::Ink2(), 150));
            }
            p.fillPath(path, cardBg);
            p.setPen(QPen(selected ? WithAlpha(tokens::Rose(), 189) : t.line, HairlineWidth(p)));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            if (selected) {
                p.setPen(QPen(WithAlpha(tokens::Rose(), 82), HairlineWidth(p)));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(r.adjusted(2, 2, -2, -2), 14, 14);
            }
            const int pad = l.cardPad;
            const QRectF thumb(r.left() + pad, r.top() + pad, r.width() - 2 * pad, l.thumbH);
            QPainterPath tp;
            tp.addRoundedRect(thumb, 11, 11);
            {
                QLinearGradient tg(thumb.topLeft(), thumb.bottomRight());
                if (classicThumb) {
                    tg.setColorAt(0.0, tokens::Text().darker(106));
                    tg.setColorAt(1.0, tokens::Text().darker(118));
                } else {
                    tg.setColorAt(0.0, WithAlpha(tokens::Velvet(), 255));
                    tg.setColorAt(0.55, WithAlpha(tokens::Wine(), 255));
                    tg.setColorAt(1.0, tokens::Ink());
                }
                p.fillPath(tp, tg);
            }
            // Small layout schematic inside the thumbnail.
            if (classicThumb) {
                const QRectF side(thumb.left() + thumb.width() * 0.05,
                                  thumb.top() + thumb.height() * 0.10, thumb.width() * 0.25,
                                  thumb.height() * 0.78);
                const QRectF view(thumb.left() + thumb.width() * 0.34,
                                  thumb.top() + thumb.height() * 0.10, thumb.width() * 0.58,
                                  thumb.height() * 0.62);
                const QRectF strip(thumb.left() + thumb.width() * 0.05,
                                   thumb.bottom() - thumb.height() * 0.23, thumb.width() * 0.90,
                                   thumb.height() * 0.17);
                p.fillRect(side, WithAlpha(tokens::Ink(), 200));
                p.fillRect(view, WithAlpha(tokens::TextTertiary(), 140));
                p.fillRect(strip, WithAlpha(tokens::Ink(), 170));
            } else {
                const QRectF top(thumb.left() + 10, thumb.top() + 7, thumb.width() - 20, 5);
                p.setPen(Qt::NoPen);
                p.setBrush(WithAlpha(tokens::Text(), 52));
                p.drawRoundedRect(top, 2.5, 2.5);
                p.setBrush(WithAlpha(tokens::HudSolid(), 190));
                p.drawRoundedRect(QRectF(thumb.left() + 10, thumb.top() + thumb.height() * 0.28,
                                         std::max<qreal>(10, thumb.width() * 0.06),
                                         thumb.height() * 0.48),
                                  3, 3);
                p.drawRoundedRect(QRectF(thumb.right() - 10 - thumb.width() * 0.13,
                                         thumb.top() + thumb.height() * 0.28, thumb.width() * 0.13,
                                         thumb.height() * 0.40),
                                  4, 4);
                p.drawRoundedRect(QRectF(thumb.center().x() - thumb.width() * 0.16,
                                         thumb.bottom() - thumb.height() * 0.20,
                                         thumb.width() * 0.32, 7),
                                  3.5, 3.5);
                QLinearGradient fig(thumb.center().x(), thumb.top() + thumb.height() * 0.25,
                                    thumb.center().x(), thumb.bottom());
                fig.setColorAt(0.0, tokens::RoseSoft());
                fig.setColorAt(1.0, tokens::Velvet());
                p.setBrush(fig);
                p.drawRoundedRect(QRectF(thumb.center().x() - thumb.width() * 0.045,
                                         thumb.top() + thumb.height() * 0.30, thumb.width() * 0.09,
                                         thumb.height() * 0.48),
                                  6, 6);
            }
            // Radio + name line + badge.
            const qreal lineY = thumb.bottom() + 8;
            const QPointF dot(r.left() + pad + 8, lineY + 11.5);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(selected ? tokens::Rose() : tokens::Strong(), 1.5));
            p.drawEllipse(dot, 8, 8);
            if (selected) {
                p.setPen(Qt::NoPen);
                p.setBrush(tokens::Rose());
                p.drawEllipse(dot, 4.5, 4.5);
            }
            Text(p, QRectF(r.left() + pad + 24, lineY, r.width() - 2 * pad - 24, 23), title,
                 Display(19, true), t.text, Qt::AlignLeft | Qt::AlignVCenter);
            if (!badgeText.isEmpty()) {
                const QFontMetrics bfm(Ui(12, true));
                const qreal bw = bfm.horizontalAdvance(badgeText) + 16;
                const QRectF chip(r.right() - pad - bw, lineY + 2, bw, 20);
                p.setPen(Qt::NoPen);
                p.setBrush(tokens::Rose());
                p.drawRoundedRect(chip, 10, 10);
                Text(p, chip, badgeText, Ui(12, true), tokens::TextOnRose(), Qt::AlignCenter);
            }
            const qreal descY = lineY + 23 + 4;
            Text(p, QRectF(r.left() + pad, descY, r.width() - 2 * pad, r.bottom() - descY - 4),
                 desc, Ui(14), t.text2, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap);
            p.restore();
        };
        // A second variant of the card: on narrow layouts the description sits
        // under a taller line row; measurement already used 23 + 4.
        card(l.stageCard, kStageTitle, kStageDesc, choice_ == 0, kRecommended, false);
        card(l.classicCard, kClassicTitle, kClassicDesc, choice_ == 1, {}, true);

        Text(p, l.schematic, kSchematic, Ui(12), t.text3, Qt::AlignLeft | Qt::AlignVCenter);

        // Remember-my-choice checkbox.
        const QRectF box(l.remember.left() + 8, l.remember.center().y() - 8.5, 17, 17);
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(rememberChoice_ ? tokens::Champagne() : t.lineStrong, HairlineWidth(p)));
        p.setBrush(rememberChoice_ ? tokens::Champagne() : WithAlpha(tokens::Text(), 13));
        p.drawRoundedRect(box, 5, 5);
        if (rememberChoice_) {
            p.setPen(QPen(tokens::TextOnRose(), 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawLine(QPointF(box.left() + 3.5, box.center().y()),
                       QPointF(box.center().x() - 1.5, box.bottom() - 4));
            p.drawLine(QPointF(box.center().x() - 1.5, box.bottom() - 4),
                       QPointF(box.right() - 3.5, box.top() + 4));
        }
        p.restore();
        Text(p, l.remember.adjusted(8 + 17 + 8, 0, 0, 0), kRememberText, Ui(13), t.text2);
    } else {
        // Return visit: recent project head + one row (real recent project).
        p.save();
        p.setPen(t.line);
        p.drawLine(QPointF(l.recentHead.left(), l.recentHead.bottom()),
                   QPointF(l.recentHead.right(), l.recentHead.bottom()));
        p.restore();
        Text(p, l.recentHead, QStringLiteral("最近工程"), Ui(12, true), t.text3,
             Qt::AlignLeft | Qt::AlignVCenter);
        // Selected recent row.
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(QRectF(l.recentRow.left(), l.recentRow.center().y() - 1.5, 6, 6),
                   tokens::Rose());
        p.restore();
        Text(p, l.recentRow.adjusted(16, 0, -8, 0), resumeLabel_, Mono(14, true), t.text,
             Qt::AlignLeft | Qt::AlignVCenter);
    }

    // Demo hint.
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    {
        QPainterPath diamond;
        const QPointF c(l.demoNote.left() + 6, l.demoNote.top() + 8);
        diamond.moveTo(c.x(), c.y() - 4);
        diamond.lineTo(c.x() + 4, c.y());
        diamond.lineTo(c.x(), c.y() + 4);
        diamond.lineTo(c.x() - 4, c.y());
        diamond.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(tokens::Rose());
        p.drawPath(diamond);
    }
    p.restore();
    Text(p, l.demoNote.adjusted(18, 0, 0, 0), EntryNote(resumeAvailable_), Ui(12), t.text3,
         Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap);

    Text(p, l.footer, kEntryFooter, Ui(12), t.text3, Qt::AlignLeft | Qt::AlignVCenter);

    // Visible 2px focus ring for keyboard users (Focus token).
    if (focusIndex_ >= 0 && focusVisible_) {
        const QRectF ring = FocusRingRect();
        if (ring.isValid()) {
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(tokens::Focus(), 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(ring, 12, 12);
            p.restore();
        }
    }
}

void StartScreen::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    PaintBackground(p);
    // Wide layouts keep the illustration full-colour: the scrim only protects
    // the right copy column (the hero frame never reaches it), so it is painted
    // underneath the hero. Narrow layouts overlap copy and hero, keep the scrim
    // above the hero so the right-aligned text stays readable.
    if (width() <= 900) {
        PaintHero(p);
        PaintScrim(p);
    } else {
        PaintScrim(p);
        PaintHero(p);
    }
    PaintContent(p);
}

void StartScreen::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton)
        return;
    const QPointF pos = e->position();
    const auto focusOn = [this, pos](const QRectF& rect, const QString& item) {
        if (!rect.contains(pos))
            return false;
        const QStringList items = FocusItems();
        focusIndex_ = items.indexOf(item);
        focusVisible_ = false;
        setFocus();
        update();
        return true;
    };
    if (!resumeAvailable_) {
        if (focusOn(stageCard_, QStringLiteral("stage"))) {
            SetInterfaceChoice(0);
            return;
        }
        if (focusOn(classicCard_, QStringLiteral("classic"))) {
            SetInterfaceChoice(1);
            return;
        }
        if (focusOn(rememberRect_, QStringLiteral("remember"))) {
            SetRememberChoice(!rememberChoice_);
            return;
        }
        if (focusOn(openRect_, QStringLiteral("open")) && onOpenProject) {
            onOpenProject();
            return;
        }
    } else if (focusOn(recentRect_, QStringLiteral("recent")) && onContinue) {
        onContinue();
        return;
    }
    QWidget::mousePressEvent(e);
}

void StartScreen::keyPressEvent(QKeyEvent* e) {
    const QStringList items = FocusItems();
    if (items.isEmpty()) {
        QWidget::keyPressEvent(e);
        return;
    }
    const int count = items.size();
    if (e->key() == Qt::Key_Tab || e->key() == Qt::Key_Backtab) {
        const bool back = e->key() == Qt::Key_Backtab || (e->modifiers() & Qt::ShiftModifier);
        if (focusIndex_ < 0)
            focusIndex_ = back ? count - 1 : 0;
        else
            focusIndex_ = (focusIndex_ + (back ? -1 : 1) + count) % count;
        focusVisible_ = true;
        update();
        e->accept();
        return;
    }
    if (e->key() == Qt::Key_Left || e->key() == Qt::Key_Up || e->key() == Qt::Key_Right ||
        e->key() == Qt::Key_Down) {
        const bool back = e->key() == Qt::Key_Left || e->key() == Qt::Key_Up;
        if (focusIndex_ < 0)
            focusIndex_ = back ? count - 1 : 0;
        else
            focusIndex_ = (focusIndex_ + (back ? -1 : 1) + count) % count;
        focusVisible_ = true;
        update();
        e->accept();
        return;
    }
    if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Space) &&
        focusIndex_ >= 0 && focusIndex_ < count) {
        ActivateItem(items.at(focusIndex_));
        focusVisible_ = true;
        e->accept();
        return;
    }
    QWidget::keyPressEvent(e);
}

bool StartScreen::focusNextPrevChild(bool) {
    // Tab is handled by keyPressEvent so painted cards/links enter the focus
    // chain (native buttons are NoFocus).
    return false;
}

// ---------------------------------------------------------------- CoachOverlay
CoachOverlay::CoachOverlay(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_NoSystemBackground, true);
    next_ = new QPushButton(QStringLiteral("下一步 →"), this);
    next_->setStyleSheet(
        StyleButton(tokens::RoseSoft(), tokens::Rose(), tokens::TextOnRose(), 18, 13, true));
    skip_ = new QPushButton(QStringLiteral("跳过引导 →"), this);
    skip_->setStyleSheet(StyleGlassButton(tokens::TextSecondary(), 15, 12));
    connect(next_, &QPushButton::clicked, this, [this] {
        if (onNext)
            onNext();
    });
    connect(skip_, &QPushButton::clicked, this, [this] {
        if (onSkip)
            onSkip();
    });
    card_ = QRectF();
}

QString CoachOverlay::Title() const {
    return StepTitles().value(step_);
}
QString CoachOverlay::NextLabel() const {
    return next_->text();
}
bool CoachOverlay::NextEnabled() const {
    return next_->isEnabled();
}
QPointF CoachOverlay::NextButtonCenter() const {
    return QRectF(next_->geometry()).center();
}
QPointF CoachOverlay::SkipButtonCenter() const {
    return QRectF(skip_->geometry()).center();
}

bool CoachOverlay::AcceptsPointer(const QPointF& point) const {
    if (hole_.isValid() && !hole_.isEmpty()) {
        QPainterPath hole;
        hole.addRoundedRect(hole_, 24, 24);
        if (hole.contains(point))
            return false;
    }
    if (QRectF(next_->geometry()).contains(point) || QRectF(skip_->geometry()).contains(point))
        return true;
    return rect().contains(point.toPoint());
}

void CoachOverlay::SetStep(int index, const QRectF& hole) {
    step_ = std::clamp(index, 0, 2);
    hole_ = hole;
    // The ready state belongs to the step, not to a previous SetGoalMet call.
    next_->setEnabled(goalMet_);
    next_->setText(goalMet_ ? NextLabels().value(step_) : QStringLiteral("先完成目标"));
    update();
}

void CoachOverlay::SetGoalMet(bool met) {
    if (goalMet_ == met) {
        update();
        return;
    }
    goalMet_ = met;
    next_->setEnabled(met);
    next_->setText(met ? NextLabels().value(step_) : QStringLiteral("先完成目标"));
    update();
}

void CoachOverlay::SetCardRect(const QRectF& card) {
    if (card_ == card)
        return;
    card_ = card;
    PlaceButtons();
    update();
}

void CoachOverlay::PlaceButtons() {
    skip_->setGeometry(QRect(width() - 28 - 118, 26, 118, 30));
    next_->setGeometry(
        QRect(int(card_.right() - 20 - 150), int(card_.bottom() - 20 - 36), 150, 36));
}

void CoachOverlay::resizeEvent(QResizeEvent*) {
    if (card_.isEmpty())
        card_ = QRectF(44, height() - 44 - 206, 404, 206);
    PlaceButtons();
}

void CoachOverlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const Theme& t = Dark();

    // Scrim is painted with an alpha gradient and the hole is left transparent
    // (alpha 0): no binary window mask clips the rounded hole anymore.
    p.setPen(Qt::NoPen);
    if (hole_.isValid() && !hole_.isEmpty()) {
        QPainterPath scrim;
        scrim.addRect(QRectF(rect()));
        QPainterPath hole;
        hole.addRoundedRect(hole_, 24, 24);
        QLinearGradient g(0, 0, 0, height());
        g.setColorAt(0.0, QColor(4, 3, 8, 178));
        g.setColorAt(1.0, QColor(4, 3, 8, 140));
        p.fillPath(scrim.subtracted(hole), g);
        p.setPen(QPen(QColor(255, 255, 255, 52), HairlineWidth(p)));
        p.setBrush(Qt::NoBrush);
        p.drawPath(hole);
    } else {
        Scrim(p, QRectF(rect()), 158);
    }

    const QRectF chip(28, 26, 196, 30);
    Glass(p, chip, 15,
          QColor(tokens::Rose().red(), tokens::Rose().green(), tokens::Rose().blue(), 36));
    PaintIcon(p, Icon::Spark, QRectF(40, 33, 13, 13), t.roseSoft, 1.6);
    Text(p, QRectF(58, 26, 160, 30), QStringLiteral("新手引导 · 第 %1 步 / 3").arg(step_ + 1),
         Ui(12), tokens::RoseSoft());

    const QRectF goal(width() / 2.0 - 150, 26, 300, 30);
    Glass(p, goal, 16, tokens::Hud(204));
    if (goalMet_) {
        p.setBrush(tokens::RoseSoft());
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(goal.left() + 18, goal.center().y()), 7, 7);
        Text(p, QRectF(goal.left() + 30, 26, 250, 30),
             StepGoals()[step_] + QStringLiteral(" · 完成"), Ui(12), tokens::RoseSoft(),
             Qt::AlignLeft | Qt::AlignVCenter);
    } else {
        Text(p, goal, StepGoals()[step_], Ui(12), t.text2, Qt::AlignCenter);
    }

    const QRectF card = card_.isEmpty() ? QRectF(44, height() - 250, 404, 206) : card_;
    Glass(p, card, 20, tokens::Hud(236), t.lineStrong);
    Text(p, card.adjusted(20, 18, -20, 0), StepEyebrows()[step_], Ui(12), t.text3,
         Qt::AlignLeft | Qt::AlignTop);
    PaintIcon(p,
              step_ == 0   ? Icon::Camera
              : step_ == 1 ? Icon::Hand
                           : Icon::Pose,
              QRectF(card.left() + 20, card.top() + 40, 18, 18), t.roseSoft, 1.8);
    Text(p, QRectF(card.left() + 46, card.top() + 36, 300, 26), StepTitles()[step_],
         Display(18, true), t.text);
    Text(p, QRectF(card.left() + 20, card.top() + 74, card.width() - 40, 60), StepDescs()[step_],
         Ui(13), t.text2, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap);
    if (!goalMet_)
        Text(p, QRectF(card.left() + 20, card.top() + 140, card.width() - 40, 18),
             QStringLiteral("在画面里做一次就会点亮 · 也可以先跳过"), Ui(12), t.roseSoft);
    for (int i = 0; i < 3; ++i) {
        const QRectF dot(card.left() + 20 + i * 13, card.bottom() - 28, i == step_ ? 20 : 8, 8);
        QPainterPath dp;
        dp.addRoundedRect(dot, 4, 4);
        p.fillPath(dp, i == step_ ? t.rose : t.lineStrong);
    }
}

// ---------------------------------------------------------------- PerfHud
PerfHud::PerfHud(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFixedSize(260, 116);
    for (int i = 0; i < 40; ++i)
        spark_.push_back(40 + (i * 53) % 60);
}

void PerfHud::SetStats(const Stats& stats) {
    stats_ = stats;
    const int fps = stats.fps > 0 ? stats.fps : 0;
    for (int i = 0; i < spark_.size(); ++i)
        spark_[i] =
            fps > 0 ? std::clamp(int(fps * (0.7 + ((i * 53) % 13) / 13.0 * 0.55)), 8, 100) : 4;
    update();
}

void PerfHud::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const Theme& t = Dark();
    Glass(p, QRectF(rect()), 12, tokens::Hud(224));
    const QString fpsText = stats_.fps >= 0 ? QString::number(stats_.fps) : QStringLiteral("N/A");
    Text(p, QRectF(12, 6, 70, 26), fpsText, Mono(20), t.text);
    Text(p, QRectF(12 + QFontMetrics(Mono(20)).horizontalAdvance(fpsText), 14, 30, 16),
         QStringLiteral("FPS"), Mono(12), t.text3);
    const QString msText = stats_.frameMs >= 0 ? Num(stats_.frameMs, 1) + QStringLiteral(" ms")
                                               : QStringLiteral("N/A");
    const QString lowText = stats_.low >= 0
                                ? QStringLiteral("1% low ") + QString::number(stats_.low)
                                : QStringLiteral("1% low N/A");
    Text(p, QRectF(108, 14, 72, 16), msText, Mono(12), t.text2);
    Text(p, QRectF(184, 14, 68, 16), lowText, Mono(12), t.text3);
    const QString path = stats_.path.isEmpty() ? QStringLiteral("N/A") : stats_.path;
    const QString backend = stats_.backend.isEmpty() ? QStringLiteral("N/A") : stats_.backend;
    const QString pathLine = path + QStringLiteral(" · ") + backend;
    Text(p, QRectF(12, 38, 236, 16),
         QFontMetrics(Mono(12)).elidedText(pathLine, Qt::ElideRight, 236), Mono(12), t.text2);
    const QString resolution =
        stats_.resolution.isEmpty() ? QStringLiteral("N/A") : stats_.resolution;
    const QString vram = stats_.vram >= 0 ? Num(stats_.vram, 1) : QStringLiteral("N/A");
    const QString rt = stats_.rt.isEmpty() ? QStringLiteral("N/A") : stats_.rt;
    const QString detail =
        resolution + QStringLiteral(" · VRAM ") + vram + QStringLiteral(" · 光追 ") + rt;
    Text(p, QRectF(12, 58, 236, 16), QFontMetrics(Mono(12)).elidedText(detail, Qt::ElideRight, 236),
         Mono(12), t.text3);
    if (!stats_.fallbackReason.isEmpty()) {
        const QString fallback = QStringLiteral("回退 · ") + stats_.fallbackReason;
        Text(p, QRectF(12, 78, 236, 16),
             QFontMetrics(Ui(12)).elidedText(fallback, Qt::ElideRight, 236), Ui(12),
             tokens::Warning());
    } else {
        const QRectF bars(12, 86, 236, 18);
        const qreal w = bars.width() / spark_.size();
        for (int i = 0; i < spark_.size(); ++i) {
            const int h = std::clamp(spark_[i], 6, 100);
            p.fillRect(QRectF(bars.left() + i * w, bars.bottom() - bars.height() * h / 100.0, w - 1,
                              bars.height() * h / 100.0),
                       QColor(tokens::Success().red(), tokens::Success().green(),
                              tokens::Success().blue(), 170));
        }
    }
}

// ---------------------------------------------------------------- RenderSheet
RenderSheet::RenderSheet(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_NoSystemBackground, true);
    paths_ = {
        {QStringLiteral("Ray-MMD"), QStringLiteral("19 pass PBR · 读 ray.txt"),
         QStringLiteral("默认"), QStringLiteral("关"), 0},
        {QStringLiteral("MMD 固定管线"), QStringLiteral("原版 9.32 toon"), QStringLiteral("兼容"),
         QStringLiteral("关"), 0},
        {QStringLiteral("RayTracing · CPU"), QStringLiteral("参考实现 · 只做验证"),
         QStringLiteral("参考"), QStringLiteral("开 · CPU"), 0},
        {QStringLiteral("RayTracing · GPU"), QStringLiteral("路径追踪预览 · 2 spp"),
         QStringLiteral("实验"), QStringLiteral("开 · RayQuery"), 0},
    };
    info_.resize(paths_.size());
    start_ = new QPushButton(QStringLiteral("开始导出"), this);
    start_->setStyleSheet(StyleButton(tokens::RoseSoft(), tokens::Rose(), tokens::TextOnRose(),
                                      tokens::kRadiusCard, 13, true));
    cancel_ = new QPushButton(QStringLiteral("取消导出"), this);
    cancel_->setStyleSheet(StyleGlassButton(tokens::Text(), tokens::kRadiusCard, 13));
    cancel_->setEnabled(false);
    choose_ = new QPushButton(QStringLiteral("选择…"), this);
    choose_->setStyleSheet(StyleGlassButton(tokens::Text(), tokens::kRadiusControl, 12));
    close_ = new QPushButton(QStringLiteral("✕"), this);
    close_->setStyleSheet(StyleGlassButton(tokens::TextSecondary(), 17, 13));
    connect(close_, &QPushButton::clicked, this, [this] { Close(); });
    connect(start_, &QPushButton::clicked, this, [this] {
        if (export_.running)
            return;
        QString error;
        if (!ApplyExportEdits(&error)) {
            SetExportStatus(error, true);
            return;
        }
        if (onExportStart)
            onExportStart();
    });
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (export_.running && onExportCancel)
            onExportCancel();
    });
    connect(choose_, &QPushButton::clicked, this, [this] {
        if (onChooseDestination)
            onChooseDestination();
    });
    const auto makeEdit = [this](const char* name, const QString& tooltip) {
        auto* edit = new QLineEdit(this);
        edit->setObjectName(QString::fromLatin1(name));
        edit->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        edit->setStyleSheet(
            QStringLiteral("QLineEdit{background:rgba(%1,%2,%3,255);color:%4;"
                           "border:1px solid %5;border-radius:6px;padding:2px 6px;font-size:12px;"
                           "selection-background-color:%6;}"
                           "QLineEdit:focus{border:2px solid %7;}")
                .arg(tokens::Raised().red())
                .arg(tokens::Raised().green())
                .arg(tokens::Raised().blue())
                .arg(tokens::Text().name(), tokens::Strong().name(QColor::HexArgb),
                     tokens::Rose().name(), tokens::Focus().name()));
        edit->setToolTip(tooltip);
        connect(edit, &QLineEdit::editingFinished, this, [this] {
            QString error;
            if (!ApplyExportEdits(&error))
                SetExportStatus(error, true);
        });
        return edit;
    };
    rangeEdit_ = makeEdit("velvet.export.range", QStringLiteral("起止帧，例如 0-300"));
    rateEdit_ = makeEdit("velvet.export.rate", QStringLiteral("帧率，例如 30 或 30000/1001"));
    sizeEdit_ = makeEdit("velvet.export.size", QStringLiteral("宽x高，例如 1920x1080"));
    hide();
}

void RenderSheet::Open() {
    open_ = true;
    show();
    raise();
    update();
}
void RenderSheet::Close() {
    const bool wasOpen = open_;
    open_ = false;
    hide();
    if (wasOpen && onClose)
        onClose();
}

void RenderSheet::SetIndex(int index) {
    index_ = std::clamp(index, 0, int(paths_.size()) - 1);
    update();
}
void RenderSheet::SetActivePath(int index) {
    SetIndex(index);
}

void RenderSheet::SetPathState(int requested, int actual, bool prepared,
                               const QString& fallbackReason) {
    index_ = std::clamp(requested, 0, int(paths_.size()) - 1);
    actualIndex_ = std::clamp(actual, 0, int(paths_.size()) - 1);
    prepared_ = prepared;
    fallbackReason_ = fallbackReason;
    update();
}

QString RenderSheet::PathName() const {
    return paths_[index_].name;
}
QString RenderSheet::RayLabel() const {
    return paths_[index_].rt;
}

void RenderSheet::SetPathInfo(int index, const PathInfo& info) {
    if (index < 0 || index >= info_.size())
        return;
    info_[index] = info;
    update();
}

const RenderSheet::PathInfo& RenderSheet::Path(int index) const {
    static const PathInfo empty;
    if (index < 0 || index >= info_.size())
        return empty;
    return info_[index];
}

bool RenderSheet::PathAvailable(int index) const {
    return Path(index).available;
}

void RenderSheet::SetLiveStats(const PerfHud::Stats& stats) {
    live_ = stats;
    update();
}

void RenderSheet::SetExportInfo(const ExportInfo& info) {
    export_ = info;
    start_->setText(export_.running ? QStringLiteral("导出中…") : QStringLiteral("开始导出"));
    start_->setEnabled(!export_.running);
    cancel_->setEnabled(export_.running);
    choose_->setEnabled(!export_.running);
    SyncExportEdits();
    update();
}

void RenderSheet::SetExportProgress(unsigned done, unsigned total) {
    export_.done = done;
    export_.total = total;
    update();
}

void RenderSheet::SetExportRunning(bool running) {
    export_.running = running;
    start_->setText(running ? QStringLiteral("导出中…") : QStringLiteral("开始导出"));
    start_->setEnabled(!running);
    cancel_->setEnabled(running);
    choose_->setEnabled(!running);
    update();
}

void RenderSheet::SetExportStatus(const QString& status, bool error) {
    export_.status = status;
    export_.statusError = error;
    update();
}

void RenderSheet::SetFormat(int format) {
    export_.format = std::clamp(format, 0, 1);
    update();
}

void RenderSheet::SetDestination(const QString& destination) {
    export_.destination = destination;
    update();
}

void RenderSheet::SyncExportEdits() {
    if (!rangeEdit_)
        return;
    rangeEdit_->setText(QStringLiteral("%1-%2").arg(export_.first).arg(export_.last));
    sizeEdit_->setText(QStringLiteral("%1x%2").arg(export_.width).arg(export_.height));
    rateEdit_->setText(
        export_.rateDenominator == 1
            ? QString::number(export_.rateNumerator)
            : QStringLiteral("%1/%2").arg(export_.rateNumerator).arg(export_.rateDenominator));
}

bool RenderSheet::ApplyExportEdits(QString* error) {
    const auto fail = [&](const QString& message) {
        editError_ = message;
        if (error)
            *error = message;
        return false;
    };
    static const QRegularExpression rangePattern(
        QStringLiteral("^\\s*(\\d+)\\s*(?:-|–|—|~|\\.\\.)\\s*(\\d+)\\s*$"));
    static const QRegularExpression sizePattern(
        QStringLiteral("^\\s*(\\d+)\\s*[xX×*]\\s*(\\d+)\\s*$"));
    static const QRegularExpression ratePattern(
        QStringLiteral("^\\s*(\\d+)(?:\\s*/\\s*(\\d+))?\\s*$"));
    const auto range = rangePattern.match(rangeEdit_->text());
    if (!range.hasMatch())
        return fail(QStringLiteral("帧范围无效：请写成「起始-结束」，例如 0-300"));
    const auto size = sizePattern.match(sizeEdit_->text());
    if (!size.hasMatch())
        return fail(QStringLiteral("分辨率无效：请写成「宽x高」，例如 1920x1080"));
    const auto rate = ratePattern.match(rateEdit_->text());
    if (!rate.hasMatch())
        return fail(QStringLiteral("帧率无效：请写成 30 或 30000/1001"));

    const unsigned first = range.captured(1).toUInt();
    const unsigned last = range.captured(2).toUInt();
    const unsigned width = size.captured(1).toUInt();
    const unsigned height = size.captured(2).toUInt();
    const unsigned numerator = rate.captured(1).toUInt();
    const unsigned denominator = rate.captured(2).isEmpty() ? 1u : rate.captured(2).toUInt();
    if (first > last)
        return fail(QStringLiteral("帧范围无效：起始帧不能大于结束帧"));
    if (last >= 30u * 60 * 60 * 6)
        return fail(QStringLiteral("帧范围无效：结束帧必须小于 648000"));
    if (!width || !height || width > 8192 || height > 8192)
        return fail(QStringLiteral("分辨率无效：宽高必须在 1–8192 之间"));
    if (std::uint64_t(width) * height > 16777216)
        return fail(QStringLiteral("分辨率无效：像素总数超过 16777216"));
    if (!numerator || !denominator || numerator > 120000 || denominator > 10000)
        return fail(QStringLiteral("帧率无效：分子 1–120000，分母 1–10000"));
    const double fps = double(numerator) / double(denominator);
    if (fps < 1.0 || fps > 120.0)
        return fail(QStringLiteral("帧率无效：必须在 1–120 fps 之间"));

    export_.first = first;
    export_.last = last;
    export_.width = width;
    export_.height = height;
    export_.rateNumerator = numerator;
    export_.rateDenominator = denominator;
    export_.edited = true;
    editError_.clear();
    if (error)
        error->clear();
    SyncExportEdits();
    update();
    return true;
}

void RenderSheet::ResetExportEdits() {
    export_.edited = false;
    editError_.clear();
}

void RenderSheet::resizeEvent(QResizeEvent*) {
    const SheetFit fit = FitSheet(width(), height());
    const QRectF card(0, 0, kSheetDesignW, kSheetDesignH);
    const QRectF rightCol(card.left() + 860, card.top() + 124, 300, 560);
    close_->setGeometry(MapRectInt(fit, QRectF(card.right() - 52, card.top() + 14, 34, 34)));
    start_->setGeometry(MapRectInt(fit, QRectF(card.right() - 340, card.bottom() - 64, 324, 38)));
    cancel_->setGeometry(MapRectInt(fit, QRectF(card.right() - 340, card.bottom() - 108, 324, 38)));
    choose_->setGeometry(
        MapRectInt(fit, QRectF(rightCol.right() - 80, rightCol.top() + 180, 80, 26)));
    rangeEdit_->setGeometry(MapRectInt(
        fit, QRectF(rightCol.left() + 70, rightCol.top() + 2, rightCol.width() - 70, 24)));
    sizeEdit_->setGeometry(MapRectInt(
        fit, QRectF(rightCol.left() + 70, rightCol.top() + 32, rightCol.width() - 70, 24)));
    rateEdit_->setGeometry(MapRectInt(
        fit, QRectF(rightCol.left() + 70, rightCol.top() + 62, rightCol.width() - 70, 24)));
    hit_.clear();
    for (int i = 0; i < paths_.size(); ++i)
        hit_.push_back(MapRect(fit, QRectF(card.left() + 16, card.top() + 132 + i * 62, 268, 54)));
    formatPng_ = MapRect(fit, QRectF(rightCol.left(), rightCol.top() + 146, 74, 26));
    formatMp4_ = MapRect(fit, QRectF(rightCol.left() + 84, rightCol.top() + 146, 74, 26));
}

void RenderSheet::mousePressEvent(QMouseEvent* e) {
    if (!open_)
        return;
    for (int i = 0; i < hit_.size(); ++i) {
        if (!hit_[i].contains(e->position()))
            continue;
        if (!info_[i].available) {
            SetExportStatus(QStringLiteral("该路径不可用：") + info_[i].reason, true);
            return;
        }
        index_ = i;
        if (onPathSelect)
            onPathSelect(i);
        update();
        return;
    }
    if (formatPng_.contains(e->position()) || formatMp4_.contains(e->position())) {
        const int format = formatPng_.contains(e->position()) ? 0 : 1;
        SetFormat(format);
        if (onFormatChanged)
            onFormatChanged(format);
        return;
    }
    const SheetFit fit = FitSheet(width(), height());
    if (!fit.card.contains(e->position()))
        Close();
}

void RenderSheet::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const Theme& t = Dark();
    Scrim(p, QRectF(rect()), 158);
    const SheetFit fit = FitSheet(width(), height());
    p.save();
    p.translate(fit.origin);
    p.scale(fit.scale, fit.scale);
    const QRectF card(0, 0, kSheetDesignW, kSheetDesignH);
    Glass(p, card, tokens::kRadiusPanel, tokens::Hud(250));
    Text(p, QRectF(card.left() + 20, card.top() + 16, 300, 24), QStringLiteral("渲染与导出"),
         Display(16, true), t.text);
    Text(p, QRectF(card.left() + 20, card.top() + 40, 500, 18),
         QStringLiteral("渲染路径 · 实时指标 · 输出"), Ui(12), t.text3);

    auto number = [](int value) {
        return value >= 0 ? QString::number(value) : QStringLiteral("N/A");
    };
    auto milliseconds = [&](double value) {
        return value >= 0 ? Num(value, 1) + QStringLiteral(" ms") : QStringLiteral("N/A");
    };
    auto textOrNa = [](const QString& value) {
        return value.isEmpty() ? QStringLiteral("N/A") : value;
    };

    const QRectF strip(card.left(), card.top() + 64, card.width(), 52);
    p.fillRect(strip, tokens::Soft());
    p.fillRect(QRectF(strip.left(), strip.bottom() - 1, strip.width(), 1), t.line);
    Text(p, QRectF(strip.left() + 20, strip.top() + 6, 80, 30), number(live_.fps), Mono(21),
         t.text);
    Text(p, QRectF(strip.left() + 20 + 56, strip.top() + 20, 34, 16), QStringLiteral("FPS"),
         Mono(12), t.text3);
    Text(p, QRectF(strip.left() + 120, strip.top() + 18, 86, 16), milliseconds(live_.frameMs),
         Mono(12), t.text2);
    Text(p, QRectF(strip.left() + 206, strip.top() + 18, 100, 16),
         QStringLiteral("1% low ") + number(live_.low), Mono(12), t.text2);
    Text(p, QRectF(strip.left() + 314, strip.top() + 18, 200, 16),
         textOrNa(live_.path) + QStringLiteral(" · ") + textOrNa(live_.backend), Mono(12), t.text2);
    Text(p, QRectF(strip.left() + 522, strip.top() + 18, 130, 16), textOrNa(live_.resolution),
         Mono(12), t.text2);
    Text(p, QRectF(strip.left() + 654, strip.top() + 18, 130, 16),
         QStringLiteral("VRAM ") + (live_.vram >= 0 ? Num(live_.vram, 1) : QStringLiteral("N/A")),
         Mono(12), t.text2);
    Text(p, QRectF(strip.left() + 790, strip.top() + 18, 130, 16),
         QStringLiteral("光追 ") + textOrNa(live_.rt), Mono(12), t.text2);
    Text(p, QRectF(strip.right() - 192, strip.top() + 18, 172, 16),
         QStringLiteral("生效路径见下方"), Ui(12), t.text3, Qt::AlignRight | Qt::AlignVCenter);

    const QRectF leftCol(card.left() + 16, card.top() + 128, 288, 560);
    const QRectF midCol(card.left() + 320, card.top() + 128, 520, 560);
    const QRectF rightCol(card.left() + 860, card.top() + 128, 300, 560);
    Text(p, QRectF(leftCol.left(), leftCol.top() - 20, 200, 16), QStringLiteral("渲染路径（选择）"),
         Ui(12), t.text3);
    for (int i = 0; i < paths_.size(); ++i) {
        const QRectF r = MapRect(SheetFit{1.0, QPointF(0, 0), card},
                                 QRectF(card.left() + 16, card.top() + 132 + i * 62, 268, 54));
        const PathInfo& info = info_[i];
        const bool requested = i == index_;
        const bool actual = prepared_ && i == actualIndex_;
        const bool fallback = PathFallback();
        Glass(p, r, 10,
              requested ? QColor(255, 95, 139, 26)
                        : (info.available ? Rgb(255, 255, 255, 8) : Rgb(255, 255, 255, 5)),
              requested ? QColor(255, 95, 139, 153) : t.line);
        if (requested) {
            p.setPen(QPen(QColor(255, 95, 139, 153), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r, 10, 10);
        }
        if (actual) {
            // The row that actually rendered the last frame. When it differs
            // from the selection, both are marked so the fallback is visible.
            p.setBrush(fallback ? tokens::Warning() : tokens::Success());
            p.setPen(Qt::NoPen);
            p.drawEllipse(QPointF(r.right() - 12, r.top() + 12), 4, 4);
        }
        p.setBrush(!info.available ? t.lineStrong : (requested ? t.rose : t.text3));
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(r.left() + 14, r.top() + 12), 4, 4);
        Text(p, QRectF(r.left() + 26, r.top() + 4, 170, 18), paths_[i].name, Ui(13, true),
             info.available ? t.text : t.text3);
        Text(p, QRectF(r.right() - 66, r.top() + 4, 42, 18), paths_[i].tag, Ui(12),
             info.available ? t.roseSoft : t.text3, Qt::AlignRight | Qt::AlignVCenter);
        const QString detail = !info.available ? QStringLiteral("不可用 · ") + info.reason
                               : info.measured ? QStringLiteral("%1 fps · %2 · 1% low %3")
                                                     .arg(info.fps)
                                                     .arg(milliseconds(info.ms))
                                                     .arg(number(info.low))
                                               : QStringLiteral("未测 · 切到该路径后采样");
        Text(p, QRectF(r.left() + 26, r.top() + 21, r.width() - 36, 14), paths_[i].desc, Ui(12),
             t.text3);
        Text(p, QRectF(r.left() + 26, r.top() + 35, r.width() - 36, 16), detail, Ui(12),
             info.available ? (info.measured ? tokens::Success() : t.text3) : tokens::Danger());
    }

    Text(p, QRectF(midCol.left(), midCol.top() - 20, 200, 16), QStringLiteral("光追与画质"), Ui(12),
         t.text3);
    const int rowStep = 34;
    auto row = [&](int i, const QString& k, const QString& v, const QColor& vc) {
        const QRectF r(midCol.left(), midCol.top() + i * rowStep, midCol.width(), 30);
        Text(p, r, k, Ui(12), t.text2);
        Text(p, r, v, Mono(12), vc, Qt::AlignRight | Qt::AlignVCenter);
    };
    row(0, QStringLiteral("光追硬件"), live_.rt.isEmpty() ? QStringLiteral("N/A") : live_.rt,
        t.text);
    row(1, QStringLiteral("图形后端"),
        live_.backend.isEmpty() ? QStringLiteral("N/A") : live_.backend, t.text);
    row(2, QStringLiteral("当前渲染路径（生效）"),
        prepared_ ? paths_[actualIndex_].name : QStringLiteral("首帧前 · 按选择"),
        PathFallback() ? tokens::Warning() : t.text);
    row(3, QStringLiteral("输出分辨率"), textOrNa(live_.resolution), t.text);
    row(4, QStringLiteral("抗锯齿"), QStringLiteral("4×"), t.text);
    row(5, QStringLiteral("降噪"), QStringLiteral("开"), t.text);
    row(6, QStringLiteral("Ray 配置文件"), QStringLiteral("ray.txt · 自动搜索"), t.text);
    row(7, QStringLiteral("每帧采样"), QStringLiteral("2 spp"), t.text);
    const QRectF warn(midCol.left(), midCol.top() + 292, midCol.width(), 84);
    const bool showFallback = PathFallback();
    Glass(p, warn, 8,
          showFallback ? QColor(tokens::Warning().red(), tokens::Warning().green(),
                                tokens::Warning().blue(), 26)
                       : QColor(tokens::Warning().red(), tokens::Warning().green(),
                                tokens::Warning().blue(), 18),
          showFallback ? QColor(tokens::Warning().red(), tokens::Warning().green(),
                                tokens::Warning().blue(), 130)
                       : QColor(tokens::Warning().red(), tokens::Warning().green(),
                                tokens::Warning().blue(), 90));
    const QString warnText =
        showFallback
            ? QStringLiteral("已选择「%1」，但本帧实际回退为「%2」：%3。")
                  .arg(paths_[index_].name, paths_[actualIndex_].name,
                       fallbackReason_.isEmpty() ? QStringLiteral("场景特性当前路径不支持")
                                                 : fallbackReason_)
            : QStringLiteral(
                  "不可用的路径会被置灰并说明原因（例如当前后端不支持 RayQuery）。切到 GPU 光追后"
                  "指标需要几帧才会出现。");
    Text(p, warn.adjusted(10, 8, -10, -8), warnText, Ui(12),
         showFallback ? tokens::Warning() : tokens::TextSecondary(),
         Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap);

    Text(p, QRectF(rightCol.left(), rightCol.top() - 20, 200, 16), QStringLiteral("输出"), Ui(12),
         t.text3);
    // Editable export settings: three QLineEdits (laid out in resizeEvent) hold
    // range / size / rate; ApplyExportEdits() validates them before export.
    Text(p, QRectF(rightCol.left(), rightCol.top(), 66, 24), QStringLiteral("范围"), Ui(12),
         t.text2, Qt::AlignLeft | Qt::AlignVCenter);
    Text(p, QRectF(rightCol.left(), rightCol.top() + 30, 66, 24), QStringLiteral("分辨率"), Ui(12),
         t.text2, Qt::AlignLeft | Qt::AlignVCenter);
    Text(p, QRectF(rightCol.left(), rightCol.top() + 60, 66, 24), QStringLiteral("帧率"), Ui(12),
         t.text2, Qt::AlignLeft | Qt::AlignVCenter);
    Text(p, QRectF(rightCol.left(), rightCol.top() + 96, 70, 20), QStringLiteral("格式"), Ui(12),
         t.text2);
    Text(p, QRectF(rightCol.left() + 70, rightCol.top() + 96, rightCol.width() - 70, 20),
         export_.format == 0 ? QStringLiteral("PNG 序列") : QStringLiteral("MP4 · H.264 + AAC"),
         Mono(12), t.text, Qt::AlignRight | Qt::AlignVCenter);
    Text(p, QRectF(rightCol.left(), rightCol.top() + 128, 120, 18), QStringLiteral("输出格式"),
         Ui(12), t.text2);
    for (int format = 0; format < 2; ++format) {
        const QRectF chip = format == 0 ? formatPng_ : formatMp4_;
        const bool on = export_.format == format;
        Glass(p, chip, 13, on ? QColor(255, 95, 139, 34) : Rgb(255, 255, 255, 10),
              on ? QColor(255, 95, 139, 170) : t.line);
        Text(p, chip, format == 0 ? QStringLiteral("PNG") : QStringLiteral("MP4"), Ui(12),
             on ? t.text : t.text2, Qt::AlignCenter);
    }
    Text(p, QRectF(rightCol.left(), rightCol.top() + 186, 60, 22), QStringLiteral("目标"), Ui(12),
         t.text2, Qt::AlignLeft | Qt::AlignVCenter);
    const QString destination =
        export_.destination.isEmpty() ? QStringLiteral("未选择") : export_.destination;
    Text(p, QRectF(rightCol.left() + 34, rightCol.top() + 186, rightCol.width() - 120, 22),
         QFontMetrics(Ui(12)).elidedText(destination, Qt::ElideMiddle, int(rightCol.width() - 124)),
         Ui(12), t.text2, Qt::AlignLeft | Qt::AlignVCenter);
    const QRectF progressBar(rightCol.left(), rightCol.top() + 226, rightCol.width(), 8);
    p.fillRect(progressBar, Rgb(255, 255, 255, 18));
    if (export_.total > 0) {
        const qreal ratio = std::min<qreal>(1, qreal(export_.done) / qreal(export_.total));
        p.fillRect(QRectF(progressBar.left(), progressBar.top(), progressBar.width() * ratio,
                          progressBar.height()),
                   export_.succeeded ? tokens::Success() : t.rose);
    }
    Text(p, QRectF(rightCol.left(), rightCol.top() + 240, rightCol.width(), 16),
         export_.running ? QStringLiteral("%1 / %2 帧").arg(export_.done).arg(export_.total)
                         : QStringLiteral("未在导出"),
         Mono(12), t.text3);
    Text(p, QRectF(rightCol.left(), rightCol.top() + 264, rightCol.width(), 140),
         export_.status.isEmpty() ? QStringLiteral("导出在后台线程；失败保留已完成帧。")
                                  : export_.status,
         Ui(12),
         export_.statusError ? tokens::Danger() : (export_.succeeded ? tokens::Success() : t.text2),
         Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap);
    p.restore();
}

// ---------------------------------------------------------------- LibrarySheet
LibrarySheet::LibrarySheet(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_NoSystemBackground, true);
    sites_ = {
        {QStringLiteral("模之屋 aplaybox"),
         QStringLiteral("https://www.aplaybox.com/"),
         QStringLiteral("公开配布 / 联系作者 / 仅展示"),
         {}},
        {QStringLiteral("BowlRoll"),
         QStringLiteral("https://bowlroll.net/"),
         QStringLiteral("文件仓库 · 需作者密码"),
         {}},
        {QStringLiteral("BOOTH"),
         QStringLiteral("https://booth.pm/"),
         QStringLiteral("创作者市集 · 免费/付费"),
         {}},
        {QStringLiteral("ニコニ立体"),
         QStringLiteral("https://3d.nicovideo.jp/"),
         QStringLiteral("官方 3D 库 · 在线预览"),
         {}},
        {QStringLiteral("pixiv"),
         QStringLiteral("https://www.pixiv.net/"),
         QStringLiteral("发现与配布入口"),
         {}},
        {QStringLiteral("Sketchfab (CC0)"),
         QStringLiteral("https://sketchfab.com/"),
         QStringLiteral("需逐个确认许可"),
         {}},
        {QStringLiteral("Poly Haven (CC0)"),
         QStringLiteral("https://polyhaven.com/"),
         QStringLiteral("环境 / HDRI / 道具"),
         {}},
    };
    import_ = new QPushButton(QStringLiteral("＋ 本地导入（模型 / 工程）"), this);
    import_->setStyleSheet(StyleGlassButton(tokens::Text(), 17, 12));
    close_ = new QPushButton(QStringLiteral("✕"), this);
    close_->setStyleSheet(StyleGlassButton(tokens::TextSecondary(), 17, 13));
    connect(close_, &QPushButton::clicked, this, [this] { Close(); });
    connect(import_, &QPushButton::clicked, this, [this] {
        if (onImport)
            onImport();
    });
    hide();
}

void LibrarySheet::Open() {
    open_ = true;
    show();
    raise();
    update();
}
void LibrarySheet::Close() {
    const bool wasOpen = open_;
    open_ = false;
    hide();
    if (wasOpen && onClose)
        onClose();
}

void LibrarySheet::SetStatus(const QString& status, bool error) {
    status_ = status;
    statusError_ = error;
    update();
}

void LibrarySheet::resizeEvent(QResizeEvent*) {
    const SheetFit fit = FitSheet(width(), height());
    const QRectF card(0, 0, kSheetDesignW, kSheetDesignH);
    close_->setGeometry(MapRectInt(fit, QRectF(card.right() - 52, card.top() + 14, 34, 34)));
    import_->setGeometry(MapRectInt(fit, QRectF(card.right() - 262, card.top() + 14, 204, 34)));
    for (int i = 0; i < sites_.size(); ++i)
        sites_[i].rect = MapRect(fit, QRectF(card.left() + 16, card.top() + 74 + i * 34, 190, 30));
}

void LibrarySheet::mousePressEvent(QMouseEvent* e) {
    if (!open_)
        return;
    for (const auto& s : sites_) {
        if (s.rect.contains(e->position())) {
            QDesktopServices::openUrl(QUrl(s.url));
            return;
        }
    }
    const SheetFit fit = FitSheet(width(), height());
    if (!fit.card.contains(e->position()))
        Close();
}

void LibrarySheet::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const Theme& t = Dark();
    Scrim(p, QRectF(rect()), 140);
    const SheetFit fit = FitSheet(width(), height());
    p.save();
    p.translate(fit.origin);
    p.scale(fit.scale, fit.scale);
    const QRectF card(0, 0, kSheetDesignW, kSheetDesignH);
    Glass(p, card, tokens::kRadiusPanel, tokens::Hud(250));
    Text(p, QRectF(card.left() + 20, card.top() + 16, 220, 24), QStringLiteral("模型库"),
         Display(16, true), t.text);
    Text(p, QRectF(card.left() + 120, card.top() + 22, 420, 18),
         QStringLiteral("本地导入（PMD / PMX 模型与 PMM 工程）· 来源站点外链 · 来源卡"), Ui(12),
         t.text3);

    const QRectF left(card.left() + 16, card.top() + 62, 206, 620);
    const QRectF mid(card.left() + 240, card.top() + 62, 600, 620);
    const QRectF right(card.left() + 856, card.top() + 62, 308, 620);
    p.fillRect(QRectF(card.left() + 224, card.top() + 62, 1, 620), t.line);
    p.fillRect(QRectF(card.left() + 848, card.top() + 62, 1, 620), t.line);

    Text(p, QRectF(left.left(), left.top(), 200, 16), QStringLiteral("来源站点 · 在新标签页打开"),
         Ui(12), t.text3);
    for (const auto& s : sites_) {
        const QRectF r =
            MapRect(SheetFit{1.0, QPointF(0, 0), card},
                    QRectF(card.left() + 16, card.top() + 74 + (&s - sites_.data()) * 34, 190, 30));
        p.fillRect(r, tokens::Soft());
        Text(p, r.adjusted(8, 0, -22, 0), s.name, Ui(12), t.text2);
        Text(p, r.adjusted(0, 0, -8, 0), QStringLiteral("↗"), Ui(12), t.text3,
             Qt::AlignRight | Qt::AlignVCenter);
    }
    Text(p, QRectF(left.left(), left.bottom() - 66, 196, 58),
         QStringLiteral(
             "外链只打开作者页面。需要登录、关注或密码的，请自己完成；应用不代填、不绕过、"
             "不代理下载。"),
         Ui(12), t.text3, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap);

    Text(p, QRectF(mid.left(), mid.top(), 400, 18), QStringLiteral("已登记来源 · 3"), Ui(12),
         t.text3);
    const QString names[6] = {QStringLiteral("初音ミク · 夜曲"), QStringLiteral("原创角色 · 星野"),
                              QStringLiteral("舞台 · 教堂"),     QStringLiteral("街头场景"),
                              QStringLiteral("HDRI · 夜街"),     QStringLiteral("道具 · 麦克风")};
    const QString meta[6] = {
        QStringLiteral("作者 A · 模之屋"),    QStringLiteral("本机 · 本地"),
        QStringLiteral("茶まっちゃ · BOOTH"), QStringLiteral("作者 C · ニコニ立体"),
        QStringLiteral("Poly Haven · CC0"),   QStringLiteral("作者 D · BowlRoll")};
    const QString badge[6] = {QStringLiteral("禁止商用"), QStringLiteral("可商用"),
                              QStringLiteral("需购买"),   QStringLiteral("个人利用"),
                              QStringLiteral("CC0"),      QStringLiteral("需密码")};
    for (int i = 0; i < 6; ++i) {
        const int col = i % 3, row = i / 3;
        const QRectF c(mid.left() + col * 196, mid.top() + 24 + row * 196, 186, 182);
        Glass(p, c, 12, Rgb(255, 255, 255, 8), i == 0 ? QColor(255, 95, 139, 170) : t.line);
        const QRectF thumb(c.left(), c.top(), c.width(), 92);
        QLinearGradient g(thumb.topLeft(), thumb.bottomRight());
        g.setColorAt(0, tokens::Velvet());
        g.setColorAt(1, tokens::Ink2());
        QPainterPath tp;
        tp.addRoundedRect(thumb, 12, 12);
        p.fillPath(tp, g);
        const QRectF chip(thumb.right() - 74, thumb.top() + 8, 66, 20);
        Glass(p, chip, 9,
              i == 0 ? QColor(tokens::Champagne().red(), tokens::Champagne().green(),
                              tokens::Champagne().blue(), 40)
                     : Rgb(255, 255, 255, 20));
        Text(p, chip, badge[i], Ui(12), i == 0 ? tokens::Champagne() : t.text2, Qt::AlignCenter);
        Text(p, QRectF(c.left() + 10, c.top() + 100, c.width() - 20, 20), names[i], Ui(12, true),
             t.text);
        Text(p, QRectF(c.left() + 10, c.top() + 122, c.width() - 20, 16), meta[i], Ui(12), t.text3);
        Text(p, QRectF(c.left() + 10, c.top() + 148, c.width() - 20, 28),
             i == 0 ? QStringLiteral("禁止再配布 · 需署名") : QStringLiteral("导入时登记来源"),
             Ui(12), t.text3);
    }

    Text(p, QRectF(right.left(), right.top(), 200, 16), QStringLiteral("来源卡 · 选中条目"), Ui(12),
         t.text3);
    Text(p, QRectF(right.left(), right.top() + 22, right.width(), 22),
         QStringLiteral("初音ミク · 夜曲"), Display(13, true), t.text);
    Text(p, QRectF(right.left(), right.top() + 46, right.width(), 16),
         QStringLiteral("导入于 2026-12-20 · 用户已确认来源"), Ui(12), t.text3);
    const QString keys[7] = {QStringLiteral("作者"),     QStringLiteral("来源"),
                             QStringLiteral("商用"),     QStringLiteral("修改"),
                             QStringLiteral("再配布"),   QStringLiteral("署名"),
                             QStringLiteral("法人/企业")};
    const QString vals[7] = {QStringLiteral("作者 A"), QStringLiteral("aplaybox.com/…"),
                             QStringLiteral("禁止"),   QStringLiteral("可"),
                             QStringLiteral("禁止"),   QStringLiteral("必须"),
                             QStringLiteral("禁止")};
    for (int i = 0; i < 7; ++i) {
        const QRectF r(right.left(), right.top() + 74 + i * 28, right.width(), 26);
        Text(p, r, keys[i], Ui(12), t.text2);
        Text(p, r, vals[i], Ui(12), t.text, Qt::AlignRight | Qt::AlignVCenter);
    }
    const QRectF warn(right.left(), right.top() + 282, right.width(), 64);
    Glass(p, warn, 8,
          QColor(tokens::Warning().red(), tokens::Warning().green(), tokens::Warning().blue(), 18),
          QColor(tokens::Warning().red(), tokens::Warning().green(), tokens::Warning().blue(), 90));
    Text(p, warn.adjusted(10, 8, -10, -8),
         QStringLiteral("商用导出与直播会被阻止；该模型条款还禁止用于企业开发的软件，请自行核对作者"
                        "原文。"),
         Ui(12), tokens::Warning(), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap);
    Text(p, QRectF(right.left(), right.bottom() - 48, right.width(), 38),
         QStringLiteral("应用只记录来源与许可，不上传、不再分发模型数据。"), Ui(12), t.text3,
         Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap);

    if (!status_.isEmpty()) {
        const QRectF bar(card.left() + 20, card.bottom() - 92, card.width() - 40, 40);
        Glass(p, bar, 8,
              statusError_ ? QColor(tokens::Danger().red(), tokens::Danger().green(),
                                    tokens::Danger().blue(), 26)
                           : QColor(tokens::Success().red(), tokens::Success().green(),
                                    tokens::Success().blue(), 22),
              statusError_ ? QColor(tokens::Danger().red(), tokens::Danger().green(),
                                    tokens::Danger().blue(), 120)
                           : QColor(tokens::Success().red(), tokens::Success().green(),
                                    tokens::Success().blue(), 110));
        Text(p, bar.adjusted(12, 0, -12, 0), status_, Ui(12),
             statusError_ ? tokens::Danger() : tokens::Success(), Qt::AlignLeft | Qt::AlignVCenter);
    }

    p.fillRect(QRectF(card.left(), card.bottom() - 44, card.width(), 1), t.line);
    Text(p, QRectF(card.left() + 20, card.bottom() - 44, 700, 44),
         QStringLiteral(
             "不打包第三方模型 · 不抓取/镜像 · 不代理下载 · 导入登记来源 · 商用导出前检查"),
         Ui(12), t.text3);
    p.restore();
}

// ---------------------------------------------------------------- ChromeOverlay
ChromeOverlay::ChromeOverlay(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setCursor(Qt::ArrowCursor);
}

QRectF ChromeOverlay::DockRect() const {
    return QRectF(width() * 0.5 - 260, height() - 96, 520, 62);
}

QRectF ChromeOverlay::MenuRect() const {
    return QRectF(width() - 68, 24, 40, 30);
}

QVector<QRectF> ChromeOverlay::DockHits() const {
    const QRectF dock = DockRect();
    QVector<QRectF> hits;
    for (int i = 0; i < 5; ++i)
        hits.push_back(QRectF(dock.left() + 20 + i * 100, dock.top() + 4, 80, 54));
    return hits;
}

int ChromeOverlay::DockAt(const QPointF& point) const {
    const auto hits = DockHits();
    for (int i = 0; i < hits.size(); ++i)
        if (hits[i].contains(point))
            return i;
    return -1;
}

bool ChromeOverlay::AcceptsPointer(const QPointF& point) const {
    if (DockAt(point) >= 0)
        return true;
    if (MenuRect().contains(point))
        return true;
    const QRectF live(28, 24, 78, 30);
    const QRectF project(114, 24, 150, 30);
    const QRectF camera(272, 24, 120, 30);
    return live.contains(point) || project.contains(point) || camera.contains(point) ||
           DockRect().contains(point);
}

void ChromeOverlay::SetDockActive(int index) {
    active_ = index;
    update();
}

void ChromeOverlay::resizeEvent(QResizeEvent*) {
    update();
}

void ChromeOverlay::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton)
        return;
    const int dock = DockAt(e->position());
    if (dock >= 0) {
        SetDockActive(dock);
        if (onDock)
            onDock(dock);
        return;
    }
    if (MenuRect().contains(e->position()) && onMenu)
        onMenu();
}

void ChromeOverlay::mouseMoveEvent(QMouseEvent* e) {
    const int dock = DockAt(e->position());
    const bool overButton = AcceptsPointer(e->position());
    if (overButton)
        setCursor(Qt::PointingHandCursor);
    else
        setCursor(Qt::ArrowCursor);
    if (dock != hover_) {
        hover_ = dock;
        update();
    }
}

void ChromeOverlay::leaveEvent(QEvent*) {
    if (hover_ >= 0) {
        hover_ = -1;
        update();
    }
}

void ChromeOverlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const Theme& t = Dark();

    Glass(p, QRectF(28, 24, 78, 30), 15, tokens::Hud(216));
    p.setBrush(tokens::Rose());
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(46, 39), 4, 4);
    Text(p, QRectF(56, 24, 44, 30), QStringLiteral("LIVE"), Ui(12), tokens::RoseSoft());
    Glass(p, QRectF(114, 24, 150, 30), 15, Rgb(10, 10, 14, 128));
    Text(p, QRectF(126, 24, 130, 30), QStringLiteral("miku_stage.pmm"), Ui(12), t.text2);
    Glass(p, QRectF(272, 24, 120, 30), 15, Rgb(10, 10, 14, 128));
    Text(p, QRectF(284, 24, 100, 30), QStringLiteral("镜头 · 自由"), Ui(12), t.text2);

    const QRectF menu = MenuRect();
    Glass(p, menu, 15, tokens::Hud(220));
    p.setBrush(t.text2);
    p.setPen(Qt::NoPen);
    for (int i = -1; i <= 1; ++i)
        p.drawEllipse(QPointF(menu.center().x() + i * 6, menu.center().y()), 1.8, 1.8);

    const QRectF dock = DockRect();
    Glass(p, dock, 31, tokens::Hud(232), t.lineStrong);
    const Icon dockIcons[5] = {Icon::Pose, Icon::Face, Icon::Record, Icon::Camera, Icon::Light};
    const QString dockNames[5] = {QStringLiteral("姿势"), QStringLiteral("表情"),
                                  QStringLiteral("播放"), QStringLiteral("镜头"),
                                  QStringLiteral("灯光")};
    for (int i = 0; i < 5; ++i) {
        const QPointF c(dock.left() + 60 + i * 100, dock.center().y());
        const bool on = i == active_;
        if (i == 2) {
            QRadialGradient g(c, 34);
            g.setColorAt(0, tokens::RoseSoft());
            g.setColorAt(1, tokens::Rose());
            p.setBrush(g);
            p.setPen(QPen(Qt::white, HairlineWidth(p)));
            p.drawEllipse(c, 33, 33);
        } else if (on || i == hover_) {
            p.setBrush(on ? QColor(255, 95, 139, 40) : Rgb(255, 255, 255, 18));
            p.setPen(QPen(on ? tokens::RoseSoft() : t.lineStrong, HairlineWidth(p)));
            p.drawEllipse(c, 27, 27);
        }
        PaintIcon(p, dockIcons[i], QRectF(c.x() - 12, c.y() - 20, 24, 24),
                  i == 2 ? tokens::TextOnRose() : (on ? t.roseSoft : t.text2), 1.8);
        Text(p, QRectF(c.x() - 40, c.y() + 4, 80, 16), dockNames[i], Ui(12),
             i == 2 ? tokens::TextOnRose() : (on ? t.text : t.text3), Qt::AlignCenter);
    }
}

// ---------------------------------------------------------------- VelvetShell
VelvetShell::VelvetShell(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    chrome_ = new ChromeOverlay(this);
    start_ = new StartScreen(this);
    coach_ = new CoachOverlay(this);
    hud_ = new PerfHud(this);
    render_ = new RenderSheet(this);
    library_ = new LibrarySheet(this);

    chrome_->hide();
    coach_->hide();
    render_->hide();
    library_->hide();

    start_->onStart = [this] { ShowStage(); };
    start_->onTutorial = [this] { StartCoach(0); };
    start_->onContinue = [this] {
        if (onResume)
            onResume();
    };
    start_->onClassic = [this] {
        if (onClassic)
            onClassic();
    };
    start_->onOpenProject = [this] {
        if (onOpenProject)
            onOpenProject();
    };
    start_->onNewProject = [this] {
        if (onNewProject)
            onNewProject();
    };
    coach_->onNext = [this] { NextCoach(); };
    coach_->onSkip = [this] { FinishCoach(); };
    chrome_->onDock = [this](int index) {
        if (onDock)
            onDock(index);
    };
    chrome_->onMenu = [this] {
        if (onMenu)
            onMenu();
    };
    render_->onPathSelect = [this](int index) {
        if (onRenderPath)
            onRenderPath(index);
    };
    render_->onExportStart = [this] {
        if (onExport)
            onExport();
    };
    render_->onExportCancel = [this] {
        if (onExportCancel)
            onExportCancel();
    };
    render_->onChooseDestination = [this] {
        if (onChooseDestination)
            onChooseDestination();
    };
    render_->onFormatChanged = [this](int format) {
        if (onExportFormat)
            onExportFormat(format);
    };
    render_->onClose = [this] { UpdateOverlayVisibility(); };
    library_->onImport = [this] {
        if (onImport)
            onImport();
    };
    library_->onClose = [this] { UpdateOverlayVisibility(); };

    hud_->SetStats(PerfHud::Stats{});
    ApplyCoachHole();
}

VelvetShell::~VelvetShell() {
    if (overlaysTopLevel_) {
        // Promoted overlays are top-level windows with no Qt parent.
        delete chrome_;
        delete coach_;
        delete hud_;
        chrome_ = nullptr;
        coach_ = nullptr;
        hud_ = nullptr;
    }
}

void VelvetShell::PromoteOverlays() {
    if (overlaysTopLevel_)
        return;
    overlaysTopLevel_ = true;
    for (QWidget* overlay : {static_cast<QWidget*>(chrome_), static_cast<QWidget*>(coach_),
                             static_cast<QWidget*>(hud_)}) {
        overlay->hide();
        overlay->setParent(nullptr, Qt::Tool | Qt::FramelessWindowHint |
                                        Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus);
        overlay->setAttribute(Qt::WA_TranslucentBackground, true);
        overlay->setAttribute(Qt::WA_NoSystemBackground, true);
        overlay->setAttribute(Qt::WA_ShowWithoutActivating, true);
        overlay->setAttribute(Qt::WA_NativeWindow, true);
        overlay->winId();
    }
    AttachOverlayOwnership();
    MakeClickThrough(hud_);
    if (window())
        window()->installEventFilter(this);
}

// Owned top-level tool windows stay above their owner in the Z order. The
// main window may not have a native handle yet when Velvet is enabled before
// show(); re-attach whenever the owner exists so the chrome never slips
// behind the viewport (where WindowFromPoint would route clicks to the scene).
void VelvetShell::AttachOverlayOwnership() {
    if (!overlaysTopLevel_)
        return;
    QWidget* ownerWidget = window();
    QWindow* owner = ownerWidget ? ownerWidget->windowHandle() : nullptr;
    if (!owner)
        return;
    for (QWidget* overlay : {static_cast<QWidget*>(chrome_), static_cast<QWidget*>(coach_),
                             static_cast<QWidget*>(hud_)}) {
        QWindow* handle = overlay ? overlay->windowHandle() : nullptr;
        if (handle && handle->transientParent() != owner)
            handle->setTransientParent(owner);
#ifdef Q_OS_WIN
        // QWindow::setTransientParent only hints window managers and does not
        // update GWLP_HWNDPARENT after native creation on Windows. Set the
        // owner explicitly so the chrome always stays above the main window.
        const HWND ownerHwnd = reinterpret_cast<HWND>(owner->winId());
        const HWND overlayHwnd = overlay ? reinterpret_cast<HWND>(overlay->winId()) : nullptr;
        if (ownerHwnd && overlayHwnd && GetWindow(overlayHwnd, GW_OWNER) != ownerHwnd) {
            SetWindowLongPtrW(overlayHwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(ownerHwnd));
            SetWindowPos(overlayHwnd, HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
#endif
    }
}

void VelvetShell::SyncOverlayGeometry() {
    if (!overlaysTopLevel_)
        return;
    const QPoint origin = mapToGlobal(QPoint(0, 0));
    if (chrome_)
        chrome_->setGeometry(QRect(origin, size()));
    if (coach_)
        coach_->setGeometry(QRect(origin, size()));
    if (hud_)
        hud_->move(origin + QPoint(width() - 24 - hud_->width(), height() - 152 - hud_->height()));
}

void VelvetShell::UpdateOverlayVisibility() {
    if (!overlaysTopLevel_)
        return;
    AttachOverlayOwnership();
    SyncOverlayGeometry();
    const bool sheetOpen = (render_ && render_->IsOpen()) || (library_ && library_->IsOpen());
    const bool entry = start_ && start_->isVisible();
    const bool stage = stageShown_ && !entry && !sheetOpen;
    if (chrome_) {
        chrome_->setVisible(stage && !coachWanted_);
        if (chrome_->isVisible())
            chrome_->raise();
    }
    if (hud_) {
        hud_->setVisible(stage && !coachWanted_ && hudWanted_);
        if (hud_->isVisible())
            hud_->raise();
    }
    if (coach_) {
        coach_->setVisible(coachWanted_);
        if (coach_->isVisible())
            coach_->raise();
    }
}

void VelvetShell::LayoutChildren() {
    start_->setGeometry(rect());
    render_->setGeometry(rect());
    library_->setGeometry(rect());
    if (!overlaysTopLevel_) {
        coach_->setGeometry(rect());
        hud_->move(width() - 24 - hud_->width(), height() - 152 - hud_->height());
        chrome_->setGeometry(rect());
    } else {
        SyncOverlayGeometry();
    }
    if (host_)
        host_->setGeometry(rect());

    const QRectF norm =
        modelNormalized_.isValid() ? modelNormalized_ : QRectF(0.34, 0.16, 0.32, 0.64);
    modelRect_ = QRectF(norm.x() * width(), norm.y() * height(), norm.width() * width(),
                        norm.height() * height());
    if (coach_->isVisible() && !overlaysTopLevel_)
        ApplyCoachHole();
    if (coachWanted_)
        ApplyCoachHole();
    UpdateOverlayVisibility();
}

void VelvetShell::resizeEvent(QResizeEvent*) {
    LayoutChildren();
    if (overlaysTopLevel_)
        UpdateOverlayVisibility();
}

bool VelvetShell::eventFilter(QObject* watched, QEvent* event) {
    if (overlaysTopLevel_ && (watched == window() || watched == this)) {
        switch (event->type()) {
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::Show:
        case QEvent::WindowStateChange:
        case QEvent::ActivationChange:
            if (event->type() == QEvent::Resize && watched == this)
                LayoutChildren();
            else
                UpdateOverlayVisibility();
            break;
        case QEvent::Hide:
        case QEvent::Close:
            // Top-level overlays would otherwise keep QApplication alive after
            // the main window closes (lastWindowClosed never fires).
            if (watched == window()) {
                for (QWidget* overlay :
                     {static_cast<QWidget*>(chrome_), static_cast<QWidget*>(coach_),
                      static_cast<QWidget*>(hud_)}) {
                    if (overlay)
                        overlay->hide();
                }
            }
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void VelvetShell::ApplyCoachHole() {
    QRectF hole;
    const QRectF bottomLeft(44, height() - 44 - 206, 404, 206);
    if (coach_->Step() == 0) {
        coach_->SetCardRect(bottomLeft);
        const qreal top = std::max<qreal>(78, height() * 0.13);
        const qreal bottom = std::min<qreal>(height() * 0.70, height() - 268);
        hole = QRectF(width() * 0.05, top, width() * 0.90, std::max<qreal>(90, bottom - top));
    } else {
        const qreal pad = coach_->Step() == 1 ? 26 : 64;
        hole = modelRect_.adjusted(-pad, -pad, pad, pad);
        // Park the card in the corner that overlaps the model least, then cut
        // the spotlight on that side so the card and its buttons stay clickable.
        const QRectF corners[4] = {QRectF(44, 70, 404, 206),
                                   QRectF(width() - 44 - 404, 70, 404, 206),
                                   QRectF(44, height() - 44 - 206, 404, 206),
                                   QRectF(width() - 44 - 404, height() - 44 - 206, 404, 206)};
        int best = 0;
        qreal bestArea = std::numeric_limits<qreal>::max();
        for (int i = 0; i < 4; ++i) {
            const QRectF overlap = corners[i].intersected(modelRect_);
            const qreal area = overlap.isValid() ? overlap.width() * overlap.height() : 0;
            if (area < bestArea) {
                bestArea = area;
                best = i;
            }
        }
        const QRectF card = corners[best];
        coach_->SetCardRect(card);
        if (best == 0 || best == 1)
            hole.setTop(std::max(hole.top(), card.bottom() + 12));
        else
            hole.setBottom(std::min(hole.bottom(), card.top() - 12));
        if (best == 0 || best == 2)
            hole.setLeft(std::max(hole.left(), card.right() + 12));
        else
            hole.setRight(std::min(hole.right(), card.left() - 12));
        hole = hole.intersected(QRectF(0, 70, width(), height() - 70));
        if (hole.width() < 60 || hole.height() < 60)
            hole = modelRect_.adjusted(-pad, -pad, pad, pad);
    }
    coach_->SetStep(coach_->Step(), hole);
}

void VelvetShell::UpdateCoachGoal() {
    coach_->SetGoalMet(goals_[coach_->Step()]);
}

void VelvetShell::ShowEntry() {
    start_->show();
    start_->raise();
    start_->setFocus();
    coachWanted_ = false;
    coach_->hide();
    stageShown_ = false;
    render_->Close();
    library_->Close();
    if (overlaysTopLevel_) {
        UpdateOverlayVisibility();
    } else {
        chrome_->hide();
        hud_->hide();
    }
}

void VelvetShell::ShowStage() {
    start_->hide();
    coachWanted_ = false;
    coach_->hide();
    stageShown_ = true;
    render_->Close();
    library_->Close();
    if (!overlaysTopLevel_) {
        hud_->show();
        hud_->raise();
        chrome_->show();
        chrome_->raise();
    } else {
        hudWanted_ = true;
        UpdateOverlayVisibility();
    }
}

void VelvetShell::StartCoach(int step) {
    if (step == 0)
        goals_[0] = goals_[1] = goals_[2] = false;
    if (onCoachStep)
        onCoachStep(std::clamp(step, 0, 2));
    start_->hide();
    stageShown_ = true;
    render_->Close();
    library_->Close();
    coachWanted_ = true;
    if (!overlaysTopLevel_) {
        chrome_->show();
        chrome_->raise();
        coach_->show();
        coach_->raise();
        coach_->SetStep(std::clamp(step, 0, 2), QRectF());
        ApplyCoachHole();
        UpdateCoachGoal();
        hud_->raise();
    } else {
        coach_->SetStep(std::clamp(step, 0, 2), QRectF());
        coach_->show();
        ApplyCoachHole();
        UpdateCoachGoal();
        UpdateOverlayVisibility();
    }
}

void VelvetShell::NextCoach() {
    if (!coachWanted_ || !coach_->isVisible())
        return;
    if (!goals_[coach_->Step()])
        return;
    if (coach_->Step() < 2)
        StartCoach(coach_->Step() + 1);
    else
        FinishCoach();
}

void VelvetShell::FinishCoach() {
    coachWanted_ = false;
    coach_->hide();
    if (!overlaysTopLevel_) {
        hud_->show();
        hud_->raise();
        chrome_->show();
        chrome_->raise();
    } else {
        UpdateOverlayVisibility();
    }
    if (onCoachFinished)
        onCoachFinished();
}

void VelvetShell::OpenRender() {
    if (onRenderOpen)
        onRenderOpen();
    start_->hide();
    coachWanted_ = false;
    coach_->hide();
    library_->Close();
    render_->Open();
    render_->raise();
    UpdateOverlayVisibility();
}

void VelvetShell::OpenLibrary() {
    start_->hide();
    coachWanted_ = false;
    coach_->hide();
    render_->Close();
    library_->Open();
    library_->raise();
    UpdateOverlayVisibility();
}

void VelvetShell::ToggleHud() {
    hudWanted_ = !hudWanted_;
    if (overlaysTopLevel_)
        UpdateOverlayVisibility();
    else
        hud_->setVisible(hudWanted_);
}

void VelvetShell::EscapeLayer() {
    if (library_->IsOpen()) {
        library_->Close();
        return;
    }
    if (render_->IsOpen()) {
        render_->Close();
        return;
    }
    if (coachWanted_) {
        FinishCoach();
        return;
    }
    if (!start_->isVisible())
        ShowEntry();
}

void VelvetShell::NotifyCameraTurned() {
    if (!coachWanted_ || coach_->Step() != 0)
        return;
    goals_[0] = true;
    UpdateCoachGoal();
}

void VelvetShell::NotifyModelSelected(bool selected) {
    if (!selected || !coachWanted_ || coach_->Step() != 1)
        return;
    goals_[1] = true;
    UpdateCoachGoal();
}

void VelvetShell::NotifyBoneDragged() {
    if (!coachWanted_ || coach_->Step() != 2)
        return;
    goals_[2] = true;
    UpdateCoachGoal();
}

bool VelvetShell::GoalMet(int step) const {
    return goals_[std::clamp(step, 0, 2)];
}

void VelvetShell::SetModelRect(const QRectF& normalized) {
    modelNormalized_ = normalized;
    LayoutChildren();
}

void VelvetShell::SetDockActive(int index) {
    chrome_->SetDockActive(index);
}

void VelvetShell::SetProjectLabel(const QString&) {
}

void VelvetShell::SetResumeAvailable(bool available, const QString& label) {
    start_->SetResumeAvailable(available, label);
}

void VelvetShell::SetHeroImage(const QString& path) {
    start_->SetHeroImage(path);
}

void VelvetShell::SetImportStatus(const QString& status, bool error) {
    library_->SetStatus(status, error);
}

void VelvetShell::SetSceneHost(QWidget* host) {
    host_ = host;
    if (!host_)
        return;
    host->setParent(this);
    host->setGeometry(rect());
    host->show();
    host->lower();
    // Full-window native children (entry, sheets) stack above the viewport.
    // Partial overlays become translucent top-level tool windows instead of
    // 1-bit masked child windows, so every rounded edge keeps its alpha.
    PromoteOverlays();
    for (QWidget* overlay : {static_cast<QWidget*>(start_), static_cast<QWidget*>(render_),
                             static_cast<QWidget*>(library_)}) {
        overlay->setAttribute(Qt::WA_NativeWindow, true);
        overlay->raise();
    }
    chrome_->show();
    chrome_->raise();
    hud_->raise();
    coach_->raise();
    render_->raise();
    library_->raise();
    if (start_->isVisible())
        start_->raise();
    LayoutChildren();
    UpdateOverlayVisibility();
}

void VelvetShell::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_F1) {
        ToggleHud();
        return;
    }
    if (e->key() == Qt::Key_Escape) {
        EscapeLayer();
        return;
    }
    QWidget::keyPressEvent(e);
}

void VelvetShell::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);

    QLinearGradient bg(0, 0, 0, height());
    bg.setColorAt(0, tokens::Ink2());
    bg.setColorAt(0.55, tokens::Ink());
    bg.setColorAt(1, tokens::Ink());
    p.fillRect(rect(), bg);
    QRadialGradient key(width() * 0.42, height() * 0.18, width() * 0.4);
    key.setColorAt(0, QColor(tokens::Champagne().red(), tokens::Champagne().green(),
                             tokens::Champagne().blue(), 36));
    key.setColorAt(1, QColor(tokens::Champagne().red(), tokens::Champagne().green(),
                             tokens::Champagne().blue(), 0));
    p.fillRect(rect(), key);
    QRadialGradient rim(width() * 0.72, height() * 0.22, width() * 0.36);
    rim.setColorAt(0, QColor(tokens::RoseSoft().red(), tokens::RoseSoft().green(),
                             tokens::RoseSoft().blue(), 30));
    rim.setColorAt(1, QColor(tokens::RoseSoft().red(), tokens::RoseSoft().green(),
                             tokens::RoseSoft().blue(), 0));
    p.fillRect(rect(), rim);

    const QRectF floor(0, height() * 0.78, width(), height() * 0.22);
    QLinearGradient fg(floor.topLeft(), floor.bottomLeft());
    fg.setColorAt(0,
                  QColor(tokens::Wine().red(), tokens::Wine().green(), tokens::Wine().blue(), 0));
    fg.setColorAt(1, tokens::Ink());
    p.fillRect(floor, fg);
    p.setPen(Qt::NoPen);
    p.setBrush(
        QColor(tokens::Success().red(), tokens::Success().green(), tokens::Success().blue(), 26));
    p.drawEllipse(QPointF(width() * 0.5, height() * 0.84), 150, 22);

    // Placeholder silhouette behind the live viewport (hidden on stage).
    const QRectF m = modelRect_;
    const qreal cx = m.center().x();
    QPainterPath body;
    body.moveTo(cx - 26, m.top() + 70);
    body.cubicTo(cx - 46, m.top() + 130, cx - 40, m.top() + 220, cx - 22, m.top() + 280);
    body.lineTo(cx - 34, m.bottom() - 40);
    body.lineTo(cx + 34, m.bottom() - 40);
    body.lineTo(cx + 22, m.top() + 280);
    body.cubicTo(cx + 40, m.top() + 220, cx + 46, m.top() + 130, cx + 26, m.top() + 70);
    body.closeSubpath();
    QLinearGradient dress(cx, m.top(), cx, m.bottom());
    dress.setColorAt(0, tokens::Velvet());
    dress.setColorAt(1, tokens::Wine());
    p.fillPath(body, dress);
    p.setBrush(tokens::Wine());
    p.drawEllipse(QPointF(cx, m.top() + 36), 34, 40);
    p.drawEllipse(QPointF(cx, m.top() + 22), 38, 30);

    p.setBrush(
        QColor(tokens::Success().red(), tokens::Success().green(), tokens::Success().blue(), 56));
    p.setPen(QPen(tokens::Success(), 1.5));
    const QPointF joints[4] = {{cx + 8, m.top() + 160},
                               {cx + 54, m.top() + 250},
                               {cx - 46, m.top() + 252},
                               {cx, m.top() + 300}};
    for (const auto& j : joints)
        p.drawEllipse(j, 8, 8);
}

} // namespace mikudancestudio::qt::velvet
