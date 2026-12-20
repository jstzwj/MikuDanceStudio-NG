#pragma once
// Window sizing for the After-Dark stage / entry UI.
//
// Spec: docs/design/system/WINDOW_AND_ASPECT.md
//   * default client 1280x720 (16:9); 1600x900 when the work area is >= 1920x1080
//   * clamped to 90% of the available work area; minimum 1024x576 (16:9)
//   * the classic editor keeps its own 1024x768 default and 640x480 minimum and
//     is never resized by this helper.
#include <QSize>
#include <QtGlobal>
#include <algorithm>

namespace mikudancestudio::qt::layout {

// 16:9 sizes are multiples of 16x9 so the aspect is exact at any DPI.
inline int VelvetWindowUnit(const QSize& available) {
    int unit = (available.width() >= 1920 && available.height() >= 1080) ? 100 : 80;
    if (available.width() > 0 && available.height() > 0) {
        unit = std::min(unit, int(available.width() * 0.9) / 16);
        unit = std::min(unit, int(available.height() * 0.9) / 9);
    }
    return std::max(64, unit);
}

inline QSize VelvetWindowSize(const QSize& available) {
    const int unit = VelvetWindowUnit(available);
    return QSize(unit * 16, unit * 9);
}

inline bool IsSixteenByNine(const QSize& size) {
    return size.height() > 0 && qint64(size.width()) * 9 == qint64(size.height()) * 16;
}

// Largest 16:9 client size that fits inside `size` (at least 1024x576 when the
// given area allows it). Used to repair a remembered size that no longer fits.
inline QSize FitSixteenByNine(const QSize& size) {
    const int unit = std::max(1, std::min(size.width() / 16, size.height() / 9));
    return QSize(unit * 16, unit * 9);
}

} // namespace mikudancestudio::qt::layout
