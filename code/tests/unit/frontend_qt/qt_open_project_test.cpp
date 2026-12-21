// W-29: silent structured project open (Velvet) keeps EditorSession::Open's
// failure-preserves-current-project contract, maps internal reasons to
// human-readable text, stops playback before switching, and leaves the classic
// Open() raw-reason behavior untouched.
#include "editor_window.hpp"
#include <QApplication>
#include <QFile>
#include <QGuiApplication>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
using namespace mikudancestudio;
std::string reason;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << "line " << __LINE__ << ": " << #x << " " << reason << '\n';               \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    CHECK(QGuiApplication::platformName() == "offscreen" && argc == 3);
    const auto root = std::filesystem::absolute(argv[1]);
    const auto assets = std::filesystem::absolute(argv[2]);
    qt::EditorWindow window(assets, true);
    auto& session = window.Session();

    // Baseline project with one model; then edit a bone so the canvas is dirty
    // and has undo history that a failed open must not destroy.
    CHECK(session.ImportModel(root / "triangle.pmx", reason));
    CHECK(window.Save(root / "base.pmm"));
    CHECK(session.SetBone(0, 0, {1, 2, 3}, {0, 0, 0, 1}, reason));
    CHECK(session.Dirty() && session.CanUndo());
    const auto basePath = session.Path();
    auto baseRevision = session.Revision();
    const auto baseModels = session.Document().models.size();
    CHECK(baseModels == 1);

    // Precheck: missing file is reported without touching the project state.
    // W317: the open attempt was already confirmed by the user, so playback and
    // old viewport drag/touch state stop before the precheck and stay stopped.
    {
        CHECK(session.Play(reason));
        const auto playingRevision = session.Revision();
        CHECK(session.Playing());
        CHECK(window.RenderWindow()->BeginHeaderDrag(1, QPoint(100, 100), QPoint(0, 0)));
        CHECK(window.RenderWindow()->HeaderDragging());
        const auto result = window.OpenProjectStructured(root / "missing-project.pmm");
        CHECK(!result.ok && result.error == qt::OpenFailure::NotFound &&
              result.category == "not-found");
        CHECK(result.fileName == "missing-project.pmm" && result.slot == -1);
        CHECK(result.reason.isEmpty() && result.detail.isEmpty());
        CHECK(result.message.startsWith("无法打开工程：") && result.message.contains("找不到文件"));
        CHECK(result.reasonText == "找不到文件 missing-project.pmm，请确认文件未被移动或删除。");
        CHECK(result.message == "无法打开工程：" + result.reasonText);
        CHECK(window.LastError() == result.message);
        CHECK(!session.Playing());
        CHECK(!window.RenderWindow()->HeaderDragging());
        CHECK(session.Path() == basePath && session.Revision() == playingRevision &&
              session.Dirty() && session.CanUndo() &&
              session.Document().models.size() == baseModels);
    }

    // An empty path is rejected before touching playback or the session.
    {
        CHECK(session.Play(reason));
        const auto emptyPathRevision = session.Revision();
        const auto result = window.OpenProjectStructured({});
        CHECK(!result.ok && result.error == qt::OpenFailure::InvalidProject &&
              result.category == "invalid-project");
        CHECK(result.message.contains("未选择工程文件"));
        CHECK(session.Playing());
        CHECK(session.Path() == basePath);
        CHECK(session.Revision() == emptyPathRevision);
        CHECK(session.Dirty());
        session.Pause();
        CHECK(session.CanUndo());
    }
    baseRevision = session.Revision();

    // Invalid PMM: corrupt bytes map to InvalidProject with a human reason and
    // the raw code only in detail; current project, dirty state and undo stack stay.
    {
        QFile broken(qt::Path(root / "broken.pmm"));
        CHECK(broken.open(QIODevice::WriteOnly));
        CHECK(broken.write("not a pmm file") > 0);
        broken.close();
        const auto result = window.OpenProjectStructured(root / "broken.pmm");
        CHECK(!result.ok && result.error == qt::OpenFailure::InvalidProject &&
              result.category == "invalid-project");
        CHECK(result.reason == "scene-open-or-resource-resolution-failed");
        CHECK(result.reasonText == "broken.pmm 已损坏、不是有效的 PMM 工程，或无法读取。");
        CHECK(result.message == "无法打开工程：" + result.reasonText);
        CHECK(result.detail == "scene-open-or-resource-resolution-failed");
        CHECK(!window.LastError().contains(QStringLiteral("scene-open")));
        CHECK(session.Path() == basePath && session.Revision() == baseRevision && session.Dirty() &&
              session.CanUndo() && session.Document().models.size() == baseModels);
    }

    // Pure reason mapping: every reason class has a structured category and
    // human-readable text, with raw codes/details kept out of the primary text.
    {
        const auto path = root / "base.pmm";
        const auto model =
            qt::MapOpenProjectFailure(path, "model-resource-resolution-failed:2:Model/hatsune.pmx");
        CHECK(model.error == qt::OpenFailure::MissingModel && model.category == "missing-model" &&
              model.slot == 2);
        CHECK(model.detail == "Model/hatsune.pmx");
        CHECK(model.reasonText ==
              "缺少模型资源 Model/hatsune.pmx（槽位 2）。请将模型放回工程引用的位置后重试。");
        CHECK(model.message == "无法打开工程：" + model.reasonText);
        const auto accessory =
            qt::MapOpenProjectFailure(path, "accessory-resource-resolution-failed:3");
        CHECK(accessory.error == qt::OpenFailure::MissingAccessory && accessory.slot == 3 &&
              accessory.category == "missing-accessory");
        CHECK(accessory.reasonText == "缺少附件资源（槽位 3）。");
        const auto accessoryLoad = qt::MapOpenProjectFailure(
            path, "accessory-load-failed:1:D:/Models/scene.x:parse-error");
        CHECK(accessoryLoad.error == qt::OpenFailure::AccessoryLoadFailed &&
              accessoryLoad.slot == 1 && accessoryLoad.category == "accessory-load-failed");
        CHECK(accessoryLoad.detail == "D:/Models/scene.x");
        CHECK(accessoryLoad.reasonText == "附件 D:/Models/scene.x 读取或解析失败。");
        const auto modelNoSlot =
            qt::MapOpenProjectFailure(path, "model-resource-resolution-failed:Model/solo.pmx");
        CHECK(modelNoSlot.error == qt::OpenFailure::MissingModel && modelNoSlot.slot == -1);
        CHECK(modelNoSlot.reasonText ==
              "缺少模型资源 Model/solo.pmx。请将模型放回工程引用的位置后重试。");
        for (const char* code :
             {"invalid-wave-path", "invalid-video-path", "invalid-picture-path"}) {
            const auto media = qt::MapOpenProjectFailure(path, code);
            CHECK(media.error == qt::OpenFailure::InvalidMediaPath &&
                  media.category == "invalid-media-path");
            CHECK(media.reasonText == "工程中的音频/背景视频/背景图片路径无效或已损坏。");
            CHECK(media.message == "无法打开工程：" + media.reasonText);
        }
        for (const char* code : {"picture-file-read-failed", "picture-decode-failed"}) {
            const auto picture = qt::MapOpenProjectFailure(path, code);
            CHECK(picture.error == qt::OpenFailure::PictureFailed &&
                  picture.category == "picture-failed");
            CHECK(picture.reasonText == "背景图片无法读取或解码。");
        }
        const auto other = qt::MapOpenProjectFailure(path, "prepare-runtime-missing");
        CHECK(other.error == qt::OpenFailure::Other && other.category == "open-failed");
        CHECK(other.reasonText == "工程读取失败（底层读取失败）。当前工程未改变。");
        CHECK(other.message == "无法打开工程：" + other.reasonText);
        CHECK(other.detail == "prepare-runtime-missing");
        const auto effects = qt::MapOpenProjectFailure(path, "effect-definition-missing");
        CHECK(effects.reasonText == "工程读取失败（效果配置读取失败）。当前工程未改变。");
        const auto wave = qt::MapOpenProjectFailure(path, "wave-decode-error");
        CHECK(wave.reasonText == "工程读取失败（音频读取失败）。当前工程未改变。");
    }

    // Real missing-model fixture: copy the model next to the project, save,
    // delete the model, then open. The failure must keep the target project.
    {
        const auto dir = root / "missing-model";
        std::filesystem::create_directory(dir);
        std::filesystem::copy_file(root / "triangle.pmx", dir / "triangle.pmx");
        std::filesystem::copy_file(root / "checker.bmp", dir / "checker.bmp");
        qt::EditorWindow maker(assets, true);
        CHECK(maker.Session().ImportModel(dir / "triangle.pmx", reason));
        CHECK(maker.Save(dir / "with-model.pmm"));
        std::filesystem::remove(dir / "triangle.pmx");
        qt::EditorWindow target(assets, true);
        CHECK(target.Save(root / "other-base.pmm"));
        CHECK(target.Open(root / "other-base.pmm"));
        const auto revision = target.Session().Revision();
        const auto result = target.OpenProjectStructured(dir / "with-model.pmm");
        CHECK(!result.ok && result.error == qt::OpenFailure::MissingModel &&
              result.category == "missing-model");
        CHECK(result.fileName == "with-model.pmm" && result.slot == 0);
        CHECK(result.detail.endsWith("triangle.pmx"));
        CHECK(result.reason.startsWith("model-resource-resolution-failed:0:"));
        CHECK(result.reasonText.contains("缺少模型资源") && result.reasonText.contains("槽位 0"));
        CHECK(target.Session().Path() == root / "other-base.pmm");
        CHECK(target.Session().Revision() == revision && !target.Session().Dirty());
    }

    // Success: structured open stops playback, replaces the project and leaves
    // it clean; a request while playing keeps playback stopped and drops old
    // viewport input state.
    {
        CHECK(session.Play(reason));
        CHECK(session.Playing());
        CHECK(window.RenderWindow()->BeginHeaderDrag(2, QPoint(120, 80), QPoint(0, 0)));
        CHECK(window.RenderWindow()->HeaderDragging());
        const auto result = window.OpenProjectStructured(root / "base.pmm");
        CHECK(result.ok && result.error == qt::OpenFailure::None && result.fileName == "base.pmm");
        CHECK(result.category.isEmpty() && result.reason.isEmpty() && result.detail.isEmpty());
        CHECK(window.LastError().isEmpty());
        CHECK(!session.Playing());
        CHECK(!window.RenderWindow()->HeaderDragging());
        CHECK(!session.Dirty());
        CHECK(session.Path() == root / "base.pmm");
        CHECK(session.Document().models.size() == 1);
        CHECK(session.Revision() != baseRevision);
    }

    // Classic regression: Open() keeps its original behavior exactly — raw
    // internal reason, current project stays, and a failed classic open does not
    // change the playback state (no structured helper was added to it).
    {
        CHECK(window.Open(root / "base.pmm"));
        const auto before = window.Session().Revision();
        CHECK(session.Play(reason));
        CHECK(!window.Open(root / "broken.pmm"));
        CHECK(window.LastError() == "scene-open-or-resource-resolution-failed");
        CHECK(session.Playing());
        CHECK(window.Session().Revision() == before &&
              window.Session().Path() == root / "base.pmm");
        session.Pause();
    }

    std::puts(
        "W-29 structured open: precheck, reason map, missing-model fixture, failure-preserves-project, playback stop, classic raw reason passed");
    return 0;
}
