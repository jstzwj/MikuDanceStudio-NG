#include "android_files.hpp"
#include "workspace_files.hpp"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJniEnvironment>
#include <QJniObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <qcoreapplication_platform.h>

namespace mikudancestudio::qt {
namespace {
constexpr jlong kMaxImportBytes = 2LL * 1024 * 1024 * 1024; // 2 GiB

bool CopyTree(const QString& source, const QString& destination, qint64& remaining, unsigned depth,
              QString& reason) {
    if (depth > 32 || !QDir().mkpath(destination)) {
        reason = QStringLiteral("Cannot create workspace directory");
        return false;
    }
    const auto entries = QDir(source).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot);
    for (const auto& entry : entries) {
        const auto target = destination + '/' + entry.fileName();
        if (entry.isSymLink()) {
            reason = QStringLiteral("Workspace imports cannot contain symbolic links");
            return false;
        }
        if (entry.isDir()) {
            if (!CopyTree(entry.filePath(), target, remaining, depth + 1, reason))
                return false;
        } else {
            QFile input(entry.filePath());
            QSaveFile output(target);
            if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) {
                reason = input.isOpen() ? output.errorString() : input.errorString();
                return false;
            }
            while (!input.atEnd()) {
                const auto chunk = input.read(1024 * 1024);
                remaining -= chunk.size();
                if (remaining < 0 || (chunk.isEmpty() && input.error() != QFile::NoError) ||
                    output.write(chunk) != chunk.size()) {
                    reason = QStringLiteral("Workspace read/write failed or import exceeds 2 GiB");
                    return false;
                }
            }
            if (!output.commit()) {
                reason = output.errorString();
                return false;
            }
        }
    }
    reason.clear();
    return true;
}

QString& LastWorkspaceStorage() {
    static QString last;
    return last;
}

QString& PickedTreeUri() {
    static QString uri;
    return uri;
}
QEventLoop*& PickerLoop() {
    static QEventLoop* loop = nullptr;
    return loop;
}
bool& PickerDone() {
    static bool done = false;
    return done;
}
void TreePicked(JNIEnv* env, jclass, jstring uri) {
    QString value;
    if (env && uri) {
        const char* utf = env->GetStringUTFChars(uri, nullptr);
        if (utf) {
            value = QString::fromUtf8(utf);
            env->ReleaseStringUTFChars(uri, utf);
        }
    }
    PickedTreeUri() = value;
    PickerDone() = true;
    if (auto* loop = PickerLoop())
        loop->quit();
}

QString ImportErrorText(const QString& code) {
    if (code == QStringLiteral("permission-denied"))
        return QStringLiteral("没有读取所选文件夹的权限（或授权已失效）。");
    if (code == QStringLiteral("not-a-tree"))
        return QStringLiteral("所选位置不是文件夹。");
    if (code == QStringLiteral("limit-exceeded"))
        return QStringLiteral("所选文件夹超过 2 GiB 上限，未导入。");
    if (code == QStringLiteral("depth-exceeded") || code == QStringLiteral("entry-limit-exceeded"))
        return QStringLiteral("所选文件夹的层级或文件数量过多，未导入。");
    if (code == QStringLiteral("unsafe-name"))
        return QStringLiteral("所选文件夹中存在不安全的文件名，未导入。");
    if (code == QStringLiteral("provider-unavailable") || code == QStringLiteral("read-failed"))
        return QStringLiteral("读取所选文件夹失败，未导入。");
    if (code == QStringLiteral("destination-unwritable"))
        return QStringLiteral("无法写入应用工作区。");
    return QStringLiteral("导入工作区失败（") + code + QStringLiteral("）。");
}

bool RegisterTreePicked() {
    static bool registered = false;
    if (registered)
        return true;
    QJniEnvironment env;
    const JNINativeMethod methods[] = {
        {"nativeTreePicked", "(Ljava/lang/String;)V", reinterpret_cast<void*>(TreePicked)}};
    if (!env.registerNativeMethods("org/qtproject/qt/android/AndroidWorkspaceImporter", methods, 1))
        return false;
    registered = true;
    return true;
}
} // namespace

QString PrepareAndroidAssets(QString& reason) {
    const auto destination =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/assets";
    qint64 remaining = 64 * 1024 * 1024;
    return CopyTree(":/android/assets", destination, remaining, 0, reason) ? destination
                                                                           : QString{};
}

QString AndroidWorkspaceRoot() {
    // Keep CPU-core paths inside the app's ordinary filesystem sandbox. Public
    // documents and external FUSE views remain provider inputs, never workspaces.
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/workspaces";
}

QString WorkspaceRoot() {
    return AndroidWorkspaceRoot();
}

