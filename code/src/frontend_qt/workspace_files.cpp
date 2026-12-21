#include "workspace_files.hpp"

#include <QDir>
#include <QFileInfo>
#include <algorithm>

namespace mikudancestudio::qt {
namespace {
void Collect(const QDir& dir, const QStringList& suffixes, int depth, int maxDepth, int maxEntries,
             int& seen, QStringList& files, bool& limited) {
    const auto entries = dir.entryInfoList(
        QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
    for (const QFileInfo& entry : entries) {
        if (limited)
            return;
        if (++seen > maxEntries) {
            limited = true;
            return;
        }
        const QString name = entry.fileName();
        if (entry.isSymLink())
            continue;
        if (entry.isDir()) {
            if (name.startsWith(QLatin1Char('.')) || depth >= maxDepth)
                continue;
            Collect(QDir(entry.absoluteFilePath()), suffixes, depth + 1, maxDepth, maxEntries, seen,
                    files, limited);
            continue;
        }
        if (!entry.isFile())
            continue;
        for (const QString& suffix : suffixes) {
            if (name.endsWith(suffix, Qt::CaseInsensitive)) {
                files.push_back(entry.absoluteFilePath());
                break;
            }
        }
    }
}
} // namespace

QStringList ListWorkspaceFiles(const QString& root, const QStringList& suffixes, int maxDepth,
                               int maxEntries, QString* error) {
    if (error)
        error->clear();
    QStringList files;
    const QFileInfo info(root);
    if (root.isEmpty() || !info.exists() || !info.isDir() || info.isSymLink()) {
        if (error)
            *error = QStringLiteral("workspace-missing");
        return files;
    }
    int seen = 0;
    bool limited = false;
    Collect(QDir(info.absoluteFilePath()), suffixes, 0, std::max(0, maxDepth),
            std::max(1, maxEntries), seen, files, limited);
    std::sort(files.begin(), files.end(), [](const QString& a, const QString& b) {
        const QFileInfo left(a), right(b);
        const auto lt = left.lastModified(), rt = right.lastModified();
        if (lt != rt)
            return lt > rt;
        return a < b;
    });
    if (limited && error)
        *error = QStringLiteral("workspace-entry-limit");
    return files;
}

bool RemoveWorkspaceTree(const QString& root, const QString& path) {
    const QString base = QDir(root).absolutePath();
    const QFileInfo target(path);
    if (root.isEmpty() || path.isEmpty() || !target.exists() || !target.isDir() ||
        target.isSymLink())
        return false;
    const QString absolute = QDir::cleanPath(target.absoluteFilePath());
    const QString prefix = base.endsWith(QLatin1Char('/')) ? base : base + QLatin1Char('/');
    if (!absolute.startsWith(prefix))
        return false;
    return QDir(absolute).removeRecursively();
}

} // namespace mikudancestudio::qt
