#include "editor_window.hpp"
#include "export.hpp"
#include "numeric_dialog.hpp"
#include "english_name_dialog.hpp"
#include "model_physics_dialog.hpp"
#include "velvet/velvet_widgets.hpp"
#include "mikudancestudio/file_drop.hpp"
#include <filesystem>
#include <system_error>
#include <QApplication>
#include <QAbstractButton>
#include <QCompleter>
#include <QLineEdit>
#include <QCloseEvent>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QScopeGuard>
#include <QLayout>
#include <QImage>
#include <QMessageBox>
#include <QStandardPaths>
#include <QSaveFile>
#include <cmath>
#include <fstream>
#ifdef __ANDROID__
#include "after_dark_project_file_dialog.hpp"
#include "android_files.hpp"
#include "workspace_files.hpp"
#endif

namespace mikudancestudio::qt {
using namespace editor;
using namespace panel;
namespace {
bool AtomicSave(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes,
                std::string& error) {
    QSaveFile file(Path(path));
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(reinterpret_cast<const char*>(bytes.data()), qint64(bytes.size())) !=
            qint64(bytes.size()) ||
        !file.commit()) {
        error = file.errorString().toStdString();
        return false;
    }
    return true;
}

QString OpenDisplayName(const std::filesystem::path& path) {
    const QFileInfo info(Path(path));
    const QString name = info.fileName();
    return name.isEmpty() ? Path(path) : name;
}

OpenProjectResult MakeOpenFailure(const std::filesystem::path& path, OpenFailure error,
                                  const char* category, const QString& reasonText,
                                  const QString& detail, const QString& reason, int slot) {
    OpenProjectResult result;
    result.ok = false;
    result.error = error;
    result.path = Path(path);
    result.fileName = OpenDisplayName(path);
    result.category = QString::fromLatin1(category);
    result.reason = reason;
    result.reasonText = reasonText;
    result.message = QStringLiteral("无法打开工程：") + reasonText;
    result.detail = detail;
    result.slot = slot;
    return result;
}

QString ShortOpenFailureCategory(const QString& reason) {
    const QString lower = reason.toLower();
    if (lower.contains(QStringLiteral("model")))
        return QStringLiteral("模型资源解析失败");
    if (lower.contains(QStringLiteral("accessory")))
        return QStringLiteral("附件资源解析失败");
    if (lower.contains(QStringLiteral("effect")))
        return QStringLiteral("效果配置读取失败");
    if (lower.contains(QStringLiteral("wave")) || lower.contains(QStringLiteral("audio")))
        return QStringLiteral("音频读取失败");
    if (lower.contains(QStringLiteral("video")))
        return QStringLiteral("背景视频读取失败");
    if (lower.contains(QStringLiteral("picture")))
        return QStringLiteral("背景图片读取失败");
    return QStringLiteral("底层读取失败");
}
}