QString LastWorkspaceDirectory() {
    if (!LastWorkspaceStorage().isEmpty() && QFileInfo(LastWorkspaceStorage()).isDir())
        return LastWorkspaceStorage();
    // After a restart the in-memory last workspace is gone. Open the picker in
    // the most recently modified imported workspace instead of the bare root,
    // so the user lands where the .pmm files are (CTO W372 "recent workspace").
    const QFileInfoList imported =
        QDir(AndroidWorkspaceRoot())
            .entryInfoList({QStringLiteral("workspace-*")}, QDir::Dirs | QDir::NoDotAndDotDot,
                           QDir::Time);
    for (const QFileInfo& entry : imported) {
        if (entry.isDir() && !entry.isSymLink())
            return entry.absoluteFilePath();
    }
    return {};
}

QString ImportAndroidWorkspaceFolder(QWidget* parent, QString& reason) {
    Q_UNUSED(parent);
    reason.clear();
    if (!RegisterTreePicked()) {
        reason = QStringLiteral("无法注册系统文件夹选择器。");
        return {};
    }
    const QString root = AndroidWorkspaceRoot();
    if (!QDir().mkpath(root)) {
        reason = QStringLiteral("无法创建应用工作区目录。");
        return {};
    }
    // 1. System SAF directory picker (ACTION_OPEN_DOCUMENT_TREE) through the
    //    Java helper; the result arrives in TreePicked().
    PickedTreeUri().clear();
    PickerDone() = false;
    const auto context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid()) {
        reason = QStringLiteral("无法取得 Android 上下文。");
        return {};
    }
    QEventLoop loop;
    PickerLoop() = &loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(300000);
    QJniObject::callStaticMethod<void>("org/qtproject/qt/android/AndroidWorkspaceImporter",
                                       "pickTree", "(Landroid/app/Activity;)V", context.object());
    if (!PickerDone())
        loop.exec();
    PickerLoop() = nullptr;
    const QString treeUri = PickedTreeUri();
    if (treeUri.isEmpty()) {
        reason.clear(); // cancelled (or picker timeout): not an error
        return {};
    }
    // 2. Java copies the whole tree into a temporary directory; Qt file APIs
    //    only ever touch the app-private local result.
    QTemporaryDir temporary(root + "/.import-XXXXXX");
    if (!temporary.isValid()) {
        reason = QStringLiteral("无法创建导入临时目录。");
        return {};
    }
    temporary.setAutoRemove(false);
    const QString tempPath = temporary.path();
    const QJniObject jUri = QJniObject::fromString(treeUri);
    const QJniObject jTmp = QJniObject::fromString(tempPath);
    const QJniObject imported = QJniObject::callStaticObjectMethod(
        "org/qtproject/qt/android/AndroidWorkspaceImporter", "importTree",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;J)Ljava/lang/String;",
        context.object(), jUri.object(), jTmp.object(), kMaxImportBytes);
    const QString code = imported.isValid() ? imported.toString() : QStringLiteral("read-failed");
    if (!code.isEmpty()) {
        QDir(tempPath).removeRecursively();
        reason = ImportErrorText(code);
        return {};
    }
    // 3. Atomic publish: the temporary name becomes workspace-<random> only
    //    after the complete copy succeeded.
    const QString leaf = QFileInfo(tempPath).fileName(); // ".import-abc123"
    QString finalName = QStringLiteral("workspace-") + leaf.mid(QStringLiteral(".import-").size());
    QString finalPath = root + "/" + finalName;
    for (int suffix = 2; QFileInfo::exists(finalPath); ++suffix)
        finalPath = root + "/" + finalName + "-" + QString::number(suffix);
    if (!QDir().rename(tempPath, finalPath)) {
        QDir(tempPath).removeRecursively();
        reason = QStringLiteral("无法保存导入的工作区。");
        return {};
    }
    // Remember the directory for the next file picker; never store the external
    // SAF URI (the read grant ends with this copy).
    LastWorkspaceStorage() = finalPath;
    return finalPath;
}

bool ImportAndroidWorkspaceFolder(QWidget* parent, QString& workspacePath, QString& reason) {
    workspacePath = ImportAndroidWorkspaceFolder(parent, reason);
    return !workspacePath.isEmpty();
}

bool ImportAndroidWorkspace(QWidget* parent, QString& reason) {
    const QString imported = ImportAndroidWorkspaceFolder(parent, reason);
    if (imported.isEmpty())
        return reason.isEmpty(); // cancel is not an error
    QDir::setCurrent(imported);
    return true;
}

QStringList WorkspaceProjects(const QString& workspace, QString& reason) {
    const QString root = workspace.isEmpty() ? AndroidWorkspaceRoot() : workspace;
    return ListWorkspaceFiles(root, {QStringLiteral(".pmm")}, 4, 500, &reason);
}

QStringList WorkspaceModels(const QString& workspace, QString& reason) {
    const QString root = workspace.isEmpty() ? AndroidWorkspaceRoot() : workspace;
    return ListWorkspaceFiles(root, {QStringLiteral(".pmd"), QStringLiteral(".pmx")}, 4, 500,
                              &reason);
}

} // namespace mikudancestudio::qt
