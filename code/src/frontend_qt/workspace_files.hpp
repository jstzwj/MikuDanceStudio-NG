#pragma once
#include <QString>
#include <QStringList>

namespace mikudancestudio::qt {

// W372 Android workspace helpers, platform-independent so they are testable
// off-device. They operate only on the app-private local workspace copied by
// the Java SAF importer; nothing here touches content:// URIs.

// Recursively list files under root whose names end with one of suffixes
// (case-insensitive, e.g. ".pmm"). Symbolic links and hidden directories are
// skipped. maxDepth 0 lists only the root's files. Results are absolute paths
// sorted by modification time (newest first), then path. When maxEntries is
// exceeded the list is truncated and error is set (non-null) to
// "workspace-entry-limit".
QStringList ListWorkspaceFiles(const QString& root, const QStringList& suffixes, int maxDepth = 4,
                               int maxEntries = 500, QString* error = nullptr);

// Remove a directory tree only when path is strictly inside root (no ".."
// escape, not root itself) and is not a symbolic link. Used to clean a failed
// import without ever touching the current workspace or files outside root.
bool RemoveWorkspaceTree(const QString& root, const QString& path);

} // namespace mikudancestudio::qt