// W-29: reason mapping for Velvet's After-Dark error modal. Classic Open()
// keeps the raw EditorSession reason in Result(), so nothing here changes the
// classic shell's dialogs.
OpenProjectResult MapOpenProjectFailure(const std::filesystem::path& path,
                                        const std::string& reason) {
    const QString raw = QString::fromStdString(reason);
    const QString name = OpenDisplayName(path);
    const QString modelPrefix = QStringLiteral("model-resource-resolution-failed:");
    const QString accessoryPrefix = QStringLiteral("accessory-resource-resolution-failed:");
    const QString accessoryLoadPrefix = QStringLiteral("accessory-load-failed:");
    if (raw == QStringLiteral("scene-open-or-resource-resolution-failed")) {
        return MakeOpenFailure(
            path, OpenFailure::InvalidProject, "invalid-project",
            QStringLiteral("%1 已损坏、不是有效的 PMM 工程，或无法读取。").arg(name), raw, raw, -1);
    }
    if (raw.startsWith(modelPrefix)) {
        const QString rest = raw.mid(modelPrefix.size());
        const int separator = rest.indexOf(QLatin1Char(':'));
        int slot = -1;
        if (separator > 0) {
            bool parsed = false;
            const int value = rest.left(separator).toInt(&parsed);
            if (parsed)
                slot = value;
        }
        const QString resource = separator >= 0 ? rest.mid(separator + 1) : rest;
        const QString text =
            slot >= 0
                ? QStringLiteral("缺少模型资源 %1（槽位 %2）。请将模型放回工程引用的位置后重试。")
                      .arg(resource)
                      .arg(slot)
                : QStringLiteral("缺少模型资源 %1。请将模型放回工程引用的位置后重试。")
                      .arg(resource);
        return MakeOpenFailure(path, OpenFailure::MissingModel, "missing-model", text, resource,
                               raw, slot);
    }
    if (raw.startsWith(accessoryPrefix)) {
        const QString rest = raw.mid(accessoryPrefix.size());
        bool parsed = false;
        const int slot = rest.toInt(&parsed);
        const QString text = parsed ? QStringLiteral("缺少附件资源（槽位 %1）。").arg(slot)
                                    : QStringLiteral("缺少附件资源。");
        return MakeOpenFailure(path, OpenFailure::MissingAccessory, "missing-accessory", text, {},
                               raw, parsed ? slot : -1);
    }
    if (raw.startsWith(accessoryLoadPrefix)) {
        const QString rest = raw.mid(accessoryLoadPrefix.size());
        const int first = rest.indexOf(QLatin1Char(':'));
        bool parsed = false;
        const int slot = first > 0 ? rest.left(first).toInt(&parsed) : -1;
        const QString tail = first >= 0 ? rest.mid(first + 1) : rest;
        const int last = tail.lastIndexOf(QLatin1Char(':'));
        const QString resource = last >= 0 ? tail.left(last) : tail;
        const QString text = resource.isEmpty()
                                 ? QStringLiteral("附件读取或解析失败。")
                                 : QStringLiteral("附件 %1 读取或解析失败。").arg(resource);
        return MakeOpenFailure(path, OpenFailure::AccessoryLoadFailed, "accessory-load-failed",
                               text, resource, raw, parsed ? slot : -1);
    }
    if (raw == QStringLiteral("invalid-wave-path") || raw == QStringLiteral("invalid-video-path") ||
        raw == QStringLiteral("invalid-picture-path")) {
        return MakeOpenFailure(path, OpenFailure::InvalidMediaPath, "invalid-media-path",
                               QStringLiteral("工程中的音频/背景视频/背景图片路径无效或已损坏。"),
                               raw, raw, -1);
    }
    if (raw == QStringLiteral("picture-file-read-failed") ||
        raw == QStringLiteral("picture-decode-failed")) {
        return MakeOpenFailure(path, OpenFailure::PictureFailed, "picture-failed",
                               QStringLiteral("背景图片无法读取或解码。"), raw, raw, -1);
    }
    return MakeOpenFailure(
        path, OpenFailure::Other, "open-failed",
        QStringLiteral("工程读取失败（%1）。当前工程未改变。").arg(ShortOpenFailureCategory(raw)),
        raw, raw, -1);
}

void EditorWindow::StopPlaybackForProjectOpen() {
    session_.Pause(false);
    audio_.Stop();
    // W317: drop viewport touch/drag/box state bound to the old project before
    // the runtime is replaced; otherwise a release after the switch could act
    // on the new project with the old slot/bone indices.
    if (viewport_)
        viewport_->CancelInput();
    // Clear the Velvet frame-preview timing window so the next project does not
    // inherit the previous project's FPS / 1% low samples.
    velvetFrameIndex_ = 0;
    velvetFrameCount_ = 0;
    velvetLastStatsMs_ = 0;
    velvetLastSubmissions_ = 0;
    lastPresentNs_ = 0;
    if (velvetStatsClock_.isValid())
        velvetStatsClock_.restart();
    // Reflect the stopped playback in the play button / timeline even when the
    // following open fails and the current project is kept.
    Refresh();
}

void EditorWindow::CompleteProjectOpen(const std::filesystem::path& path) {
    mediaInterrupted_ = false;
    recentProject_ = Path(path);
    firstRunSeen_ = true;
    SaveSettings();
    // W317: the old project's model-rect overlay must not survive when the new
    // project selects the same slot number (0 is the common case); force
    // Refresh() to recompute it from the new project's selection/pose.
    velvetModelRectSlot_ = 254;
    Refresh();
    if (velvet_) {
        velvet_->Render()->ResetExportEdits();
        // The export destination derived from the previous project must not
        // carry over; clear it so UpdateVelvetRenderSheet() derives one from the
        // new path. A running export is refused by OpenProjectStructured().
        velvet_->Render()->SetDestination(QString());
        UpdateVelvetRenderSheet();
        velvet_->ShowStage();
    }
}

