#include "editor_window.hpp"
#include "editor_canvas.hpp"
#include "model_labels.hpp"
#include "preferences_dialog.hpp"
#include "mikudancestudio/menu_commands.h"
#include <QApplication>
#include <QImage>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QStyleFactory>
#include <QSettings>
#include <QTemporaryDir>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QDir>
#include <QLineEdit>
#include <QFile>
#include <QSaveFile>
#include <iostream>

using namespace mikudancestudio;
static void Check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    Check(argc == 3 || argc == 4, "usage: assets model [production]");
    Check(QGuiApplication::platformName() == "offscreen" ||
              QGuiApplication::platformName() == "windows",
          "offscreen or never-shown Windows only");
    if (QGuiApplication::platformName() == "offscreen")
        app.setStyle(QStyleFactory::create("Fusion"));
    QTemporaryDir settings;
    Check(settings.isValid(), "isolated settings");
    QCoreApplication::setOrganizationName("MikuDanceStudio-language-test");
    QCoreApplication::setApplicationName("language-test");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    const auto settingsPath = settings.filePath("editor.json");
    const qt::EditorSettingsStore store(settingsPath, true);
    QString diagnostic;
    {
        auto old = QSettings();
        old.setValue("language", "fr-CA");
        old.setValue("renderer/mipmaps", false);
        old.setValue("viewport/separateSize", QSize(-1, 0));
        old.sync();
    }
    const auto migrated = store.Load(diagnostic);
    Check(diagnostic.isEmpty() && migrated.language == "fr-CA" && !migrated.mipmaps &&
              migrated.separateSize == QSize(800, 657),
          "migration validates legacy settings");
    const auto write = [&](const QByteArray& bytes) {
        QSaveFile file(settingsPath);
        Check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit(),
              "write settings test fixture");
    };
    write(R"({"version":1,"hybridRtOverride":true,"hybridRtao":true})");
    Check(store.Load(diagnostic).aoMode == int(AmbientOcclusionMode::Rtao), "migrate enabled RTAO");
    write(R"({"version":1,"hybridRtOverride":true,"hybridRtao":false})");
    Check(store.Load(diagnostic).aoMode == int(AmbientOcclusionMode::Gtao), "migrate SSDO to GTAO");
    write(R"({"version":1,"hybridRtOverride":false,"hybridRtao":true})");
    Check(store.Load(diagnostic).aoMode == int(AmbientOcclusionMode::Inherit),
          "honor legacy scene defaults");
    write("{invalid");
    Check(store.Load(diagnostic).language == "system" && diagnostic == "editor-settings-damaged",
          "damaged settings start with defaults");
    Check(store.Save(migrated, diagnostic) &&
              QDir(settings.path()).entryList({"editor.json.corrupt-*"}, QDir::Files).size() == 1,
          "recovery preserves damaged bytes before saving");
    write(R"({"version": 99, "language": "ja"})");
    Check(!store.Save(migrated, diagnostic) && diagnostic == "editor-settings-newer-version",
          "newer settings version is protected");
    Check(QFile::remove(settingsPath), "restore legacy migration fixture");
    qt::EditorWindow window(qt::Path(QString::fromLocal8Bit(argv[1])), argc != 4, {},
                            argc == 4 ? std::optional(store) : std::nullopt);
    window.findChild<QChronoTimer*>("editor.frameTimer")->stop();
    auto& session = window.Session();
    std::string reason;
    const auto model = qt::Path(QString::fromLocal8Bit(argv[2]));
    Check(session.ImportModel(model, reason), reason.c_str());
    Check(session.SelectBones({0}, 0, reason), reason.c_str());
    window.Refresh();
    qt::Canvas* canvas = nullptr;
    for (auto* widget : window.findChildren<QWidget*>())
        if (auto* candidate = dynamic_cast<qt::Canvas*>(widget)) {
            canvas = candidate;
            break;
        }
    Check(canvas, "editor canvas");
    const auto resource = session.Runtime().Resource(0);
    const auto revision = session.Revision();
    const auto frames = session.Runtime().Counters().frames;
    const auto dirty = session.Dirty();
    // QWidget styles can lazily create their own overflow/context menus on
    // first paint. Compare the application-owned tree, not those Qt internals.
    const auto menus = [&] {
        QList<QMenu*> owned;
        for (auto* menu : window.findChildren<QMenu*>())
            if (menu->property("mmdTextId").isValid())
                owned.append(menu);
        return owned;
    };
    const auto actions = [&] {
        QList<QAction*> owned;
        for (auto* action : window.findChildren<QAction*>())
            if (action->property("mmdTextId").isValid() || action->property("rhiBackend").isValid())
                owned.append(action);
        return owned;
    };
    const auto originalMenus = menus();
    const auto originalActions = actions();
    Check(!window.findChild<QMenu*>("menu.language"), "language settings moved to preferences");
    qt::Language independent;
    Check(independent.Set("en"), "independent English catalog");
    Check(qt::Language::Resolve("zh-Hant-HK") == "zh_TW" &&
              qt::Language::Resolve("zh-Hans-SG") == "zh_CN" &&
              qt::Language::Resolve("fr-CA") == "fr" && qt::Language::Resolve("de-AT") == "de" &&
              qt::Language::Resolve("pt-BR") == "pt_BR" &&
              qt::Language::Resolve("pt-PT") == "pt_BR" && qt::Language::Resolve("ru-RU") == "ru" &&
              qt::Language::Resolve("vi-VN") == "vi" &&
              qt::Language::Resolve("unsupported") == "en",
          "regional locale resolution");
    Check(!independent.Set("unsupported") && independent.Code() == "en",
          "invalid language leaves loaded catalog intact");
    QStringList languageCodes;
    for (const auto& language : qt::Language::Available())
        languageCodes.append(language.code);
    languageCodes.append({"en", "ja"});
    for (const int method : {0, 1, 2})
        for (const auto& languageCode : languageCodes) {
            const auto utf8 = languageCode.toUtf8();
            const char* code = utf8.constData();
            if (method) {
                auto* file = window.findChild<QMenu*>("menu.file");
                QPointer<QMenu> menuGuard = file;
                QPointer<QAction> action = window.findChild<QAction*>("file.preferences");
                Check(file && action && file->actions().contains(action), "File preferences entry");
                if (method == 1)
                    action->trigger();
                else {
                    // Deliver only to the test's never-shown QWidgetWindow.
                    // This exercises Qt's mouse dispatch without OS input.
                    file->ensurePolished();
                    file->resize(file->sizeHint());
                    file->winId();
                    file->setActiveAction(action);
                    const QPointF point = file->actionGeometry(action).center();
                    const QPointF global = file->mapToGlobal(point.toPoint());
                    QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton,
                                      Qt::LeftButton, Qt::NoModifier);
                    QMouseEvent release(QEvent::MouseButtonRelease, point, global, Qt::LeftButton,
                                        Qt::NoButton, Qt::NoModifier);
                    QCoreApplication::sendEvent(file->windowHandle(), &press);
                    QCoreApplication::sendEvent(file->windowHandle(), &release);
                }
                auto* dialog = window.findChild<QDialog*>("preferences");
                Check(dialog && !dialog->isVisible(),
                      "preferences constructed without desktop activation");
                auto* combo = dialog->findChild<QComboBox*>("preferences.language");
                auto* buttons = dialog->findChild<QDialogButtonBox*>();
                Check(combo && buttons && combo->count() == qt::Language::Available().size() + 1,
                      "native language names and system option");
                const auto previous = window.CurrentLanguage();
                combo->setCurrentIndex(combo->findData(code));
                Check(window.CurrentLanguage() == previous,
                      "selection is staged until Apply or OK");
                buttons->button(method == 1 ? QDialogButtonBox::Apply : QDialogButtonBox::Ok)
                    ->click();
                Check(menuGuard && action && !file->isVisible() && !dialog->isVisible(),
                      "dispatch menu and preferences survive language activation and stay hidden");
            } else
                Check(window.SetLanguage(code), "set language");
            Check(window.CurrentLanguage() == code, "activation applied requested language");
            Check(menus() == originalMenus && actions() == originalActions,
                  "language changes preserve the menu tree without accumulating actions");
            const bool english = std::string(code) != "ja" && std::string(code).find("zh") != 0;
            const auto expectedTitle = qt::ModelDisplayLabel(session, 0, english) +
                                       (english ? QStringLiteral(" : ") : QString(QChar(0xff1a))) +
                                       qt::ModelTrackLabel(session, 0, 0, false, english, true);
            Check(canvas->ViewportTitle() == expectedTitle,
                  "selected bone title uses localized names and original fullwidth separator");
            QImage capture(window.size(), QImage::Format_RGB32);
            window.render(&capture);
            const auto artifacts = qEnvironmentVariable("MDS_TRANSLATION_ARTIFACT_DIR");
            if (method == 1 && !artifacts.isEmpty()) {
                QDir().mkpath(artifacts);
                Check(capture.save(QDir(artifacts).filePath(QString(code) + "-editor.png")),
                      "save hidden translated editor capture");
                auto* preferences = window.findChild<QDialog*>("preferences");
                preferences->ensurePolished();
                preferences->resize(preferences->sizeHint());
                QImage image(preferences->size(), QImage::Format_RGB32);
                preferences->render(&image);
                Check(image.save(QDir(artifacts).filePath(QString(code) + "-preferences.png")),
                      "save hidden preferences capture");
            }
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QCoreApplication::processEvents();
            Check(!window.isVisible(), "window stays hidden");
            Check(session.Revision() == revision && session.Dirty() == dirty &&
                      session.Runtime().Counters().frames == frames &&
                      session.Runtime().Resource(0) == resource,
                  "language switch preserves scene and runtime");
            Check(independent.Text("menu.file") == "file(&F)", "local catalogs remain independent");
            Check(qtTrId("preferences.title") ==
                      window.findChild<QAction*>("file.preferences")->text().remove(QChar(0x2026)),
                  "Qt application translator installed");
            if (argc == 4)
                Check(store.Load(diagnostic).language == code, "language setting persists");
        }
    auto* dialog = window.findChild<QDialog*>("preferences");
    auto* combo = dialog->findChild<QComboBox*>("preferences.language");
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    const auto current = window.CurrentLanguage();
    combo->setCurrentIndex(combo->findData("de"));
    buttons->button(QDialogButtonBox::Cancel)->click();
    Check(window.CurrentLanguage() == current, "Cancel discards staged language selection");
    window.findChild<QAction*>("file.preferences")->trigger();
    Check(combo->currentData().toString() == window.LanguageSelection(),
          "reopening resets cancelled selection");
    combo->setCurrentIndex(combo->findData("system"));
    buttons->button(QDialogButtonBox::Apply)->click();
    Check(window.LanguageSelection() == "system" &&
              window.CurrentLanguage() == qt::Language::Resolve("system"),
          "system preference retains selection and resolves effective language");
    auto* antialias = dialog->findChild<QCheckBox*>("preferences.antialiasing");
    auto* mipmaps = dialog->findChild<QCheckBox*>("preferences.mipmaps");
    auto* wireframe = dialog->findChild<QCheckBox*>("preferences.wireframe");
    auto* lowPower = dialog->findChild<QCheckBox*>("preferences.lowpower");
    auto* remember = dialog->findChild<QCheckBox*>("preferences.rememberfolders");
    auto* defaults = dialog->findChild<QPushButton*>("preferences.defaults");
    Check(antialias && mipmaps && wireframe && lowPower && remember && defaults,
          "display and file preference controls");
    Check(!dialog->findChild<QComboBox*>("preferences.renderpath") &&
              !dialog->findChild<QComboBox*>("preferences.backend") &&
              !dialog->findChild<QLineEdit*>("preferences.rayconfig"),
          "rendering controls moved to the MikuDanceStudio-NG menu");
    antialias->setChecked(!antialias->isChecked());
    mipmaps->setChecked(!mipmaps->isChecked());
    wireframe->setChecked(!wireframe->isChecked());
    lowPower->setChecked(!lowPower->isChecked());
    remember->setChecked(!remember->isChecked());
    buttons->button(QDialogButtonBox::Apply)->click();
    Check(session.DisplayOptions().antialiasing == antialias->isChecked() &&
              session.DisplayOptions().mipmaps == mipmaps->isChecked() &&
              session.DisplayOptions().wireframe == wireframe->isChecked(),
          "display preferences apply to the session");
    if (argc == 4) {
        const auto stored = store.Load(diagnostic);
        Check(stored.antialiasing == session.DisplayOptions().antialiasing &&
                  stored.mipmaps == session.DisplayOptions().mipmaps &&
                  stored.wireframe == session.DisplayOptions().wireframe &&
                  stored.lowPower == lowPower->isChecked() &&
                  stored.rememberFolders == remember->isChecked(),
              "preference controls persist");
    }
    defaults->click();
    Check(antialias->isChecked() && mipmaps->isChecked() && !wireframe->isChecked() &&
              remember->isChecked() && !lowPower->isChecked(),
          "restore defaults stages values without applying them");
    buttons->button(QDialogButtonBox::Cancel)->click();
    Check(session.DisplayOptions().wireframe && !session.DisplayOptions().antialiasing &&
              session.DisplayOptions().renderPath == SceneRenderPath::RayDefault,
          "cancel after restore defaults keeps the applied session state");
    auto* application = window.findChild<QMenu*>("menu.application");
    auto* rendering = window.findChild<QMenu*>("menu.rendering");
    auto* renderPathMenu = window.findChild<QMenu*>("menu.renderpath");
    auto* rayConfig = window.findChild<QAction*>("render.rayconfig");
    auto* clearRayConfig = window.findChild<QAction*>("render.rayconfig.clear");
    auto* rayConfigStatus = window.findChild<QAction*>("render.rayconfig.status");
    Check(application && rendering && application->actions().contains(rendering->menuAction()),
          "rendering settings live in the MikuDanceStudio-NG menu");
    Check(renderPathMenu && rayConfig && clearRayConfig && rayConfigStatus &&
              !rayConfigStatus->isEnabled() && !rayConfigStatus->text().isEmpty(),
          "rendering menu entries");
    QAction* rayTracing = nullptr;
    int renderPathCount = 0;
    for (auto* candidate : renderPathMenu->actions()) {
        const auto value = candidate->property("renderPath");
        if (!value.isValid())
            continue;
        ++renderPathCount;
        Check(candidate->isCheckable() &&
                  candidate->isChecked() ==
                      (value.toInt() == int(session.DisplayOptions().renderPath)),
              "render path menu mirrors the live selection");
        if (value.toInt() == int(SceneRenderPath::RayTracing))
            rayTracing = candidate;
    }
    Check(renderPathCount == 4 && rayTracing, "render path choices in the menu");
    rayTracing->trigger();
    Check(session.DisplayOptions().renderPath == SceneRenderPath::RayTracing,
          "render path menu applies to the session");
    for (auto* candidate : renderPathMenu->actions())
        if (candidate->property("renderPath").isValid())
            Check(candidate->isChecked() == (candidate == rayTracing),
                  "only the selected render path is checked");
    Check(!clearRayConfig->isEnabled(), "ray config clear is disabled without an explicit path");
    session.SetRayConfigPath("/tmp/preferences-ray.txt");
    rayTracing->trigger();
    Check(clearRayConfig->isEnabled(), "ray config clear is enabled for an explicit path");
    Check(rayConfigStatus->text().contains(
              QDir::toNativeSeparators(QStringLiteral("/tmp/preferences-ray.txt"))),
          "ray config menu status shows the explicit path");
    for (auto* candidate : renderPathMenu->actions())
        if (candidate->property("renderPath").isValid())
            Check(candidate->isChecked() == (candidate == rayTracing),
                  "refreshing the menu preserves the render path selection");
    clearRayConfig->trigger();
    Check(session.DisplayOptions().rayConfigPath.empty() && !clearRayConfig->isEnabled(),
          "ray config clear removes the explicit path");
    Check(!rayConfigStatus->text().contains(QStringLiteral("preferences-ray.txt")),
          "ray config menu status clears the explicit path");
    auto* hybridMenu = window.findChild<QMenu*>("menu.hybridrt");
    auto* hybridEnable = window.findChild<QAction*>("render.hybridrt.enable");
    auto* hybridShadows = window.findChild<QAction*>("render.hybridrt.shadows");
    auto* balanced = window.findChild<QAction*>("render.hybridrt.balanced");
    auto* performance = window.findChild<QAction*>("render.hybridrt.performance");
    auto* hybridReset = window.findChild<QAction*>("render.hybridrt.reset");
    Check(hybridMenu && hybridEnable && hybridShadows && hybridReset && balanced && performance,
          "hybrid RT menu entries");
    Check(!hybridEnable->isChecked() && !hybridShadows->isEnabled() && !hybridReset->isEnabled(),
          "hybrid RT menu starts in follow-config state");
    hybridEnable->trigger();
    Check(session.DisplayOptions().renderPath == SceneRenderPath::RayDefault &&
              !rayTracing->isChecked() && session.DisplayOptions().hybridRt.overrideActive &&
              session.DisplayOptions().hybridRt.enabled && hybridEnable->isChecked() &&
              hybridShadows->isEnabled() && hybridReset->isEnabled(),
          "enabling hybrid RT selects Ray-MMD and enables sub-toggles");
    auto* surfel = window.findChild<QAction*>("render.hybridrt.surfelgi");
    auto* debug = window.findChild<QMenu*>("menu.hybridrt.debug");
    auto* rawDisks = window.findChild<QAction*>("menu.hybridrt.debug.raw_disks");
    auto* freeze = window.findChild<QAction*>("menu.hybridrt.debug.freeze");
    Check(surfel && debug && debug->isEnabled() && freeze && rawDisks &&
              rawDisks->data().toInt() == int(SurfelDebugView::RawDisks),
          "surfel diagnostics menu");
    auto* giOnly = window.findChild<QAction*>("menu.hybridrt.debug.gi_only");
    auto* coverage = window.findChild<QAction*>("menu.hybridrt.debug.coverage");
    Check(giOnly && coverage && giOnly->data().toInt() == int(SurfelDebugView::GiOnly) &&
              coverage->data().toInt() == int(SurfelDebugView::Coverage),
          "resolved GI and coverage must be independently selectable");
    freeze->trigger();
    int viewCount = 0;
    for (auto* action : debug->actions()) {
        if (!action->data().isValid())
            continue;
        ++viewCount;
        action->trigger();
        Check(action->isChecked() && !action->text().isEmpty() &&
                  int(session.DisplayOptions().hybridRt.surfelDebug) == action->data().toInt(),
              "selecting a surfel diagnostic updates the viewport");
    }
    Check(viewCount == 11 && freeze->isChecked() &&
              session.DisplayOptions().hybridRt.freezeSurfels &&
              session.DisplayOptions().hybridRt.surfelDebug == SurfelDebugView::Lifecycle,
          "freezing the cache is independent of the selected view");
    surfel->trigger();
    Check(!debug->isEnabled() && !freeze->isChecked() &&
              !session.DisplayOptions().hybridRt.freezeSurfels &&
              session.DisplayOptions().hybridRt.surfelDebug == SurfelDebugView::Off,
          "disabling GI restores the shaded viewport");
    surfel->trigger();
    auto* ao = window.findChild<QMenu*>("menu.ao");
    auto* off = window.findChild<QAction*>("render.ao.off");
    auto* gtao = window.findChild<QAction*>("render.ao.gtao");
    auto* rtao = window.findChild<QAction*>("render.ao.rtao");
    auto* cortao = window.findChild<QAction*>("render.ao.cortao");
    Check(ao && off && gtao && cortao && rtao && ao->isEnabled(), "AO menu entries");
    off->trigger();
    Check(off->isChecked() && session.DisplayOptions().hybridRt.ao == AmbientOcclusionMode::Off,
          "disable AO");
    rtao->trigger();
    Check(!off->isChecked() && rtao->isChecked() &&
              session.DisplayOptions().hybridRt.ao == AmbientOcclusionMode::Rtao,
          "ray-traced AO");
    gtao->trigger();
    Check(gtao->isChecked() && !rtao->isChecked() &&
              session.DisplayOptions().hybridRt.ao == AmbientOcclusionMode::Gtao,
          "exclusive GTAO");
    cortao->trigger();
    Check(cortao->isChecked() && !gtao->isChecked() && !rtao->isChecked() && !off->isChecked() &&
              session.DisplayOptions().hybridRt.ao == AmbientOcclusionMode::Cortao,
          "exclusive CORTAO");
    hybridShadows->trigger();
    Check(!session.DisplayOptions().hybridRt.rtShadows && !hybridShadows->isChecked(),
          "toggling RT soft shadows updates display options");
    balanced->trigger();
    Check(balanced->isChecked() && !performance->isChecked() && !hybridShadows->isChecked(),
          "balanced sampling keeps feature switches");
    performance->trigger();
    Check(!balanced->isChecked() && performance->isChecked() &&
              session.DisplayOptions().hybridRt.quality == HybridRtQuality::Performance,
          "performance replaces balanced sampling");
    auto* gpuPreview = window.findChild<QAction*>("menu.renderpath.gpu");
    Check(gpuPreview, "GPU reference render path entry");
    gpuPreview->trigger();
    Check(!ao->isEnabled() && gpuPreview->isChecked() && !hybridEnable->isChecked() &&
              !performance->isEnabled(),
          "GPU reference preview suspends hybrid RT");
    hybridEnable->trigger();
    Check(session.DisplayOptions().renderPath == SceneRenderPath::RayDefault &&
              !gpuPreview->isChecked() && hybridEnable->isChecked() && performance->isEnabled() &&
              performance->isChecked() && !hybridShadows->isChecked(),
          "reactivating hybrid RT restores its preset and switches");
    rayTracing->trigger();
    if (argc == 4) {
        auto saved = store.Load(diagnostic);
        Check(saved.language == "system" && saved.renderPath == int(SceneRenderPath::RayTracing) &&
                  saved.rayConfigPath.isEmpty() && saved.hybridRtOverride &&
                  saved.hybridRtEnabled && !saved.hybridRtShadows &&
                  saved.aoMode == int(AmbientOcclusionMode::Cortao),
              "menu rendering preferences persist");
        saved.language = "fr-CA";
        Check(store.Save(saved, diagnostic), "store regional preference");
        qt::EditorWindow restarted(qt::Path(QString::fromLocal8Bit(argv[1])), false, {}, store);
        restarted.findChild<QChronoTimer*>("editor.frameTimer")->stop();
        Check(restarted.CurrentLanguage() == "fr" && !restarted.isVisible(),
              "restart restores regional preference without showing window");
        Check(restarted.Session().DisplayOptions().renderPath == SceneRenderPath::RayTracing,
              "restart restores the render path chosen from the menu");
        Check(!restarted.findChild<QAction*>("render.hybridrt.enable")->isChecked() &&
                  !restarted.findChild<QAction*>("render.hybridrt.performance")->isEnabled(),
              "a saved reference path keeps hybrid preferences inactive");
        Check(restarted.Session().DisplayOptions().hybridRt.ao == AmbientOcclusionMode::Cortao,
              "restart restores CORTAO");
        Check(restarted.Session().DisplayOptions().hybridRt.overrideActive &&
                  restarted.Session().DisplayOptions().hybridRt.enabled &&
                  restarted.Session().DisplayOptions().hybridRt.quality ==
                      HybridRtQuality::Performance &&
                  !restarted.Session().DisplayOptions().hybridRt.rtShadows,
              "restart restores hybrid RT overrides chosen from the menu");
    }
    hybridEnable->trigger();
    performance->trigger();
    Check(session.DisplayOptions().hybridRt.quality == HybridRtQuality::Config &&
              !session.DisplayOptions().hybridRt.rtShadows,
          "clearing the preset follows file sampling and retains manual toggles");
    hybridReset->trigger();
    Check(!session.DisplayOptions().hybridRt.overrideActive &&
              !session.DisplayOptions().hybridRt.enabled && !hybridReset->isEnabled() &&
              !hybridShadows->isEnabled(),
          "resetting hybrid RT returns to follow-config state");
    for (auto* action : window.findChildren<QAction*>())
        if (action->property("mmdCommandId").toInt() == MDS_CMD_TOGGLE_UI_LANGUAGE)
            Check(!action->isVisible(),
                  "language selection lives in Preferences, not the Help menu");
    QPointer<QMenu> renderer = window.findChild<QMenu*>("menu.renderer");
    Check(bool(renderer), "renderer menu");
    for (auto* candidate : renderer->actions())
        if (candidate->isEnabled()) {
            QPointer<QAction> action = candidate;
            const auto backend = rhi::Backend(action->property("rhiBackend").toInt());
            action->trigger();
            Check(renderer && action && action->isChecked() &&
                      window.RenderWindow()->Options().backend == backend,
                  "backend selection retains the dispatch menu and updates checked state");
            for (auto* other : renderer->actions())
                Check(other->isChecked() == (other == action), "only selected backend is checked");
        }
    Check(session.Revision() == revision && session.Dirty() == dirty &&
              session.Runtime().Counters().frames == frames &&
              session.Runtime().Resource(0) == resource && !window.isVisible(),
          "menu commands preserve the loaded scene and hidden window");
    std::cout << "Loaded-model language switching passed: " << model.u8string() << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << "language switch: " << error.what() << '\n';
    return 1;
}
