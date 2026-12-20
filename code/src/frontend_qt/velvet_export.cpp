// Velvet S2: live performance sample, render-path availability and the real
// export pipeline behind the render sheet (progress/cancel/failure included).
#include "editor_window.hpp"

#include "export_dialog.hpp"
#include "velvet/velvet_widgets.hpp"
#include "viewport.hpp"
#include "mikudancestudio/export_job.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iterator>

namespace mikudancestudio::qt {
namespace {

QString BackendLabel(rhi::Backend backend) {
    switch (backend) {
    case rhi::Backend::Null:
        return QStringLiteral("Null");
    case rhi::Backend::D3D9:
        return QStringLiteral("D3D9");
    case rhi::Backend::D3D11:
        return QStringLiteral("D3D11");
    case rhi::Backend::D3D12:
        return QStringLiteral("D3D12");
    case rhi::Backend::Vulkan:
        return QStringLiteral("Vulkan");
    case rhi::Backend::Metal:
        return QStringLiteral("Metal");
    }
    return {};
}

QString PathLabel(SceneRenderPath path) {
    switch (path) {
    case SceneRenderPath::RayDefault:
        return QStringLiteral("Ray-MMD");
    case SceneRenderPath::Legacy:
        return QStringLiteral("MMD 固定管线");
    case SceneRenderPath::RayTracing:
        return QStringLiteral("RayTracing · CPU");
    case SceneRenderPath::RayTracingGpu:
        return QStringLiteral("RayTracing · GPU");
    }
    return {};
}

QString ExportReason(const std::string& reason) {
    if (reason == "export-cancelled")
        return QStringLiteral("已取消；已完成帧保留在临时目录外，未发布。");
    if (reason == "export-destination-exists")
        return QStringLiteral("目标已存在，请换一个位置或名称。");
    if (reason == "export-parent-directory-missing")
        return QStringLiteral("上级目录不存在，请先创建或在已存在的目录里导出。");
    if (reason == "export-destination-required")
        return QStringLiteral("还没有选择导出目标。");
    if (reason == "export-image-write-failed")
        return QStringLiteral("写入失败：目标目录不可写或磁盘已满。");
    if (reason == "export-rate-invalid")
        return QStringLiteral("帧率无效。");
    if (reason.empty())
        return QStringLiteral("导出失败（没有原因码）。");
    return QStringLiteral("导出失败：") + QString::fromStdString(reason);
}

} // namespace

void EditorWindow::UpdateVelvetStats() {
    if (!velvet_ || !viewport_)
        return;
    if (!velvetStatsClock_.isValid())
        velvetStatsClock_.start();
    const qint64 now = velvetStatsClock_.elapsed();
    const std::uint64_t submissions = viewport_->Submissions();
    velvet::PerfHud::Stats stats;
    const bool measured = submissions > 0 || viewport_->FrameBuilds() > 0;
    stats.fps = measured ? 0 : -1;
    if (velvetLastStatsMs_ > 0 && now > velvetLastStatsMs_) {
        const double seconds = double(now - velvetLastStatsMs_) / 1000.0;
        const std::uint64_t frames =
            submissions >= velvetLastSubmissions_ ? submissions - velvetLastSubmissions_ : 0;
        if (seconds >= 0.05 && frames > 0) {
            stats.fps = int(std::lround(double(frames) / seconds));
            stats.frameMs = seconds * 1000.0 / double(frames);
            // The sample window is 250 ms; give each presented frame in it one
            // slot in the ring so the 1% low reflects recent slow windows.
            const unsigned copies = unsigned(std::min<std::uint64_t>(frames, 16));
            for (unsigned i = 0; i < copies; ++i) {
                velvetFrameMs_[velvetFrameIndex_] = stats.frameMs;
                velvetFrameIndex_ = (velvetFrameIndex_ + 1) % int(std::size(velvetFrameMs_));
                velvetFrameCount_ = std::min(velvetFrameCount_ + 1, int(std::size(velvetFrameMs_)));
            }
        }
    }
    velvetLastStatsMs_ = now;
    velvetLastSubmissions_ = submissions;
    if (velvetFrameCount_ > 0) {
        std::array<double, 240> sorted{};
        std::copy(velvetFrameMs_, velvetFrameMs_ + velvetFrameCount_, sorted.begin());
        std::sort(sorted.begin(), sorted.begin() + velvetFrameCount_, std::greater<double>());
        const int worst = std::max(1, velvetFrameCount_ / 100);
        const double worstMs = sorted[std::size_t(worst - 1)];
        stats.low = worstMs > 0 ? int(std::lround(1000.0 / worstMs)) : -1;
    }
    // No cross-backend VRAM query exists yet; the HUD paints N/A instead of a
    // fabricated number.
    stats.vram = -1;
    // UI readouts follow the viewport's recorded path state, never re-derive
    // the effective path from the session request.
    const SceneRenderPath requested = RequestedRenderPath();
    const SceneRenderPath active = EffectiveRenderPath();
    stats.path = PathLabel(active);
    stats.requestedPath = PathLabel(requested);
    stats.fallbackReason = RenderPathFallbackReason();
    stats.backend = BackendLabel(viewport_->Options().backend);
    const auto& frame = viewport_->PreparedFrame();
    for (const auto& target : frame.targets) {
        if (target.id != frame.finalColor)
            continue;
        stats.resolution =
            QStringLiteral("%1 × %2").arg(target.description.width).arg(target.description.height);
        break;
    }
    if (stats.resolution.isEmpty()) {
        const qreal ratio = viewport_->devicePixelRatio();
        stats.resolution = QStringLiteral("%1 × %2")
                               .arg(qRound(viewport_->width() * ratio))
                               .arg(qRound(viewport_->height() * ratio));
    }
    stats.rt =
        viewport_->RayQuerySupported() ? QStringLiteral("开 · RayQuery") : QStringLiteral("关");

    velvet_->Hud()->SetStats(stats);
    auto* sheet = velvet_->Render();
    sheet->SetLiveStats(stats);
    if (stats.fps >= 0) {
        const int index = int(active);
        velvet::RenderSheet::PathInfo info = sheet->Path(index);
        info.measured = true;
        info.fps = stats.fps;
        info.ms = stats.frameMs;
        info.low = stats.low;
        sheet->SetPathInfo(index, info);
    }
}

void EditorWindow::UpdateVelvetRenderSheet() {
    if (!velvet_ || !viewport_)
        return;
    auto* sheet = velvet_->Render();
    const bool backend = rhi::BackendAvailable(viewport_->Options().backend);
    const bool rayQuery = viewport_->RayQuerySupported();
    const QString backendReason = QStringLiteral("图形后端不可用");
    const QString rayReason = QStringLiteral("需要硬件 RayQuery（D3D12/Vulkan），当前后端不支持");
    struct Entry {
        SceneRenderPath path;
        bool available;
        QString reason;
    };
    const Entry entries[] = {
        {SceneRenderPath::RayDefault, backend, backend ? QString() : backendReason},
        {SceneRenderPath::Legacy, backend, backend ? QString() : backendReason},
        {SceneRenderPath::RayTracing, backend, backend ? QString() : backendReason},
        {SceneRenderPath::RayTracingGpu, backend && rayQuery,
         backend ? (rayQuery ? QString() : rayReason) : backendReason},
    };
    for (const auto& entry : entries) {
        const int index = int(entry.path);
        velvet::RenderSheet::PathInfo info = sheet->Path(index);
        info.available = entry.available;
        info.reason = entry.reason;
        sheet->SetPathInfo(index, info);
    }
    const auto& pathState = viewport_->CurrentPathState();
    const int requested = int(RequestedRenderPath());
    sheet->SetPathState(requested, int(EffectiveRenderPath()), pathState.prepared,
                        RenderPathFallbackReason());

    velvet::RenderSheet::ExportInfo info = sheet->Export();
    const auto& doc = session_.Document();
    const auto start = std::max(0, doc.timeline.playStartFrame);
    const auto stop = std::max(start, doc.timeline.playStopFrame);
    // Values the user typed in the sheet win over the project defaults until
    // another project is opened (RenderSheet::ResetExportEdits + re-apply below).
    if (!info.edited) {
        info.first = unsigned(start);
        info.last = unsigned(stop);
        info.width = doc.envelope.settings.renderWidth;
        info.height = doc.envelope.settings.renderHeight;
    }
    if (info.destination.isEmpty()) {
        QString directory;
        const QString project = Path(session_.Path());
        if (!project.isEmpty())
            directory = QFileInfo(project).absolutePath();
        if (directory.isEmpty())
            directory = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
        if (directory.isEmpty())
            directory = QDir::homePath();
        const QString stem =
            project.isEmpty() ? QStringLiteral("velvet") : QFileInfo(project).completeBaseName();
        info.destination = QDir(directory).filePath(
            info.format == 0 ? stem + QStringLiteral("_frames") : stem + QStringLiteral(".mp4"));
    }
    sheet->SetExportInfo(info);
}

void EditorWindow::StartVelvetExportFromSheet() {
    if (!velvet_)
        return;
    auto* sheet = velvet_->Render();
    const auto info = sheet->Export();
    VelvetExportRequest request;
    request.destination = Path(info.destination);
    request.format = info.format;
    request.first = info.first;
    request.last = info.last;
    request.width = info.width;
    request.height = info.height;
    request.rateNumerator = info.rateNumerator;
    request.rateDenominator = info.rateDenominator;
    QString error;
    if (!StartVelvetExport(request, &error))
        sheet->SetExportStatus(error, true);
}

bool EditorWindow::StartVelvetExport(const VelvetExportRequest& request, QString* error) {
    if (velvetExport_) {
        if (error)
            *error = QStringLiteral("已有导出在运行。");
        return false;
    }
    if (request.destination.empty()) {
        if (error)
            *error = ExportReason("export-destination-required");
        return false;
    }
    if (session_.Playing())
        session_.Pause();
    auto task = std::make_unique<ExportTask>();
    task->format = std::clamp(request.format, 0, 1);
    task->audio = task->format != 0 && session_.Document().wave.enabled;
    task->settings.first = request.first;
    task->settings.last = std::max(request.first, request.last);
    task->settings.width = std::max(1u, request.width);
    task->settings.height = std::max(1u, request.height);
    task->settings.rateNumerator = std::max(1u, request.rateNumerator);
    task->settings.rateDenominator = std::max(1u, request.rateDenominator);
    task->settings.alpha =
        task->format == 0 ? render::ExportAlpha::Straight : render::ExportAlpha::Opaque;
    render::ExportTimeline timeline;
    std::string reason;
    if (!render::MakeExportTimeline(task->settings, timeline, reason)) {
        if (error)
            *error = ExportReason(reason);
        return false;
    }
    task->snapshot = render::CaptureExport(session_);
    task->snapshot.sharedToons = Path(QCoreApplication::applicationDirPath()) / "data";
    task->backend = viewport_ ? viewport_->Options() : rhi::BackendOptions{};
    task->backend.surface.reset();
    task->builtins = assets_;
    task->destination = request.destination;

    velvetExportOk_ = false;
    velvetExportStatus_ = QStringLiteral("导出中 · 0 / %1").arg(timeline.frames);
    velvetExport_ = std::move(task);
    if (velvet_) {
        velvet_->Render()->SetDestination(Path(request.destination));
        velvet_->Render()->SetExportStatus(velvetExportStatus_, false);
        velvet_->Render()->SetExportRunning(true);
        velvet_->Render()->SetExportProgress(0, timeline.frames);
    }
    velvetExport_->start();
    if (!velvetExportTimer_) {
        velvetExportTimer_ = new QTimer(this);
        velvetExportTimer_->setInterval(60);
        connect(velvetExportTimer_, &QTimer::timeout, this, [this] { PollVelvetExport(); });
    }
    velvetExportTimer_->start();
    return true;
}

void EditorWindow::PollVelvetExport() {
    if (!velvetExport_)
        return;
    auto* sheet = velvet_ ? velvet_->Render() : nullptr;
    const unsigned done = velvetExport_->completed.load();
    const unsigned total = velvetExport_->total.load();
    if (sheet) {
        sheet->SetExportProgress(done, total);
        if (velvetExport_->isRunning())
            sheet->SetExportStatus(QStringLiteral("导出中 · %1 / %2").arg(done).arg(total), false);
    }
    if (velvetExport_->isRunning())
        return;
    velvetExport_->wait();
    velvetExportOk_ = velvetExport_->success;
    velvetExportStatus_ = velvetExportOk_
                              ? QStringLiteral("已导出到 %1").arg(Path(velvetExport_->destination))
                              : ExportReason(velvetExport_->reason);
    if (sheet) {
        sheet->SetExportRunning(false);
        sheet->SetExportProgress(done, total);
        sheet->SetExportStatus(velvetExportStatus_, !velvetExportOk_);
    }
    if (velvetExportTimer_)
        velvetExportTimer_->stop();
    velvetExport_.reset();
}

void EditorWindow::CancelVelvetExport() {
    if (!velvetExport_)
        return;
    velvetExport_->cancel.store(true);
    if (velvet_)
        velvet_->Render()->SetExportStatus(QStringLiteral("正在取消…"), false);
}

bool EditorWindow::VelvetExportRunning() const {
    return velvetExport_ && velvetExport_->isRunning();
}

void EditorWindow::VelvetChooseExportDestination() {
    if (!velvet_)
        return;
    auto* sheet = velvet_->Render();
    const bool video = sheet->Format() == 1;
    const QString current = sheet->Destination();
    QString chosen;
    if (video)
        chosen = QFileDialog::getSaveFileName(this, QStringLiteral("选择导出文件"), current,
                                              QStringLiteral("MP4 (*.mp4)"));
    else
        chosen = QFileDialog::getExistingDirectory(this, QStringLiteral("选择输出位置"),
                                                   QFileInfo(current).absolutePath());
    if (chosen.isEmpty())
        return;
    if (!video) {
        QString leaf = QFileInfo(current).fileName();
        if (leaf.isEmpty())
            leaf = QStringLiteral("frames");
        chosen = QDir(chosen).filePath(leaf);
    }
    sheet->SetDestination(chosen);
}

} // namespace mikudancestudio::qt
