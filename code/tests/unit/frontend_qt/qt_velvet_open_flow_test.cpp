// W-429: Velvet W-29 open flow (unsaved three-way, S3b save-as cancel/failure,
// After-Dark error modal choose-another / retry / cancel, reentry guard) and
// AUD-06 remember-choice persistence. The real After-Dark modal and file
// chooser are replaced by injected responders; production never sets them.
#include "editor_window.hpp"
#include "editor_settings.hpp"
#include "velvet/velvet_widgets.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QTemporaryDir>

#include <iostream>
#include <optional>
#include <string>
#include <vector>

using namespace mikudancestudio;

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    CHECK(QGuiApplication::platformName() == "offscreen" && argc == 3);
    const auto root = std::filesystem::absolute(argv[1]);
    const auto assets = std::filesystem::absolute(argv[2]);
    std::string reason;
    QTemporaryDir temp;
    CHECK(temp.isValid());

    // Two valid projects in the fixture dir: a model in triangle.pmx plus the
    // project itself; both resolve their model relative to root.
    {
        qt::EditorWindow maker(assets, true);
        CHECK(maker.Session().ImportModel(root / "triangle.pmx", reason));
        CHECK(maker.Save(root / "flow-base.pmm"));
        CHECK(maker.Save(root / "flow-target.pmm"));
    }
    const QString basePath = qt::Path(root / "flow-base.pmm");
    const QString targetPath = qt::Path(root / "flow-target.pmm");
    const QString missingPath = qt::Path(root / "flow-missing.pmm");

    // ---- W-29 flow (unsaved / error modal / reentry) ----
    {
        const QString settingsPath = QDir(temp.path()).filePath("flow.json");
        qt::EditorSettingsStore store(settingsPath);
        qt::EditorWindow window(assets, true, nullptr,
                                std::optional<qt::EditorSettingsStore>(store));
        window.resize(1600, 1000);
        window.show();
        QApplication::processEvents();
        window.EnableVelvetUi();
        QApplication::processEvents();
        auto& session = window.Session();
        CHECK(session.ImportModel(root / "triangle.pmx", reason));
        CHECK(window.Save(root / "flow-base.pmm"));
        CHECK(session.SetBone(0, 0, {1, 2, 3}, {0, 0, 0, 1}, reason));
        CHECK(session.Dirty() && session.CanUndo());

        QStringList modalTitles, modalMessages, modalDetails, modalErrors, modalButtons;
        std::vector<int> modalAnswers;
        QStringList chooserCalls, chooserAnswers;
        auto respond = [&](const QString& title, const QString& message, const QString& detail,
                           const QString& inlineError, const QStringList& labels) {
            modalTitles << title;
            modalMessages << message;
            modalDetails << detail;
            modalErrors << inlineError;
            modalButtons << labels.join(QStringLiteral("|"));
            if (modalAnswers.empty())
                return -1;
            const int answer = modalAnswers.front();
            modalAnswers.erase(modalAnswers.begin());
            return answer;
        };
        window.SetVelvetModalResponder(respond);
        window.SetVelvetFileChooser([&](bool save, const QString& title, const QString& filter) {
            chooserCalls << QStringLiteral("%1|%2|%3")
                                .arg(title, filter,
                                     save ? QStringLiteral("save") : QStringLiteral("open"));
            if (chooserAnswers.empty())
                return QString();
            const QString answer = chooserAnswers.front();
            chooserAnswers.erase(chooserAnswers.begin());
            return answer;
        });

        // S5: unsaved prompt -> cancel keeps the current project and state.
        const auto baseRevision = session.Revision();
        modalAnswers = {2};
        QString err;
        CHECK(!window.VelvetOpenProjectPath(targetPath, &err));
        CHECK(err == QStringLiteral("已取消打开工程"));
        CHECK(modalTitles.size() == 1 && modalTitles[0] == QStringLiteral("未保存的修改"));
        CHECK(modalButtons[0] == QStringLiteral("保存并继续|不保存，继续打开|取消"));
        CHECK(modalMessages[0].contains(QStringLiteral("flow-base.pmm")));
        CHECK(modalDetails[0].contains(QStringLiteral("flow-target.pmm")));
        CHECK(session.Path() == root / "flow-base.pmm" && session.Revision() == baseRevision &&
              session.Dirty() && session.CanUndo());

        // S4: discard -> the chosen project opens, stays on the stage, clean.
        modalAnswers = {1};
        CHECK(window.VelvetOpenProjectPath(targetPath, &err));
        CHECK(session.Path() == root / "flow-target.pmm" && !session.Dirty());
        CHECK(session.Document().models.size() == 1);
        CHECK(window.VelvetUi() && !window.VelvetUi()->Start()->isVisible());

        // S8: discard + open failure keeps the (still dirty) current project.
        CHECK(session.SetBone(0, 0, {2, 2, 2}, {0, 0, 0, 1}, reason));
        CHECK(session.Dirty());
        const auto dirtyRevision = session.Revision();
        modalAnswers = {1, 2}; // unsaved: discard; error modal: cancel
        modalTitles.clear();
        modalMessages.clear();
        modalButtons.clear();
        CHECK(!window.VelvetOpenProjectPath(missingPath, &err));
        CHECK(modalTitles.size() == 2 && modalTitles[0] == QStringLiteral("未保存的修改") &&
              modalTitles[1] == QStringLiteral("无法打开工程"));
        CHECK(modalButtons[1] == QStringLiteral("选择其他工程…|重试|取消"));
        CHECK(modalMessages[1].contains(QStringLiteral("flow-missing.pmm")) &&
              modalMessages[1].contains(QStringLiteral("找不到文件")));
        CHECK(session.Path() == root / "flow-target.pmm" && session.Dirty() && session.CanUndo() &&
              session.Revision() == dirtyRevision);

        // S8 choose-another: the error modal's primary action reopens the chooser.
        modalAnswers = {1, 0};
        chooserAnswers = {targetPath};
        chooserCalls.clear();
        CHECK(window.VelvetOpenProjectPath(missingPath, &err));
        CHECK(chooserCalls.size() == 1 &&
              chooserCalls[0] == QStringLiteral("打开工程|MMD Project (*.pmm)|open"));
        CHECK(session.Path() == root / "flow-target.pmm" && !session.Dirty());

        // S8 retry: the same bad path is attempted again, then cancelled.
        CHECK(session.SetBone(0, 0, {3, 3, 3}, {0, 0, 0, 1}, reason));
        modalAnswers = {1, 1, 2};
        modalTitles.clear();
        CHECK(!window.VelvetOpenProjectPath(missingPath, &err));
        CHECK(modalTitles.size() == 3 && modalTitles[1] == QStringLiteral("无法打开工程") &&
              modalTitles[2] == QStringLiteral("无法打开工程"));
        CHECK(session.Path() == root / "flow-target.pmm" && session.Dirty());

        // Reentry: a second open request while the flow is inside a modal is
        // ignored (the busy guard is set before the modal runs).
        bool nested = true;
        window.SetVelvetModalResponder([&](const QString&, const QString&, const QString&,
                                           const QString&, const QStringList&) {
            QString nestedError;
            nested = window.VelvetOpenProjectPath(targetPath, &nestedError);
            return -1;
        });
        modalAnswers.clear();
        CHECK(!window.VelvetOpenProjectPath(missingPath, &err));
        CHECK(!nested);
        window.SetVelvetModalResponder(respond);

        // Menu wiring: the shell's onOpenProject callback starts the flow with
        // the *.pmm filter (chooser cancelled -> silent, nothing changes).
        chooserCalls.clear();
        chooserAnswers = {QString()};
        CHECK(session.Path() == root / "flow-target.pmm");
        window.VelvetUi()->onOpenProject();
        CHECK(chooserCalls.size() == 1 &&
              chooserCalls[0] == QStringLiteral("打开工程|MMD Project (*.pmm)|open"));

        // W-29 no testing_ bypass: ImportLocalPath(.pmm) on a dirty project
        // asks the prompt even in testing mode.
        modalAnswers = {2};
        modalTitles.clear();
        QString importError;
        CHECK(!window.ImportLocalPath(targetPath, &importError));
        CHECK(modalTitles.size() == 1 && modalTitles[0] == QStringLiteral("未保存的修改"));
        CHECK(importError == QStringLiteral("已取消打开工程"));
        CHECK(session.Path() == root / "flow-target.pmm" && session.Dirty());
        modalAnswers = {1};
        CHECK(window.ImportLocalPath(targetPath, &importError));
        CHECK(session.Path() == root / "flow-target.pmm" && !session.Dirty());

        // S3b: unnamed dirty project -> "保存并继续" opens the save dialog; a
        // cancelled save stays in the prompt with the inline message.
        qt::EditorSettingsStore store2(QDir(temp.path()).filePath("flow2.json"));
        qt::EditorWindow unnamed(assets, true, nullptr,
                                 std::optional<qt::EditorSettingsStore>(store2));
        unnamed.resize(1600, 1000);
        unnamed.show();
        QApplication::processEvents();
        unnamed.EnableVelvetUi();
        QApplication::processEvents();
        CHECK(unnamed.Session().ImportModel(root / "triangle.pmx", reason));
        CHECK(unnamed.Session().Dirty() && unnamed.Session().Path().empty());
        QStringList unnamedTitles, unnamedErrors, unnamedButtons;
        std::vector<int> unnamedAnswers;
        QStringList unnamedChooser;
        unnamed.SetVelvetModalResponder([&](const QString& title, const QString&, const QString&,
                                            const QString& inlineError, const QStringList& labels) {
            unnamedTitles << title;
            unnamedErrors << inlineError;
            unnamedButtons << labels.join(QStringLiteral("|"));
            if (unnamedAnswers.empty())
                return -1;
            const int answer = unnamedAnswers.front();
            unnamedAnswers.erase(unnamedAnswers.begin());
            return answer;
        });
        unnamed.SetVelvetFileChooser([&](bool, const QString&, const QString&) {
            if (unnamedChooser.empty())
                return QString();
            const QString answer = unnamedChooser.front();
            unnamedChooser.erase(unnamedChooser.begin());
            return answer;
        });
        unnamedAnswers = {0, 2}; // save, then cancel after the inline error
        unnamedChooser = {QString()};
        QString unnamedError;
        CHECK(!unnamed.VelvetOpenProjectPath(targetPath, &unnamedError));
        CHECK(unnamedTitles.size() == 2 && unnamedErrors[0].isEmpty());
        CHECK(unnamedErrors[1] == QStringLiteral("未保存，未打开新工程。当前工程保留。"));
        CHECK(unnamed.Session().Path().empty() && unnamed.Session().Dirty());

        // S3b save failure: a destination in a missing directory fails and the
        // prompt shows the inline save-failure message; the project is kept.
        unnamedAnswers = {0, 2};
        unnamedErrors.clear();
        unnamedChooser = {QDir(temp.path()).filePath("no-such-dir/save.pmm")};
        CHECK(!unnamed.VelvetOpenProjectPath(targetPath, &unnamedError));
        CHECK(unnamedErrors.size() == 2 &&
              unnamedErrors[1].startsWith(QStringLiteral("保存失败，未打开新工程：")) &&
              unnamedErrors[1].contains(QStringLiteral("当前工程与未保存修改仍保留")));
        CHECK(unnamed.Session().Path().empty() && unnamed.Session().Dirty());

        // S3b save success: the unnamed project is saved, then the target opens.
        const QString savedUnnamed = QDir(temp.path()).filePath("saved-unnamed.pmm");
        unnamedAnswers = {0};
        unnamedChooser = {savedUnnamed};
        CHECK(unnamed.VelvetOpenProjectPath(targetPath, &unnamedError));
        CHECK(QFile::exists(savedUnnamed));
        CHECK(unnamed.Session().Path() == root / "flow-target.pmm" && !unnamed.Session().Dirty());
    }

    // ---- AUD-06 remember-choice persistence ----
    {
        QTemporaryDir aud;
        CHECK(aud.isValid());
        const QString settingsPath = QDir(aud.path()).filePath("editor.json");
        auto seed = [&](qt::EditorSettingsStore& store) {
            qt::EditorSettings s;
            s.uiMode = QStringLiteral("velvet");
            s.firstRunSeen = false;
            QString diagnostic;
            return store.Save(s, diagnostic);
        };

        // Unchecked + 用示例开始: only this session enters the stage; the next
        // cold start shows the entry page again.
        {
            qt::EditorSettingsStore store(settingsPath);
            CHECK(seed(store));
            qt::EditorWindow w(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(store));
            w.show();
            w.ApplyStartupUiMode(false, QString());
            QApplication::processEvents();
            CHECK(w.VelvetActive() && w.VelvetUi()->Start()->isVisible());
            w.VelvetUi()->Start()->SetRememberChoice(false);
            w.VelvetUi()->Start()->onStart();
            QApplication::processEvents();
            CHECK(!w.VelvetUi()->Start()->isVisible());
            QString diagnostic;
            const auto saved = store.Load(diagnostic);
            CHECK(!saved.firstRunSeen && saved.uiMode == QStringLiteral("velvet"));
        }
        {
            qt::EditorSettingsStore store(settingsPath);
            qt::EditorWindow w(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(store));
            w.show();
            w.ApplyStartupUiMode(false, QString());
            QApplication::processEvents();
            CHECK(w.VelvetActive() && w.VelvetUi()->Start()->isVisible());
        }

        // Checked + 用示例开始: uiMode=velvet + firstRunSeen persist; the next
        // cold start lands on the stage.
        {
            qt::EditorSettingsStore store(settingsPath);
            CHECK(seed(store));
            qt::EditorWindow w(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(store));
            w.show();
            w.ApplyStartupUiMode(false, QString());
            QApplication::processEvents();
            w.VelvetUi()->Start()->SetRememberChoice(true);
            w.VelvetUi()->Start()->onStart();
            QApplication::processEvents();
            QString diagnostic;
            const auto saved = store.Load(diagnostic);
            CHECK(saved.firstRunSeen && saved.uiMode == QStringLiteral("velvet"));
        }
        {
            qt::EditorSettingsStore store(settingsPath);
            qt::EditorWindow w(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(store));
            w.show();
            w.ApplyStartupUiMode(false, QString());
            QApplication::processEvents();
            CHECK(w.VelvetActive() && !w.VelvetUi()->Start()->isVisible());
        }

        // Checked + 经典界面: uiMode=classic + firstRunSeen persist; the next
        // cold start stays classic.
        {
            qt::EditorSettingsStore store(settingsPath);
            CHECK(seed(store));
            qt::EditorWindow w(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(store));
            w.show();
            w.ApplyStartupUiMode(false, QString());
            QApplication::processEvents();
            w.VelvetUi()->Start()->SetRememberChoice(true);
            w.VelvetUi()->Start()->onClassic();
            QApplication::processEvents();
            CHECK(!w.VelvetActive());
            QString diagnostic;
            const auto saved = store.Load(diagnostic);
            CHECK(saved.firstRunSeen && saved.uiMode == QStringLiteral("classic"));
        }
        {
            qt::EditorSettingsStore store(settingsPath);
            qt::EditorWindow w(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(store));
            w.show();
            w.ApplyStartupUiMode(false, QString());
            QApplication::processEvents();
            CHECK(!w.VelvetActive());
        }

        // Unchecked + 经典界面: only this session switches; stored uiMode and
        // firstRunSeen stay untouched so the next cold start is the entry page.
        {
            qt::EditorSettingsStore store(settingsPath);
            CHECK(seed(store));
            qt::EditorWindow w(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(store));
            w.show();
            w.ApplyStartupUiMode(false, QString());
            QApplication::processEvents();
            w.VelvetUi()->Start()->SetRememberChoice(false);
            w.VelvetUi()->Start()->onClassic();
            QApplication::processEvents();
            CHECK(!w.VelvetActive());
            QString diagnostic;
            const auto saved = store.Load(diagnostic);
            CHECK(!saved.firstRunSeen && saved.uiMode == QStringLiteral("velvet"));
        }
        {
            qt::EditorSettingsStore store(settingsPath);
            qt::EditorWindow w(assets, true, nullptr,
                               std::optional<qt::EditorSettingsStore>(store));
            w.show();
            w.ApplyStartupUiMode(false, QString());
            QApplication::processEvents();
            CHECK(w.VelvetActive() && w.VelvetUi()->Start()->isVisible());
        }

        // Android startup rule: an unfinished first run returns to the entry
        // page even when the stored mode is classic (the stored mode is not
        // overwritten by that forced visit).
        CHECK(qt::VelvetStartupForcesEntry(false, false, QStringLiteral("classic")));
        CHECK(qt::VelvetStartupForcesEntry(false, false, QStringLiteral("velvet")) == false);
        CHECK(qt::VelvetStartupForcesEntry(true, false, QStringLiteral("classic")) == false);
        CHECK(qt::VelvetStartupForcesEntry(false, true, QStringLiteral("classic")) == false);
    }

    std::puts("W-429 Velvet W-29 open flow + AUD-06 remember-choice persistence passed");
    return 0;
}
