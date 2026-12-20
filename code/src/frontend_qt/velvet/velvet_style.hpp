#pragma once
// Velvet Stage theme facade + icon painter. Every colour comes from the
// After-Dark tokens in velvet_tokens.hpp (docs/design/system/tokens.json);
// UI code must not write literal colours or sub-12px font sizes.
#include "velvet_tokens.hpp"
#include <QColor>
#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <QRectF>
#include <QString>
#include <algorithm>

namespace mikudancestudio::qt::velvet {

inline QColor Rgb(int r, int g, int b, int a = 255) {
    return QColor(r, g, b, a);
}

struct Theme {
    QColor ink = tokens::Ink();
    QColor wine = tokens::Wine();
    QColor velvet = tokens::Velvet();
    QColor rose = tokens::Rose();
    QColor roseSoft = tokens::RoseSoft();
    QColor champagne = tokens::Champagne();
    QColor text = tokens::Text();
    QColor text2 = tokens::TextSecondary();
    QColor text3 = tokens::TextTertiary();
    QColor linened = tokens::Hairline();
    QColor line = tokens::Hairline();
    QColor lineStrong = tokens::Strong();
    QColor glass = tokens::Hud();
    QColor hudSolid = tokens::HudSolid();
    QColor raised = tokens::Raised();
    QColor success = tokens::Success();
    QColor warning = tokens::Warning();
    QColor danger = tokens::Danger();
    QColor info = tokens::Info();
    QColor focus = tokens::Focus();
};

inline const Theme& Dark() {
    static const Theme theme;
    return theme;
}

// Font size is a logical-pixel integer and never drops below the 12px token
// minimum (docs/design/system/TOKENS.md §2).
inline QFont Ui(int px, bool bold = false) {
    QFont f;
    f.setFamilies(tokens::SansFamilies());
    f.setPixelSize(std::max(px, tokens::kMinInfoPx));
    f.setBold(bold);
    return f;
}

inline QFont Mono(int px, bool bold = false) {
    QFont f;
    f.setFamilies(tokens::MonoFamilies());
    f.setPixelSize(std::max(px, tokens::kMinInfoPx));
    f.setBold(bold);
    return f;
}

inline QFont Display(int px, bool bold = true) {
    QFont f;
    f.setFamilies(tokens::SerifFamilies());
    f.setPixelSize(std::max(px, tokens::kMinInfoPx));
    f.setBold(bold);
    return f;
}

inline void Text(QPainter& p, const QRectF& r, const QString& s, const QFont& f, const QColor& c,
                 int flags = Qt::AlignLeft | Qt::AlignVCenter) {
    p.setFont(f);
    p.setPen(c);
    p.drawText(r, flags, s);
}

// Hairline strokes must stay at least 1.5 device pixels wide so fractional DPI
// scales (125% / 150%) do not break them into intermittent anti-aliased dots.
inline qreal HairlineWidth(const QPainter& p, qreal logical = 1.0) {
    const qreal dpr = p.device() ? std::max<qreal>(1.0, p.device()->devicePixelRatio()) : 1.0;
    return std::max(logical, 1.5 / dpr);
}

inline void Glass(QPainter& p, const QRectF& r, qreal radius, const QColor& fill,
                  const QColor& outline = tokens::Strong()) {
    QPainterPath path;
    path.addRoundedRect(r, radius, radius);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillPath(path, fill);
    p.setPen(QPen(outline, HairlineWidth(p)));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.restore();
}

// ---------------------------------------------------------------- icons
enum class Icon {
    Pose,
    Face,
    Camera,
    Light,
    Record,
    Motion,
    Silk,
    Spark,
    Heart,
    Hand,
};

// Painted on a 24x24 grid, then scaled into `box`.
inline void PaintIcon(QPainter& p, Icon icon, const QRectF& box, const QColor& color,
                      qreal width = 1.85) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal gridScale = box.width() / 24.0;
    const qreal dpr = p.device() ? std::max<qreal>(1.0, p.device()->devicePixelRatio()) : 1.0;
    // Never let an icon stroke fall below 1.5 device pixels.
    const qreal stroke = std::max(width, gridScale > 0 ? 1.5 / (gridScale * dpr) : width);
    p.translate(box.topLeft());
    p.scale(gridScale, box.height() / 24.0);
    QPen pen(color, stroke);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    QPainterPath path;
    switch (icon) {
    case Icon::Pose: // heart + motion arc
        path.moveTo(12, 20.5);
        path.cubicTo(8.6, 18.1, 4.6, 15.4, 4.6, 10.9);
        path.cubicTo(4.6, 8.2, 7.1, 7.6, 12, 8.3);
        path.cubicTo(16.9, 7.6, 19.4, 8.2, 19.4, 10.9);
        path.cubicTo(19.4, 15.4, 15.4, 18.1, 12, 20.5);
        p.drawPath(path);
        p.drawArc(QRectF(2.0, 2.6, 8.4, 8.4), 200 * 16, 90 * 16);
        break;
    case Icon::Face: // lips
        path.moveTo(4.6, 12);
        path.cubicTo(6.8, 9.4, 9.3, 8.1, 12, 8.1);
        path.cubicTo(14.7, 8.1, 17.2, 9.4, 19.4, 12);
        path.cubicTo(17.2, 14.6, 14.7, 15.9, 12, 15.9);
        path.cubicTo(9.3, 15.9, 6.8, 14.6, 4.6, 12);
        p.drawPath(path);
        p.drawLine(QPointF(4.6, 12), QPointF(19.4, 12));
        break;
    case Icon::Camera:
        p.drawRoundedRect(QRectF(3.4, 7, 12.4, 10), 2.6, 2.6);
        path.moveTo(15.8, 10.6);
        path.lineTo(20.4, 8.4);
        path.lineTo(20.4, 15.8);
        path.lineTo(15.8, 13.6);
        path.closeSubpath();
        p.drawPath(path);
        p.drawLine(QPointF(9.6, 10.2), QPointF(8.0, 13.6));
        p.drawLine(QPointF(9.6, 10.2), QPointF(11.2, 13.6));
        break;
    case Icon::Light:
        path.moveTo(9.4, 3.6);
        path.lineTo(14.6, 3.6);
        path.lineTo(18, 20.4);
        path.lineTo(6, 20.4);
        path.closeSubpath();
        p.drawPath(path);
        path = QPainterPath();
        path.moveTo(12, 8.2);
        path.cubicTo(11.1, 9.2, 9.7, 9.4, 9.7, 10.8);
        path.cubicTo(9.7, 12.1, 10.9, 13, 12, 13);
        path.cubicTo(13.1, 13, 14.3, 12.1, 14.3, 10.8);
        path.cubicTo(14.3, 9.4, 12.9, 9.2, 12, 8.2);
        p.drawPath(path);
        break;
    case Icon::Record:
        p.drawEllipse(QPointF(12, 12), 8.2, 8.2);
        p.drawEllipse(QPointF(12, 12), 3.6, 3.6);
        p.drawLine(QPointF(12, 2.4), QPointF(12, 4.2));
        p.drawLine(QPointF(12, 19.8), QPointF(12, 21.6));
        break;
    case Icon::Motion:
        path.moveTo(9, 18.4);
        path.lineTo(9, 6.2);
        path.lineTo(18.2, 4.1);
        path.lineTo(18.2, 15.7);
        p.drawPath(path);
        p.drawEllipse(QPointF(6.6, 18.6), 2.4, 2.4);
        p.drawEllipse(QPointF(15.8, 16.4), 2.4, 2.4);
        break;
    case Icon::Silk:
        for (int i = 0; i < 3; ++i) {
            const qreal y = 7.4 + i * 5.0;
            path = QPainterPath();
            path.moveTo(3.4, y);
            path.cubicTo(7.0, y, 7.6, y + 2.2, 12, y + 2.2);
            path.cubicTo(16.4, y + 2.2, 17.0, y, 20.6, y);
            p.drawPath(path);
        }
        break;
    case Icon::Spark:
        path.moveTo(12, 2.8);
        path.lineTo(14.2, 9.2);
        path.lineTo(20.6, 11.4);
        path.lineTo(14.2, 13.6);
        path.lineTo(12, 20);
        path.lineTo(9.8, 13.6);
        path.lineTo(3.4, 11.4);
        path.lineTo(9.8, 9.2);
        path.closeSubpath();
        p.drawPath(path);
        break;
    case Icon::Heart:
        path.moveTo(12, 20.6);
        path.cubicTo(8.2, 18.0, 4.4, 15.4, 4.4, 10.7);
        path.cubicTo(4.4, 8.1, 7.2, 7.2, 12, 8.0);
        path.cubicTo(16.8, 7.2, 19.6, 8.1, 19.6, 10.7);
        path.cubicTo(19.6, 15.4, 15.8, 18.0, 12, 20.6);
        p.drawPath(path);
        break;
    case Icon::Hand:
        p.drawRoundedRect(QRectF(6.9, 9.4, 3.0, 5.4), 1.5, 1.5);
        p.drawRoundedRect(QRectF(9.9, 6.8, 3.0, 8.0), 1.5, 1.5);
        p.drawRoundedRect(QRectF(12.9, 8.4, 3.0, 6.4), 1.5, 1.5);
        path.moveTo(6.9, 12.2);
        path.cubicTo(5.6, 13.2, 5.2, 14.4, 6.0, 15.6);
        path.cubicTo(7.2, 17.6, 9.6, 19.2, 12.4, 19.2);
        path.cubicTo(15.6, 19.2, 18.2, 16.8, 18.2, 13.6);
        path.lineTo(18.2, 9.6);
        p.drawPath(path);
        break;
    }
    p.restore();
}

} // namespace mikudancestudio::qt::velvet