OpenProjectResult EditorWindow::OpenProjectStructured(const std::filesystem::path& path) {
    if (path.empty()) {
        const OpenProjectResult result =
            MakeOpenFailure(path, OpenFailure::InvalidProject, "invalid-project",
                            QStringLiteral("未选择工程文件。当前工程未改变。"), {}, {}, -1);
        lastError_ = result.message;
        return result;
    }
    // W317: a Velvet export is a background snapshot job bound to the current
    // project. Refuse the switch while it is active so its destination/status
    // cannot be shown on, or reused by, the next project.
    if (velvetExport_) {
        const OpenProjectResult result = MakeOpenFailure(
            path, OpenFailure::Other, "export-running",
            QStringLiteral(
                "正在导出当前工程，请等待导出完成或取消导出后再打开其他工程。当前工程未改变。"),
            {}, {}, -1);
        lastError_ = result.message;
        return result;
    }
    // The user already confirmed the switch (unsaved prompt/file choice) before
    // this call. Stop playback/audio/preview and drop old input state now, before
    // any precheck or EditorSession::Open; a failed open leaves playback stopped
    // and never restores it.
    StopPlaybackForProjectOpen();
    const QFileInfo info(Path(path));
    if (!info.exists()) {
        const OpenProjectResult result = MakeOpenFailure(
            path, OpenFailure::NotFound, "not-found",
            QStringLiteral("找不到文件 %1，请确认文件未被移动或删除。").arg(OpenDisplayName(path)),
            {}, {}, -1);
        lastError_ = result.message;
        return result;
    }
    if (!info.isFile()) {
        const OpenProjectResult result =
            MakeOpenFailure(path, OpenFailure::InvalidProject, "invalid-project",
                            QStringLiteral("%1 已损坏、不是有效的 PMM 工程，或无法读取。")
                                .arg(OpenDisplayName(path)),
                            {}, {}, -1);
        lastError_ = result.message;
        return result;
    }
    if (!info.isReadable()) {
        const OpenProjectResult result = MakeOpenFailure(
            path, OpenFailure::NoPermission, "no-permission",
            QStringLiteral("没有权限读取 %1。").arg(OpenDisplayName(path)), {}, {}, -1);
        lastError_ = result.message;
        return result;
    }
    std::string reason;
    if (!session_.Open(path, reason)) {
        const OpenProjectResult result = MapOpenProjectFailure(path, reason);
        lastError_ = result.message;
        return result;
    }
    CompleteProjectOpen(path);
    lastError_.clear();
    OpenProjectResult result;
    result.ok = true;
    result.error = OpenFailure::None;
    result.path = Path(path);
    result.fileName = OpenDisplayName(path);
    return result;
}

QString EditorWindow::ImportAndroidWorkspaceFolder(QString* error) {
    if (error)
        error->clear();
#ifdef __ANDROID__
    QString workspacePath;
    QString reason;
    if (!::mikudancestudio::qt::ImportAndroidWorkspaceFolder(this, workspacePath, reason)) {
        if (error)
            *error = reason;
        return {};
    }
    Refresh();
    return workspacePath;
#else
    if (error)
        *error = QStringLiteral("仅 Android 支持导入工作区文件夹。");
    return {};
#endif
}

QStringList EditorWindow::WorkspaceProjects() const {
#ifdef __ANDROID__
    QString reason;
    return ::mikudancestudio::qt::WorkspaceProjects(QString(), reason);
#else
    return {};
#endif
}

QStringList EditorWindow::WorkspaceModels() const {
#ifdef __ANDROID__
    QString reason;
    return ::mikudancestudio::qt::WorkspaceModels(QString(), reason);
#else
    return {};
#endif
}

OpenProjectResult EditorWindow::OpenWorkspaceProject(const QString& path) {
    return OpenProjectStructured(Path(path));
}

bool EditorWindow::SaveForProjectOpen(QString* error) {
    if (error)
        error->clear();
    std::filesystem::path path = session_.Path();
    if (path.empty()) {
        // S3b: an unnamed project asks for a destination first; cancelling the
        // save dialog is not an error and must leave the project untouched.
        const QString chosen = VelvetChooseProjectFile(true, QStringLiteral("保存工程"),
                                                       QStringLiteral("MMD Project (*.pmm)"));
        if (chosen.isEmpty())
            return false;
        path = Path(chosen);
    }
    std::string reason;
    if (!session_.Save(path, AtomicSave, reason)) {
        if (error)
            *error = reason.empty() ? QStringLiteral("写入失败") : QString::fromStdString(reason);
        return false;
    }
    recentProject_ = Path(path);
    SaveSettings();
    Refresh();
    return true;
}

