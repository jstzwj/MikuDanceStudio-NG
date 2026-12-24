#pragma once
#include <QByteArray>
#include <QSize>
#include <QStringList>
#include <QtGlobal>

namespace mikudancestudio::qt {
// W-332 (Chief W307): a first launch or a missing/invalid saved uiMode defaults
// to Velvet on Android; the desktop default stays classic. An explicitly saved
// "classic" is still read back as classic on every platform.
inline QString DefaultUiModeForPlatform(bool android) {
    return android ? QStringLiteral("velvet") : QStringLiteral("classic");
}

struct EditorSettings {
    QString language = "system";
    bool lowPower = false;
    bool mipmaps = true, antialiasing = true, wireframe = false;
    bool rememberFolders = true;
    QStringList directories;
    int backend = -1; // rhi::Backend, -1 = platform default
    int renderPath =
        -1; // SceneRenderPath, -1 = platform default, 0 = Ray-MMD, 1 = fixed-function, 2 = RayTracing CPU, 3 = RayTracing GPU
    QString rayConfigPath;
    bool hybridRtOverride = false;
    bool hybridRtEnabled = false;
    bool hybridRtShadows = true;
    int aoMode = 0;
    bool hybridSurfelGi = true;
    bool hybridSsrPtFallback = true;
    bool hybridSvgf = true;
    int hybridRtQuality = 0;
    bool separate = false, alwaysOnTop = false;
    QByteArray separateGeometry;
    QSize separateSize{800, 657};
    // Velvet Stage: tutorial completion and the last project the entry screen
    // may offer. Both are additive JSON keys; older builds ignore them.
    bool firstRunSeen = false;
    QString recentProject;
    // Last UI the user chose ("classic" or "velvet"); --ui overrides it.
#if defined(Q_OS_ANDROID)
    QString uiMode = DefaultUiModeForPlatform(true);
#else
    QString uiMode = DefaultUiModeForPlatform(false);
#endif
    // Last velvet/entry window client size (user-resizable, any aspect).
    // Invalid (-1,-1) means "use the 16:9 default for the current screen".
    QSize velvetSize{-1, -1};
};

class EditorSettingsStore {
public:
    explicit EditorSettingsStore(QString path, bool migrateLegacy = false);
    static EditorSettingsStore ForApplication();
    EditorSettings Load(QString& diagnostic) const;
    bool Save(const EditorSettings&, QString& diagnostic) const;
    const QString& path() const { return path_; }

private:
    QString path_;
    bool migrateLegacy_;
};
}
