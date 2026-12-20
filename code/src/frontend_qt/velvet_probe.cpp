#include "velvet_probe.hpp"

#include "editor_window.hpp"
#include "velvet/velvet_widgets.hpp"
#include "mikudancestudio/scene_frame_producer.hpp"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QShortcut>
#include <QTimer>
#include <QThread>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <optional>
#include <system_error>
#include <vector>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#endif

namespace mikudancestudio::qt {
#ifdef Q_OS_WIN
namespace {

QString Hex(HWND window) {
    return QStringLiteral("0x%1").arg(quintptr(window), 0, 16);
}

QString ClassOf(HWND window) {
    wchar_t text[256]{};
    GetClassNameW(window, text, 255);
    return QString::fromWCharArray(text);
}

bool Same(HWND a, HWND b) {
    return a && b && a == b;
}

struct Layer {
    QString name;
    HWND window = nullptr;
    bool visible = false;
};

QString LayerAt(const std::vector<Layer>& layers, HWND window) {
    for (const auto& layer : layers)
        if (Same(layer.window, window))
            return layer.name;
    return {};
}

HWND LayerNamed(const std::vector<Layer>& layers, const QString& name) {
    for (const auto& layer : layers)
        if (layer.name == name)
            return layer.window;
    return nullptr;
}

// The partial overlays (chrome / coach / HUD) are top-level translucent
// windows above the viewport. Mouse input is routed by the desktop hit test:
// fully transparent pixels of a layered window and WS_EX_TRANSPARENT windows
// are skipped, so WindowFromPoint is the same answer the user's click gets.
HWND HitTestAt(POINT screenPoint) {
    return WindowFromPoint(screenPoint);
}

// Captures what the user actually sees, including the layered overlays that
// live in their own top-level windows (PrintWindow only sees the main HWND).
void SaveScreenPng(HWND window, const QString& path) {
    RECT rect{};
    if (!GetWindowRect(window, &rect))
        return;
    const int width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0)
        return;
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap && bits) {
        HGDIOBJ old = SelectObject(memory, bitmap);
        // CAPTUREBLT includes layered / top-level translucent overlays that
        // SRCCOPY alone leaves out.
        BitBlt(memory, 0, 0, width, height, screen, rect.left, rect.top, SRCCOPY | CAPTUREBLT);
        QImage image(static_cast<uchar*>(bits), width, height, QImage::Format_RGB32);
        image.save(path);
        SelectObject(memory, old);
    }
    if (bitmap)
        DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
}

QPoint Physical(const QPoint& logical, qreal ratio) {
    return QPoint(int(std::lround(logical.x() * ratio)), int(std::lround(logical.y() * ratio)));
}

QString CameraText(EditorWindow& window) {
    const auto& camera = window.Session().Runtime().Session()->Pose().camera;
    return QStringLiteral("rot=(%1,%2,%3) dist=%4 pos=(%5,%6,%7)")
        .arg(double(camera.rotation[0]), 0, 'f', 4)
        .arg(double(camera.rotation[1]), 0, 'f', 4)
        .arg(double(camera.rotation[2]), 0, 'f', 4)
        .arg(double(camera.distance), 0, 'f', 4)
        .arg(double(camera.position[0]), 0, 'f', 3)
        .arg(double(camera.position[1]), 0, 'f', 3)
        .arg(double(camera.position[2]), 0, 'f', 3);
}

} // namespace

