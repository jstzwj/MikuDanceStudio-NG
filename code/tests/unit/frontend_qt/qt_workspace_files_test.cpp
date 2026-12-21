// W372 Android workspace helpers: bounded recursive listing and safe cleanup.
// Runs off-device on the local filesystem.
#include "workspace_files.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QDateTime>

#include <iostream>

using namespace mikudancestudio::qt;

namespace {
int failures = 0;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

bool Write(const QString& path, qint64 seconds) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite))
        return false;
    file.write("fixture");
    const bool stamped =
        file.setFileTime(QDateTime::fromSecsSinceEpoch(seconds), QFileDevice::FileModificationTime);
    file.close();
    return stamped;
}
} // namespace

int main() {
    QTemporaryDir temp;
    CHECK(temp.isValid());
    const QString root = temp.path() + "/workspaces/workspace-test";
    CHECK(Write(root + "/a.pmm", 1000));
    CHECK(Write(root + "/sub/b.PMM", 3000));
    CHECK(Write(root + "/sub/deep/c.pmm", 2000));
    CHECK(Write(root + "/notes.txt", 4000));
    CHECK(Write(root + "/.hidden/x.pmm", 5000));

    // Depth 1: root files and one level of subdirectories; hidden dirs skipped;
    // case-insensitive suffix; newest first.
    QString error;
    QStringList files = ListWorkspaceFiles(root, {".pmm"}, 1, 500, &error);
    CHECK(error.isEmpty());
    CHECK(files.size() == 2);
    if (files.size() == 2) {
        CHECK(files[0].endsWith("/sub/b.PMM"));
        CHECK(files[1].endsWith("/a.pmm"));
    }

    // Depth 4 includes the nested project.
    files = ListWorkspaceFiles(root, {".pmm"}, 4, 500, &error);
    CHECK(error.isEmpty());
    CHECK(files.size() == 3);
    if (files.size() == 3)
        CHECK(files[1].endsWith("/sub/deep/c.pmm"));

    // Multiple suffixes (.pmd/.pmx) are case-insensitive and newest first; .pmm
    // / .txt files never leak into the model list.
    CHECK(Write(root + "/model.PMD", 1500));
    CHECK(Write(root + "/sub/model.pmx", 2500));
    files = ListWorkspaceFiles(root, {".pmd", ".pmx"}, 4, 500, &error);
    CHECK(error.isEmpty() && files.size() == 2);
    if (files.size() == 2) {
        CHECK(files[0].endsWith("/sub/model.pmx"));
        CHECK(files[1].endsWith("/model.PMD"));
    }

    // maxDepth 0 lists only the root's files; a null error pointer is accepted.
    files = ListWorkspaceFiles(root, {".pmm"}, 0, 500, &error);
    CHECK(error.isEmpty() && files.size() == 1);
    if (files.size() == 1)
        CHECK(files[0].endsWith("/a.pmm"));
    files = ListWorkspaceFiles(root, {".pmm"}, 4, 2, nullptr);
    CHECK(files.size() <= 2);

    // Entry limit truncates and reports it instead of returning a partial list
    // silently.
    files = ListWorkspaceFiles(root, {".pmm"}, 4, 2, &error);
    CHECK(error == "workspace-entry-limit");
    CHECK(files.size() <= 2);

    // Missing root reports the reason and returns nothing.
    files = ListWorkspaceFiles(root + "/missing", {".pmm"}, 4, 500, &error);
    CHECK(files.isEmpty() && error == "workspace-missing");
    files = ListWorkspaceFiles({}, {".pmm"}, 4, 500, &error);
    CHECK(files.isEmpty() && error == "workspace-missing");

    // Safe cleanup: only paths strictly inside the workspace root.
    CHECK(!RemoveWorkspaceTree(root, root));
    CHECK(!RemoveWorkspaceTree(root, temp.path() + "/workspaces"));
    CHECK(QDir().mkpath(temp.path() + "/outside"));
    CHECK(!RemoveWorkspaceTree(root, temp.path() + "/outside"));
    CHECK(!RemoveWorkspaceTree(root, root + "/../../outside"));
    CHECK(!RemoveWorkspaceTree(root, root + "/a.pmm"));
    CHECK(RemoveWorkspaceTree(root, root + "/sub"));
    CHECK(!QFileInfo::exists(root + "/sub"));
    CHECK(QFileInfo::exists(root + "/a.pmm"));
    CHECK(!RemoveWorkspaceTree(root, root + "/missing"));

    // A trailing separator on the root still bounds the cleanup, and a refusal
    // never removes anything outside the root.
    CHECK(Write(root + "/sub2/d.pmm", 100));
    CHECK(!RemoveWorkspaceTree(root + "/", temp.path() + "/outside"));
    CHECK(QDir(temp.path() + "/outside").exists());
    CHECK(RemoveWorkspaceTree(root + "/", root + "/sub2"));
    CHECK(!QFileInfo::exists(root + "/sub2"));

    if (failures)
        return 1;
    std::cout << "qt_workspace_files PASS\n";
    return 0;
}
