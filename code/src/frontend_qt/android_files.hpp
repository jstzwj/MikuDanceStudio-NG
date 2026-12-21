#pragma once
#include <QString>
#include <QStringList>

class QWidget;

namespace mikudancestudio::qt {
QString PrepareAndroidAssets(QString& reason);
QString AndroidWorkspaceRoot();
// CTO W372 name for the private workspace root (same value as AndroidWorkspaceRoot).
QString WorkspaceRoot();
// Classic shell entry ("Import workspace folder…"): SAF tree import into the
// private workspace; kept for compatibility. On success the process current
// directory moves to the imported workspace (the historical behavior).
bool ImportAndroidWorkspace(QWidget* parent, QString& reason);

// W372 (CTO): SAF directory-tree picker + Java DocumentsContract/ContentResolver
// copy into the app-private workspace. Returns the imported workspace directory,
// or an empty string when cancelled (reason empty) or failed (reason is a
// human-readable message). Never reads content:// URIs with Qt file APIs.
QString ImportAndroidWorkspaceFolder(QWidget* parent, QString& reason);
// CTO W372 signature: workspacePath is cleared on cancel/failure and receives
// the imported workspace directory on success. Returns true on success; a
// cancelled picker returns false with an empty reason (not an error).
bool ImportAndroidWorkspaceFolder(QWidget* parent, QString& workspacePath, QString& reason);
// .pmm files inside a workspace directory (default: the workspace root), newest
// first, bounded depth/entries; reason is set on failure (e.g. empty workspace).
QStringList WorkspaceProjects(const QString& workspace, QString& reason);
// .pmd/.pmx files inside a workspace directory.
QStringList WorkspaceModels(const QString& workspace, QString& reason);
// The most recently imported workspace directory (empty before any import).
QString LastWorkspaceDirectory();
} // namespace mikudancestudio::qt