bool EditorWindow::Open(const std::filesystem::path& path) {
    std::string r;
    const bool ok = Result(session_.Open(path, r), r);
    if (ok)
        CompleteProjectOpen(path);
    return ok;
}
bool EditorWindow::Save(const std::filesystem::path& path) {
    std::string r;
    const bool ok = Result(session_.Save(path, AtomicSave, r), r);
    if (ok) {
        recentProject_ = Path(path);
        SaveSettings();
        Refresh();
    }
    return ok;
}
bool EditorWindow::ConfirmUnsaved() {
    if (!session_.Dirty() || testing_)
        return true;
    if (velvet_) {
        // U-3 (W290): Velvet prompts with its own After-Dark modal. The classic
        // shell keeps the system QMessageBox path below unchanged.
        velvet::AfterDarkModal modal(this);
        modal.SetTitle(QStringLiteral("未保存的更改"));
        modal.SetMessage(QStringLiteral("当前工程有未保存的更改。继续前可以先保存这部分修改。"));
        modal.SetActions({
            {QStringLiteral("保存并继续"), velvet::AfterDarkRole::Primary, true},
            {QStringLiteral("不保存，继续"), velvet::AfterDarkRole::Danger, false},
            {QStringLiteral("取消"), velvet::AfterDarkRole::Normal, false},
        });
        const int chosen = modal.ExecModal();
        if (chosen == 0) {
            FileAction(QStringLiteral("file.save"));
            return !session_.Dirty();
        }
        return chosen == 1;
    }
    const auto answer =
        QMessageBox::question(this, language_.Text("app.title"), language_.Text("dialog.unsaved"),
                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (answer == QMessageBox::Cancel)
        return false;
    if (answer == QMessageBox::Discard)
        return true;
    FileAction("file.save");
    return !session_.Dirty();
}
void EditorWindow::closeEvent(QCloseEvent* e) {
    bool confirmed;
    if (session_.EnhancedModelDirty() && !testing_) {
        if (velvet_) {
            // U-3 (W290): closing Velvet must not fall back to a system-light
            // QMessageBox; reuse the After-Dark modal. Cancel is the safe default.
            velvet::AfterDarkModal modal(this);
            modal.SetTitle(language_.Text("dialog.enhance.quit_title"));
            modal.SetMessage(language_.Text("dialog.enhance.quit"));
            modal.SetActions({
                {QStringLiteral("仍要关闭"), velvet::AfterDarkRole::Danger, false},
                {QStringLiteral("取消"), velvet::AfterDarkRole::Primary, true},
            });
            confirmed = modal.ExecModal() == 0;
        } else {
            QMessageBox dialog(QMessageBox::NoIcon, language_.Text("dialog.enhance.quit_title"),
                               language_.Text("dialog.enhance.quit"),
                               QMessageBox::Ok | QMessageBox::Cancel, this);
            dialog.setTextFormat(Qt::PlainText);
            dialog.setOption(QMessageBox::Option::DontUseNativeDialog);
            dialog.QDialog::setWindowTitle(language_.Text("dialog.enhance.quit_title"));
            dialog.setWindowFlag(Qt::WindowStaysOnTopHint);
            confirmed = dialog.exec() == QMessageBox::Ok;
        }
    } else if (velvet_ && !testing_ && session_.Dirty()) {
        // U-3 (W290): Velvet close-window unsaved prompt in After-Dark style
        // (save-and-close / discard / cancel), not the classic QMessageBox.
        velvet::AfterDarkModal modal(this);
        modal.SetTitle(QStringLiteral("未保存的更改"));
        modal.SetMessage(QStringLiteral("当前工程有未保存的更改。关闭前可以先保存这部分修改。"));
        modal.SetActions({
            {QStringLiteral("保存并关闭"), velvet::AfterDarkRole::Primary, true},
            {QStringLiteral("不保存，关闭"), velvet::AfterDarkRole::Danger, false},
            {QStringLiteral("取消"), velvet::AfterDarkRole::Normal, false},
        });
        const int chosen = modal.ExecModal();
        confirmed = chosen == 1;
        if (chosen == 0) {
            FileAction(QStringLiteral("file.save"));
            confirmed = !session_.Dirty();
        }
    } else
        confirmed = ConfirmUnsaved();
    if (confirmed) {
        if (velvet_ && velvet_->OverlaysTopLevel()) {
            // Promoted chrome / coach / HUD are parentless tool windows, and
            // the shell re-shows them from its window event filter while the
            // stage is active. Bring the shell back to the entry layer so they
            // are hidden and stay hidden when the main window hides; otherwise
            // QApplication keeps waiting for them and app.exec() never returns,
            // so the VelvetShell destructor (which owns them) never runs.
            velvet_->ShowEntry();
        }
        if (edgeDialog_)
            edgeDialog_->close();
        if (gravityDialog_)
            gravityDialog_->close();
        if (englishDialog_)
            englishDialog_->close();
        if (physicsDialog_)
            physicsDialog_->close();
        if (separate_)
            separate_->hide();
        e->accept();
    } else
        e->ignore();
}
QString EditorWindow::ChooseFile(FileKind kind, bool save, const QString& title,
                                 const QString& filter, const QString& suggestedName,
                                 bool confirmOverwrite) {
#ifdef __ANDROID__
    ++presentationPauses_;
    const auto resume = qScopeGuard([this] { --presentationPauses_; });
#endif
#ifdef __ANDROID__
    // W-489 / P0-14 (0.0.10 A): only the Android Velvet "打开工程" chooser uses
    // the After-Dark themed workspace dialog. Classic file dialogs, desktop
    // Velvet and save dialogs keep the paths below unchanged.
    if (!save && kind == FileKind::Project && velvet_) {
        for (;;) {
            AfterDarkProjectFileDialog dialog(this, AndroidWorkspaceRoot(),
                                              title.isEmpty() ? QStringLiteral("打开工程") : title);
            // W-530: keep the dialog's own topmost/frameless flags (set by
            // the helper); only maximize the window.
            dialog.setWindowState(Qt::WindowMaximized);
            const int result = dialog.exec();
            if (!dialog.ImportRequested()) {
                if (result != QDialog::Accepted)
                    return {};
                const QString chosen = dialog.SelectedPath();
                if (chosen.isEmpty())
                    return {};
                fileHistory_.Confirm(kind, chosen);
                return chosen;
            }
            // Run the existing SAF import only after this dialog has closed;
            // on success the import flow shows its own toast and reopens the
            // chooser itself (which returns the chosen path through W-29).
            const QString before = LastWorkspaceDirectory();
            VelvetImportWorkspace();
            if (LastWorkspaceDirectory() != before)
                return {};
            // SAF cancelled or the import failed: the user stays in the chooser
            // instead of being dropped back to the stage/entry.
        }
    }
#endif
    const auto initial = fileHistory_.Initial(kind, QCoreApplication::applicationDirPath());
    QFileDialog dialog(separate_ ? separate_ : this, title, initial, filter);
    dialog.setObjectName("editor.fileDialog");
    dialog.setProperty("mmdInitialDirectory", initial);
    dialog.setProperty("mmdFileKind", int(kind));
    dialog.setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
    dialog.setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
    dialog.setOption(QFileDialog::DontConfirmOverwrite, !confirmOverwrite);
    dialog.setOption(QFileDialog::DontUseNativeDialog, testing_);
#ifdef __ANDROID__
    // SAF folders are imported once with all dependencies. File operations then
    // use that local workspace, preserving the core's filesystem/path contract.
    dialog.setOption(QFileDialog::DontUseNativeDialog, true);
    // W372: prefer the most recent imported workspace. An empty workspace must
    // not open a blank file dialog for open-mode requests; the Velvet empty
    // state shows the import guide instead (the caller sees an empty result).
    const QString workspace =
        LastWorkspaceDirectory().isEmpty() ? AndroidWorkspaceRoot() : LastWorkspaceDirectory();
    if (!save) {
        QString listingError;
        const QStringList available =
            ListWorkspaceFiles(workspace, {QString()}, 4, 5000, &listingError);
        if (available.isEmpty())
            return {};
    } else if (!QDir().mkpath(workspace)) {
        return {};
    }
    dialog.setDirectory(workspace);
    dialog.setProperty("mmdInitialDirectory", workspace);
    // The desktop QFileDialog minimum can exceed a landscape phone's entire
    // available height, placing Open/Cancel below the navigation bar. Its file
    // views already scroll; let the outer layout fit the actual safe area.
    dialog.layout()->setSizeConstraint(QLayout::SetNoConstraint);
    dialog.setMinimumSize(280, 160);
    dialog.setWindowFlags(Qt::Window);
    dialog.setWindowState(Qt::WindowMaximized);
    // Touching Open/Cancel must not hide the keyboard on press, move the
    // button during adjustResize, and lose the release. Hardware Tab navigation
    // remains available; text focus survives until the dialog actually closes.
    for (auto* button : dialog.findChildren<QAbstractButton*>())
        button->setFocusPolicy(Qt::TabFocus);
    // QFileDialog's asynchronous filename completer opens a popup after an
    // IME commit. On Android it consumes the first outside touch on Open.
    // Keep completion inline so it cannot intercept the confirmation gesture.
    if (auto* edit = dialog.findChild<QLineEdit*>("fileNameEdit"))
        if (auto* completer = edit->completer())
            completer->setCompletionMode(QCompleter::InlineCompletion);
#endif
    if (save && filter.startsWith("Polygon Model files"))
        dialog.setDefaultSuffix("pmd");
    if (!suggestedName.isEmpty())
        dialog.selectFile(suggestedName);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return {};
    const auto path = dialog.selectedFiles().front();
    fileHistory_.Confirm(kind, path);
    return path;
}
void EditorWindow::FileAction(const QString& id, const QString& inputPath) {
    if (id == "file.example") {
        const auto path = assets_ / "examples/sphere_grid/01_sphere_grid.pmm";
        std::error_code error;
        if (!std::filesystem::exists(path, error)) {
            Result(false, "builtin-example-missing");
            return;
        }
        Open(path);
        Refresh();
        return;
    }
    if (id == "model.enhanced_save") {
        const auto resource = session_.Runtime().Resource(session_.Selected().model);
        if (!resource || resource->SourceKind() != format::ModelKind::Pmd || session_.Playing())
            return;
        const auto path =
            inputPath.isEmpty()
                ? ChooseFile(FileKind::Model, true, language_.Text("enhance.save_title"),
                             "Polygon Model files(*.pmd);;All Files(*.*)")
                : inputPath;
        if (!path.isEmpty()) {
            std::string reason;
            Result(session_.SaveEnhancedModel(session_.Selected().model, Path(path), AtomicSave,
                                              reason),
                   reason);
            Refresh();
        }
        return;
    }
    if (id == "file.lipsync") {
        const auto path = inputPath.isEmpty()
                              ? ChooseFile(FileKind::Vsq, false, language_.Text("dialog.vsq.title"),
                                           "vsq files(*.vsq)")
                              : inputPath;
        if (!path.isEmpty()) {
            LoadLipSync(path);
            Refresh();
        }
        return;
    }
    if (id == "view.screen_size") {
        ScreenSize();
        return;
    }
    if (id == "background.load") {
        const auto path =
            ChooseFile(FileKind::Background, false, language_.Text("background.load_title"),
                       language_.Text("background.image_filter"));
        if (path.isEmpty())
            return;
        std::string r;
        Result(session_.ImportPicture(Path(path), unsigned(viewport_->width()),
                                      unsigned(viewport_->height()), r),
               r);
        Refresh();
        return;
    }
    if (id == "background.show") {
        std::string r;
        // Native toggle is a no-op if no image has ever been loaded.
        if (session_.Document().picture.enabled || session_.Assets().picture)
            Result(session_.ShowPicture(!session_.Document().picture.enabled, r), r);
        Refresh();
        return;
    }
    if (id == "background.video_load") {
        const auto path = inputPath.isEmpty()
                              ? ChooseFile(FileKind::Background, false,
                                           language_.Text("background.video_load_title"),
                                           language_.Text("background.video_filter"))
                              : inputPath;
        if (path.isEmpty())
            return;
        VideoDecoder decoder;
        std::string reason;
        media::VideoFrame first;
        const bool opened = decoder.Open(Path(path), reason) &&
                            decoder.ReadScene(session_.CursorSeconds(), true, first, {}, reason);
        Result(opened &&
                   session_.ImportVideo(
                       Path(path), decoder.Info().width, decoder.Info().height,
                       unsigned(qRound(viewport_->width() * viewport_->devicePixelRatio())),
                       unsigned(qRound(viewport_->height() * viewport_->devicePixelRatio())),
                       reason) &&
                   session_.PublishVideo(session_.RequestVideo(), first, reason),
               reason);
        Refresh();
        return;
    }
    if (id == "background.video_show") {
        std::string reason;
        if (session_.Document().avi.enabled || !session_.Assets().videoPath.empty())
            Result(session_.ShowVideo(!session_.Document().avi.enabled, reason), reason);
        Refresh();
        return;
    }
    if (id == "background.black" || id.startsWith("background.capture.")) {
        std::string r;
        Result(session_.Edit(
                   "background",
                   [&](auto& d, auto&) {
                       if (id == "background.black")
                           d.appearance.blackBackground = !d.appearance.blackBackground;
                       else
                           d.view.captureMode = std::uint32_t(id.section('.', -1).toUInt());
                       return true;
                   },
                   r),
               r);
        Refresh();
        return;
    }
    if (id == "file.new") {
        if (ConfirmUnsaved()) {
            std::string r;
            if (Result(session_.New(r), r))
                mediaInterrupted_ = false;
            Refresh();
        }
        return;
    }
    if (id == "file.exit") {
        close();
        return;
    }
    if (id == "edit.numeric") {
        Numeric();
        return;
    }
    if (id == "file.open") {
        if (!ConfirmUnsaved())
            return;
        auto p = ChooseFile(FileKind::Project, false, language_.Text(id), "MMD Project (*.pmm)");
        if (!p.isEmpty())
            Open(Path(p));
        return;
    }
    if (id == "file.save" || id == "file.save_as") {
        auto p = session_.Path();
        if (p.empty() || id == "file.save_as")
            p = Path(
                ChooseFile(FileKind::Project, true, language_.Text(id), "MMD Project (*.pmm)"));
        if (!p.empty())
            Save(p);
        return;
    }
    if (id == "file.wave") {
        const auto path = ChooseFile(FileKind::Wave, false, language_.Text(id), "WAV (*.wav)");
        if (path.isEmpty())
            return;
        std::string r;
        Result(session_.ImportWave(Path(path), r), r);
        Refresh();
        return;
    }
    if (id == "file.sequence" || id == "file.video") {
        Export(id == "file.video");
        return;
    }
    if (id == "file.image") {
        auto path = ChooseFile(FileKind::Project, true, language_.Text(id), "PNG (*.png)");
        if (path.isEmpty())
            return;
        QImage image;
        std::string r;
        if (session_.Document().view.captureMode == 3 && !session_.Assets().videoPath.empty()) {
            session_.RefreshVideo();
            const auto request = session_.RequestVideo();
            VideoDecoder decoder;
            media::VideoFrame frame;
            if (!Result(
                    decoder.Open(request.path, r) &&
                        decoder.ReadScene(request.seconds, request.nativeThirtyHz, frame, {}, r) &&
                        session_.PublishVideo(request, frame, r),
                    r))
                return;
        }
        const auto& settings = session_.Document().envelope.settings;
        if (Result(RenderImage(session_.Runtime(), session_.Assets(), assets_, viewport_->Options(),
                               settings.renderWidth, settings.renderHeight, image, r,
                               session_.DisplayOptions(), session_.Effects(), session_.Path(),
                               session_.Selected().model),
                   r)) {
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit())
                Result(false, file.errorString().toStdString());
        }
        return;
    }
    const bool pose = id.startsWith("file.pose_"), motion = id.startsWith("file.motion_");
    if (pose || motion) {
        const bool save = id.endsWith("save");
        const auto filter = pose ? "MMD Pose (*.vpd)" : "MMD Motion (*.vmd)";
        const auto path = inputPath.isEmpty() ? ChooseFile(pose ? FileKind::Pose : FileKind::Motion,
                                                           save, language_.Text(id), filter)
                                              : inputPath;
        if (path.isEmpty())
            return;
        std::string r;
        // The portable disk parsers accept FILE*. QFile supplies a native open
        // descriptor, keeping Unicode filename policy in this frontend.
        QFile file(path);
        if (!save && !file.open(QIODevice::ReadOnly)) {
            Result(false, file.errorString().toStdString());
            return;
        }
        // Parse/serialize in a temporary anonymous stream: no locale path API.
        auto* stream = std::tmpfile();
        if (!stream) {
            Result(false, "temporary-stream-failed");
            return;
        }
        bool ok = false;
        if (!save) {
            const auto bytes = file.readAll();
            std::fwrite(bytes.data(), 1, std::size_t(bytes.size()), stream);
            std::rewind(stream);
        }
        if (pose) {
            format::VpdDocument d;
            ok = save ? (session_.ExportPose(session_.Selected().model, d, r) &&
                         format::WriteVpd(stream, d))
                      : (format::ReadVpd(stream, d) &&
                         session_.ImportPose(d, session_.Selected().model, r));
        } else {
            format::VmdDocument d;
            ok = save ? (session_.ExportMotion(session_.Selected().model, d, r) &&
                         format::WriteVmd(stream, d))
                      : (format::ReadVmd(stream, d) &&
                         session_.ImportMotion(d, session_.Selected().model, r));
        }
        if (save && ok) {
            std::rewind(stream);
            std::vector<std::uint8_t> bytes;
            char buffer[4096];
            std::size_t n;
            while ((n = std::fread(buffer, 1, sizeof(buffer), stream)))
                bytes.insert(bytes.end(), buffer, buffer + n);
            file.close();
            ok = AtomicSave(Path(path), bytes, r);
        }
        std::fclose(stream);
        Result(ok, r.empty() ? "motion-or-pose-file-invalid" : r);
        Refresh();
    }
}
void EditorWindow::DropFiles(const QList<QUrl>& urls) {
    for (const auto& url : urls) {
        if (!url.isLocalFile())
            continue;
        auto path = url.toLocalFile();
        // Preserve DragQueryFileW's UTF-16 truncation, including classification
        // of path components before the filename. QFile receives the same path.
        path.truncate(int(editor::DroppedFilePath(path.toStdU16String()).size()));
        const auto kind = editor::ClassifyDroppedFile(path.toStdU16String());
        if (kind == DroppedFileKind::Unknown)
            continue;
        if (kind == DroppedFileKind::Project && session_.Dirty()) {
            QMessageBox dialog(QMessageBox::NoIcon, language_.Text("drop.project_title"),
                               language_.Text("drop.unsaved"),
                               QMessageBox::Ok | QMessageBox::Cancel, separate_ ? separate_ : this);
            dialog.setObjectName("mmd.dropUnsaved");
            if (dialog.exec() != QMessageBox::Ok)
                break;
        }
        if ((kind == DroppedFileKind::Pose || kind == DroppedFileKind::Vocaloid ||
             kind == DroppedFileKind::Kinect) &&
            session_.Selected().model == 255) {
            Result(false, language_.Text("drop.select_model").toStdString());
            continue;
        }
        idleRenderState_ = 1;
        const auto remember = [&](FileKind type) { fileHistory_.Confirm(type, path); };
        std::string reason;
        switch (kind) {
        case DroppedFileKind::Project:
            remember(FileKind::Project);
            Open(Path(path));
            break;
        case DroppedFileKind::Model:
            remember(FileKind::Model);
            Result(session_.ImportModel(Path(path), reason), reason);
            break;
        case DroppedFileKind::Accessory:
            remember(FileKind::Accessory);
            Result(session_.ImportAccessory(Path(path), reason), reason);
            break;
        case DroppedFileKind::Pose:
        case DroppedFileKind::Motion:
            remember(kind == DroppedFileKind::Pose ? FileKind::Pose : FileKind::Motion);
            FileAction(kind == DroppedFileKind::Pose ? "file.pose_open" : "file.motion_open", path);
            break;
        case DroppedFileKind::Wave:
            remember(FileKind::Wave);
            Result(session_.ImportWave(Path(path), reason), reason);
            break;
        case DroppedFileKind::Video:
            remember(FileKind::Background);
            FileAction("background.video_load", path);
            break;
        case DroppedFileKind::Vocaloid:
            LoadLipSync(path);
            break;
        case DroppedFileKind::Bitmap:
        case DroppedFileKind::Jpeg:
            if (kind == DroppedFileKind::Bitmap)
                remember(FileKind::Background);
            Result(session_.ImportPicture(Path(path), unsigned(viewport_->width()),
                                          unsigned(viewport_->height()), reason),
                   reason);
            break;
        default:
            // Classified native media/hardware commands retain their explicit
            // unsupported status until their corresponding stage is implemented.
            Result(false, language_.Text("menu.unavailable").toStdString());
            break;
        }
        Refresh();
    }
}
void EditorWindow::LoadLipSync(const QString& path) {
    std::string reason;
    unsigned failed = 0;
    if (session_.ImportVsq(Path(path), reason, &failed)) {
        lastError_.clear();
        KeyOverflow(failed, 20000, true);
        return;
    }
    QString message;
    if (reason.compare(0, 12, "vsq-missing-") == 0) {
        const auto vowel = reason.back();
        const auto kana = vowel == 'a'   ? 0x3042
                          : vowel == 'i' ? 0x3044
                          : vowel == 'u' ? 0x3046
                                         : 0x304a;
        message = language_.Text("dialog.vsq.missing")
                      .arg(language_.EnglishLayout() ? QChar(vowel) : QChar(ushort(kana)));
    } else
        message = language_.Text(reason == "vsq-sysex-unsupported" ? "dialog.vsq.sysex"
                                 : reason == "vsq-open-error"      ? "dialog.vsq.open"
                                                                   : "dialog.vsq.analysis");
    lastError_ = message;
    if (!testing_) {
        const auto title = language_.Text(reason.compare(0, 12, "vsq-missing-") == 0
                                              ? "dialog.vsq.missing_title"
                                              : "dialog.vsq.analysis_title");
        QMessageBox dialog(QMessageBox::NoIcon, title, message, QMessageBox::Ok, this);
        dialog.setOption(QMessageBox::Option::DontUseNativeDialog);
        dialog.QDialog::setWindowTitle(title);
        const bool running = timer_.isActive();
        timer_.stop();
        dialog.exec();
        clock_.restart();
        if (running)
            timer_.start();
    }
}

}