bool RunVelvetProbe(EditorWindow& window, const QString& basePath) {
    if (!window.VelvetUi())
        return false;
    QDir().mkpath(QFileInfo(basePath).absolutePath());
    window.VelvetUi()->ShowStage();
    window.show();
    window.raise();
    window.activateWindow();

    QTimer::singleShot(1000, &window, [&window, basePath] {
        auto* shell = window.VelvetUi();
        if (!shell) {
            window.close();
            return;
        }
        auto* chrome = shell->Chrome();
        auto* hud = shell->Hud();
        auto* coach = shell->Coach();
        auto* start = shell->Start();
        auto* container = window.findChild<QWidget*>(QStringLiteral("editor.viewportContainer"));
        QWindow* viewport = window.RenderWindow();
        QJsonObject report;

        const HWND mainWindow = reinterpret_cast<HWND>(window.winId());
        const qreal ratio = window.devicePixelRatio();
        // Bring the window forward; a covered window makes WindowFromPoint (the
        // desktop-level probe) report another application instead.
        SetForegroundWindow(mainWindow);
        BringWindowToTop(mainWindow);
        SetActiveWindow(mainWindow);
        QCoreApplication::processEvents();

        std::vector<Layer> layers{
            {QStringLiteral("main"), mainWindow, window.isVisible()},
            {QStringLiteral("shell"), reinterpret_cast<HWND>(shell->winId()), shell->isVisible()},
            {QStringLiteral("chrome"), reinterpret_cast<HWND>(chrome->winId()),
             chrome->isVisible()},
            {QStringLiteral("hud"), reinterpret_cast<HWND>(hud->winId()), hud->isVisible()},
            {QStringLiteral("start"), reinterpret_cast<HWND>(start->winId()), start->isVisible()},
            {QStringLiteral("coach"), reinterpret_cast<HWND>(coach->winId()), coach->isVisible()},
            {QStringLiteral("container"), reinterpret_cast<HWND>(container->winId()),
             container->isVisible()},
            {QStringLiteral("viewport"), reinterpret_cast<HWND>(viewport->winId()),
             viewport->isVisible()},
        };

        QJsonArray layerArray;
        for (const auto& layer : layers) {
            QJsonObject entry;
            entry["name"] = layer.name;
            entry["hwnd"] = Hex(layer.window);
            entry["class"] = ClassOf(layer.window);
            entry["visible"] = layer.visible;
            const LONG_PTR style = GetWindowLongPtrW(layer.window, GWL_EXSTYLE);
            entry["exStyle"] = QString::number(qulonglong(style), 16);
            entry["clickThrough"] = (style & WS_EX_TRANSPARENT) != 0;
            if (layer.window) {
                RECT rect{};
                if (GetWindowRect(layer.window, &rect))
                    entry["rect"] = QJsonArray{int(rect.left), int(rect.top), int(rect.right),
                                               int(rect.bottom)};
                RECT client{};
                if (GetClientRect(layer.window, &client))
                    entry["client"] = QJsonArray{int(client.right), int(client.bottom)};
                entry["windowVisible"] = IsWindowVisible(layer.window) != FALSE;
                if (const HWND owner = GetWindow(layer.window, GW_OWNER))
                    entry["owner"] = Hex(owner);
            }
            layerArray.push_back(entry);
        }
        report["layers"] = layerArray;
        {
            // Z-order of our windows, front to back (EnumWindows order).
            std::vector<HWND> order;
            EnumWindows(
                [](HWND window, LPARAM param) -> BOOL {
                    auto* list = reinterpret_cast<std::vector<HWND>*>(param);
                    if (IsWindowVisible(window))
                        list->push_back(window);
                    return TRUE;
                },
                reinterpret_cast<LPARAM>(&order));
            QJsonArray z;
            for (const auto& layer : layers) {
                const auto found = std::find(order.begin(), order.end(), layer.window);
                QJsonObject entry;
                entry["name"] = layer.name;
                entry["zIndex"] =
                    found == order.end() ? -1 : int(std::distance(order.begin(), found));
                z.push_back(entry);
            }
            report["zOrder"] = z;
        }
        report["windowTitle"] = window.windowTitle();
        report["processId"] = int(GetCurrentProcessId());
        report["mainHwnd"] = Hex(mainWindow);
        report["foreground"] = Same(GetForegroundWindow(), mainWindow);
        report["devicePixelRatio"] = ratio;
        report["windowClientLogical"] = QJsonArray{window.width(), window.height()};

        const auto probeAt = [&](const QString& name, QWidget* owner, const QPoint& local) {
            const QPoint logicalGlobal = owner->mapToGlobal(local);
            const QPoint physical = Physical(logicalGlobal, ratio);
            POINT desktopPoint{physical.x(), physical.y()};
            const HWND desktop = WindowFromPoint(desktopPoint);
            QJsonObject entry;
            entry["name"] = name;
            entry["local"] = QJsonArray{local.x(), local.y()};
            entry["hwnd"] = Hex(desktop);
            entry["layer"] = LayerAt(layers, desktop);
            entry["class"] = ClassOf(desktop);
            entry["desktopHwnd"] = Hex(desktop);
            entry["desktopLayer"] = LayerAt(layers, desktop);
            return entry;
        };

        QJsonArray points;
        points.push_back(probeAt(QStringLiteral("stage"), shell,
                                 QPoint(shell->width() / 2, shell->height() / 2)));
        points.push_back(probeAt(QStringLiteral("dock-light"), chrome,
                                 chrome->DockHits().value(4).center().toPoint()));
        points.push_back(
            probeAt(QStringLiteral("hud"), hud, QPoint(hud->width() / 2, hud->height() / 2)));
        points.push_back(probeAt(QStringLiteral("chip"), shell, QPoint(50, 39)));
        report["points"] = points;

        // ---------------------------------------------------------- dock click
        {
            const QPoint local = chrome->DockHits().value(4).center().toPoint();
            const QPoint logicalGlobal = chrome->mapToGlobal(local);
            const QPoint physical = Physical(logicalGlobal, ratio);
            const HWND target = HitTestAt({physical.x(), physical.y()});
            POINT client{physical.x(), physical.y()};
            ScreenToClient(target, &client);
            const int before = window.VelvetDock();
            SendMessageW(target, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(client.x, client.y));
            SendMessageW(target, WM_LBUTTONUP, 0, MAKELPARAM(client.x, client.y));
            QCoreApplication::processEvents();
            QJsonObject entry;
            entry["hwnd"] = Hex(target);
            entry["layer"] = LayerAt(layers, target);
            entry["before"] = before;
            entry["after"] = window.VelvetDock();
            entry["chromeActive"] = chrome->DockActive();
            entry["ok"] = window.VelvetDock() == 4;
            report["dockClick"] = entry;
        }

        // --------------------------------------------------------- HUD pass-through
        {
            const QPoint local(hud->width() / 2, hud->height() / 2);
            const QPoint physical = Physical(hud->mapToGlobal(local), ratio);
            const HWND target = HitTestAt({physical.x(), physical.y()});
            QJsonObject entry;
            entry["hwnd"] = Hex(target);
            entry["layer"] = LayerAt(layers, target);
            entry["hudBlocking"] = Same(target, LayerNamed(layers, QStringLiteral("hud")));
            report["hudPassThrough"] = entry;
        }

        // ------------------------------------------------------------- orbit / zoom
        {
            const QPoint local(shell->width() / 2, shell->height() / 2);
            const QPoint physical = Physical(shell->mapToGlobal(local), ratio);
            const HWND target = HitTestAt({physical.x(), physical.y()});
            POINT client{physical.x(), physical.y()};
            ScreenToClient(target, &client);
            const QString before = CameraText(window);
            SendMessageW(target, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(client.x, client.y));
            for (int step = 1; step <= 6; ++step)
                SendMessageW(target, WM_MOUSEMOVE, MK_RBUTTON,
                             MAKELPARAM(client.x + 9 * step, client.y + 2 * step));
            SendMessageW(target, WM_RBUTTONUP, 0, MAKELPARAM(client.x + 54, client.y + 12));
            QCoreApplication::processEvents();
            QJsonObject orbit;
            orbit["hwnd"] = Hex(target);
            orbit["layer"] = LayerAt(layers, target);
            orbit["before"] = before;
            orbit["after"] = CameraText(window);
            orbit["changed"] = orbit["before"].toString() != orbit["after"].toString();
            report["orbit"] = orbit;

            const QString wheelBefore = CameraText(window);
            SendMessageW(target, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA),
                         MAKELPARAM(physical.x(), physical.y()));
            QCoreApplication::processEvents();
            QJsonObject zoom;
            zoom["before"] = wheelBefore;
            zoom["after"] = CameraText(window);
            zoom["changed"] = zoom["before"].toString() != zoom["after"].toString();
            report["zoom"] = zoom;
        }

        // ------------------------------------------------------- tutorial hole routing
        {
            shell->StartCoach(0);
            QCoreApplication::processEvents();
            const QRectF hole = coach->Hole();
            const QPoint centre = hole.center().toPoint();
            QJsonObject entry;
            entry["holeHwnd"] = probeAt(QStringLiteral("coach-hole"), coach, centre);
            entry["cardHwnd"] =
                probeAt(QStringLiteral("coach-card"), coach, QPoint(60, coach->height() - 60));
            entry["nextEnabled"] = coach->NextEnabled();
            const QPoint physical = Physical(coach->mapToGlobal(centre), ratio);
            const HWND hit = HitTestAt({physical.x(), physical.y()});
            entry["holeReachesViewport"] =
                Same(hit, LayerNamed(layers, QStringLiteral("viewport"))) ||
                Same(hit, LayerNamed(layers, QStringLiteral("container")));
            report["coach"] = entry;
            coach->hide();
            QCoreApplication::processEvents();
        }

        // ------------------------------------------------------------ model click
        {
            QJsonObject entry;
            const QString modelPath = qEnvironmentVariable("MDS_VELVET_PROBE_MODEL");
            entry["modelPath"] = modelPath;
            if (!modelPath.isEmpty()) {
                std::string reason;
                const bool imported = window.Session().ImportModel(
                    std::filesystem::u8path(modelPath.toStdString()), reason);
                entry["imported"] = imported;
                if (!imported)
                    entry["importError"] = QString::fromStdString(reason);
                window.Refresh();
                QCoreApplication::processEvents();
                // Import selects the new model; go back to camera mode so the
                // click below has to select it again.
                std::string clear;
                window.Session().SelectModel(255, clear);
                window.Refresh();
                QCoreApplication::processEvents();
                const auto& models = window.Session().Document().models;
                const std::uint8_t slot =
                    models.empty() ? std::uint8_t(255) : std::uint8_t(models.front().slot);
                entry["modelSlot"] = int(slot);
                const QSize size = viewport->size() * ratio;
                std::vector<cpu_bone::ScreenPoint> points;
                if (!models.empty() &&
                    render::SceneBoneScreenPoints(window.Session().Runtime(), slot,
                                                  unsigned(std::max(1, size.width())),
                                                  unsigned(std::max(1, size.height())), points,
                                                  reason, std::optional<std::uint8_t>(255))) {
                    int left = std::numeric_limits<int>::max(), top = left;
                    int right = std::numeric_limits<int>::min(), bottom = right;
                    for (const auto& point : points) {
                        if (point.clipW <= 0 || point.x >= 393939 || point.y >= 393939)
                            continue;
                        left = std::min(left, point.x);
                        right = std::max(right, point.x);
                        top = std::min(top, point.y);
                        bottom = std::max(bottom, point.y);
                    }
                    if (right > left && bottom > top) {
                        const QPointF localLogical((left + right) / 2.0 / ratio,
                                                   (top + bottom) / 2.0 / ratio);
                        entry["bounds"] = QJsonArray{left, top, right, bottom};
                        entry["viewportLogical"] =
                            QJsonArray{viewport->width(), viewport->height()};
                        entry["localLogical"] = QJsonArray{localLogical.x(), localLogical.y()};
                        entry["directPick"] = window.PickModelAt(localLogical);
                        entry["directPickSelected"] = int(window.Session().Selected().model);
                        if (entry["directPickSelected"].toInt() != 255) {
                            std::string reset;
                            window.Session().SelectModel(255, reset);
                            window.Refresh();
                        }
                        const QPoint physical =
                            Physical(container->mapToGlobal(localLogical.toPoint()), ratio);
                        entry["screenPhysical"] = QJsonArray{physical.x(), physical.y()};
                        const HWND hit = HitTestAt({physical.x(), physical.y()});
                        POINT client{physical.x(), physical.y()};
                        ScreenToClient(hit, &client);
                        entry["clickLayer"] = LayerAt(layers, hit);
                        entry["selectedBefore"] = int(window.Session().Selected().model);
                        SendMessageW(hit, WM_LBUTTONDOWN, MK_LBUTTON,
                                     MAKELPARAM(client.x, client.y));
                        SendMessageW(hit, WM_LBUTTONUP, 0, MAKELPARAM(client.x, client.y));
                        QCoreApplication::processEvents();
                        entry["selectedAfter"] = int(window.Session().Selected().model);
                        entry["ok"] = window.Session().Selected().model != 255;
                        if (window.Session().Selected().model != 255) {
                            // P0-13: the tutorial spotlight follows the model's
                            // projected skeleton, not a fixed rectangle.
                            shell->StartCoach(1);
                            QCoreApplication::processEvents();
                            const QRectF hole = coach->Hole();
                            const QRectF modelRect = shell->ModelRect();
                            entry["coachHole"] =
                                QJsonArray{hole.x(), hole.y(), hole.width(), hole.height()};
                            entry["coachModelRect"] =
                                QJsonArray{modelRect.x(), modelRect.y(), modelRect.width(),
                                           modelRect.height()};
                            entry["spotlightCoversModel"] = hole.contains(modelRect.center()) &&
                                                            hole.width() > modelRect.width();
                            SaveScreenPng(mainWindow, basePath + QStringLiteral("-coach.png"));
                            coach->hide();
                            QCoreApplication::processEvents();
                        }
                    }
                }
            }
            report["modelClick"] = entry;
        }

        // ------------------------------------------------------- keyboard shortcuts
        {
            QJsonArray shortcuts;
            for (auto* shortcut : shell->findChildren<QShortcut*>()) {
                QJsonObject entry;
                entry["key"] = shortcut->key().toString(QKeySequence::NativeText);
                entry["enabled"] = shortcut->isEnabled();
                shortcuts.push_back(entry);
            }
            report["shortcuts"] = shortcuts;
        }

        // ------------------------------------------------ S2: perf / paths / export
        {
            shell->OpenRender();
            QCoreApplication::processEvents();
            auto* sheet = shell->Render();
            const auto& stats = shell->Hud()->Current();
            QJsonObject hud;
            hud["fps"] = stats.fps;
            hud["frameMs"] = stats.frameMs;
            hud["low"] = stats.low;
            hud["vram"] = stats.vram;
            hud["path"] = stats.path;
            hud["backend"] = stats.backend;
            hud["resolution"] = stats.resolution;
            hud["rt"] = stats.rt;
            report["hud"] = hud;

            QJsonObject paths;
            QJsonArray cards;
            for (int i = 0; i < 4; ++i) {
                QJsonObject card;
                card["available"] = sheet->PathAvailable(i);
                card["reason"] = sheet->Path(i).reason;
                card["measured"] = sheet->Path(i).measured;
                card["fps"] = sheet->Path(i).fps;
                cards.push_back(card);
            }
            paths["cards"] = cards;
            paths["active"] = sheet->Index();
            paths["range"] = QJsonArray{int(sheet->Export().first), int(sheet->Export().last)};
            paths["size"] = QJsonArray{int(sheet->Export().width), int(sheet->Export().height)};
            paths["destination"] = sheet->Export().destination;
            report["renderSheet"] = paths;
            SaveScreenPng(mainWindow, basePath + QStringLiteral("-sheet.png"));

            QJsonObject exportResult;
            const QString destination = basePath + QStringLiteral("-export");
            std::error_code ignored;
            std::filesystem::remove_all(std::filesystem::u8path(destination.toStdString()),
                                        ignored);
            VelvetExportRequest request;
            request.destination = std::filesystem::u8path(destination.toStdString());
            request.first = 0;
            request.last = 1;
            request.width = 64;
            request.height = 48;
            QString error;
            exportResult["started"] = window.StartVelvetExport(request, &error);
            if (!error.isEmpty())
                exportResult["error"] = error;
            QElapsedTimer exportClock;
            exportClock.start();
            while (window.VelvetExportRunning() && exportClock.elapsed() < 30000) {
                QCoreApplication::processEvents();
                QThread::msleep(20);
            }
            window.PollVelvetExport();
            exportResult["succeeded"] = window.VelvetExportSucceeded();
            exportResult["status"] = window.VelvetExportStatus();
            exportResult["frames"] =
                QDir(destination).entryList({QStringLiteral("frame_*.png")}).size();
            report["export"] = exportResult;
            sheet->Close();
            QCoreApplication::processEvents();
        }

        // The camera drag above registers a key and marks the document dirty;
        // closeEvent would open the unsaved-changes prompt and hold the window.
        // Record that and undo the probe's own edit so the app can exit.
        {
            QJsonObject shutdown;
            shutdown["dirtyAfterInput"] = window.Session().Dirty();
            std::string reason;
            const bool undone = !window.Session().Dirty() || window.Session().Undo(reason);
            shutdown["undone"] = undone;
            shutdown["dirtyAfterUndo"] = window.Session().Dirty();
            if (!undone)
                shutdown["undoError"] = QString::fromStdString(reason);
            if (window.Session().Dirty()) {
                // Persist the probe's own import so closeEvent does not block on
                // the unsaved-changes prompt.
                shutdown["savedForShutdown"] = window.Save(Path(basePath + QStringLiteral(".pmm")));
                shutdown["dirtyAfterSave"] = window.Session().Dirty();
            }
            report["shutdown"] = shutdown;
        }

        const QString jsonPath = basePath + QStringLiteral(".json");
        QFile file(jsonPath);
        const QByteArray json = QJsonDocument(report).toJson(QJsonDocument::Indented);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            file.write(json);
        file.close();
        SaveScreenPng(mainWindow, basePath + QStringLiteral(".png"));
        window.close();
        // Watchdog: the probe must let the application event loop finish. If
        // the main window is still alive 8 s after close (for example a
        // promoted top-level overlay kept QApplication waiting), fail with a
        // distinct exit code and leave the PID/HWND for diagnosis.
        const auto processId = GetCurrentProcessId();
        const QString mainHwnd = Hex(mainWindow);
        QTimer::singleShot(8000, &window, [processId, mainHwnd, basePath] {
            QFile stuck(basePath + QStringLiteral(".stuck.txt"));
            if (stuck.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                stuck.write(QStringLiteral("pid=%1 hwnd=%2: main window did not close within 8s\n")
                                .arg(processId)
                                .arg(mainHwnd)
                                .toUtf8());
            }
            std::fprintf(stderr, "velvet-probe timeout: pid=%lu hwnd=%s\n",
                         static_cast<unsigned long>(processId), mainHwnd.toUtf8().constData());
            std::fflush(stderr);
            std::_Exit(3);
        });
    });
    return true;
}
#else
bool RunVelvetProbe(EditorWindow&, const QString&) {
    return false;
}
#endif
} // namespace mikudancestudio::qt
