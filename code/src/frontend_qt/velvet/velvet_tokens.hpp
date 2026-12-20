#pragma once
// After-Dark design tokens for the Qt Velvet UI (entry screen + stage HUD).
//
// Single source of truth: docs/design/system/tokens.json (v1.0.0, 2026-12-20).
// The comment above each block names the token path in that JSON. UI code must
// take colours, radii and font sizes from here instead of writing literals.
// The classic editor keeps its own palette in editor_style.cpp; these values do
// not touch it.
#include <QColor>
#include <QFont>
#include <QStringList>

namespace mikudancestudio::qt::velvet::tokens {

// colors.afterdark.bg
inline QColor Ink() {
    return QColor(0x0A, 0x06, 0x0B);
}
inline QColor Ink2() {
    return QColor(0x15, 0x0B, 0x11);
}
inline QColor Wine() {
    return QColor(0x2A, 0x0C, 0x18);
}
inline QColor Velvet() {
    return QColor(0x3C, 0x12, 0x22);
}

// colors.afterdark.surface
inline QColor Hud(int alpha = 224) {
    return QColor(16, 9, 14, alpha);
} // 0.88
inline QColor HudSolid() {
    return QColor(0x16, 0x0D, 0x14);
}
inline QColor Raised() {
    return QColor(0x21, 0x13, 0x1C);
}
inline QColor Toast() {
    return QColor(0x23, 0x12, 0x19);
}

// colors.afterdark.line
inline QColor Hairline() {
    return QColor(236, 201, 166, 51);
} // 0.20
inline QColor Strong() {
    return QColor(236, 201, 166, 112);
} // 0.44
inline QColor Soft() {
    return QColor(255, 255, 255, 15);
} // 0.06

// colors.afterdark.text
inline QColor Text() {
    return QColor(248, 238, 242);
}
inline QColor TextSecondary() {
    return QColor(248, 238, 242, 204);
} // 0.80
inline QColor TextTertiary() {
    return QColor(248, 238, 242, 168);
} // 0.66
inline QColor TextOnRose() {
    return QColor(0x2A, 0x07, 0x12);
}

// colors.afterdark.accent
inline QColor Rose() {
    return QColor(0xFF, 0x5F, 0x8B);
}
inline QColor RoseSoft() {
    return QColor(0xFF, 0xA3, 0xBB);
}
inline QColor Champagne() {
    return QColor(0xEC, 0xC9, 0xA6);
}

// colors.afterdark.semantic
inline QColor Success() {
    return QColor(0x86, 0xE3, 0xB4);
}
inline QColor Warning() {
    return QColor(0xFF, 0xC9, 0x78);
}
inline QColor Danger() {
    return QColor(0xFF, 0x8A, 0x8A);
}
inline QColor Info() {
    return QColor(0xA9, 0xC8, 0xFF);
}
inline QColor Focus() {
    return QColor(0xFF, 0xD9, 0xA0);
}

// radius / hit / typography tokens
inline constexpr int kRadiusPanel = 20;
inline constexpr int kRadiusCard = 14;
inline constexpr int kRadiusControl = 10;
inline constexpr int kHitDesktopMin = 32;
inline constexpr int kHitTouchMin = 44;
inline constexpr int kPrimaryButtonHeight = 44;
inline constexpr int kMinInfoPx = 12;

// typography.families: serif = Bodoni/Georgia/CJK serif; sans = Segoe UI +
// CJK fallbacks; mono = Cascadia/Consolas + CJK fallback so mixed strings never
// render tofu boxes.
inline QStringList SansFamilies() {
    return {QStringLiteral("Segoe UI"), QStringLiteral("SF Pro Text"),
            QStringLiteral("Noto Sans SC"), QStringLiteral("Microsoft YaHei UI"),
            QStringLiteral("Noto Sans CJK SC")};
}
inline QStringList SerifFamilies() {
    return {QStringLiteral("Bodoni BT"),    QStringLiteral("Bodoni 72"),
            QStringLiteral("Didot"),        QStringLiteral("Georgia"),
            QStringLiteral("SimSun"),       QStringLiteral("Songti SC"),
            QStringLiteral("Noto Serif SC")};
}
inline QStringList MonoFamilies() {
    return {QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"), QStringLiteral("SF Mono"),
            QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Noto Sans SC")};
}

} // namespace mikudancestudio::qt::velvet::tokens
