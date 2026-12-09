#pragma once
#include "language.hpp"
#include <QDialog>
#include <QString>
#include <functional>
class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
namespace mikudancestudio::qt {
// Editable snapshot of File > Preferences. The window reads the live values
// before populating the dialog and applies one snapshot on Apply/OK.
struct PreferencesValues {
    QString language = "system";
    bool antialiasing = true;
    bool mipmaps = true;
    bool wireframe = false;
    bool lowPower = false;
    bool rememberFolders = true;
    int renderPath =
        0; // SceneRenderPath: 0 Ray-MMD, 1 fixed-function, 2 RayTracing CPU, 3 RayTracing GPU
    QString rayConfigPath;
    int backend = -1; // rhi::Backend, -1 = platform default
};
class PreferencesDialog final : public QDialog {
public:
    PreferencesDialog(Language&, std::function<PreferencesValues()> read,
                      std::function<bool(const PreferencesValues&)> apply,
                      std::function<void()> openSettings, QWidget* parent);
    void Retranslate();
    void Reset();

private:
    PreferencesValues Values() const;
    void Populate(const PreferencesValues&);
    bool Apply();
    void BrowseRayConfig();
    Language& language_;
    std::function<PreferencesValues()> read_;
    std::function<bool(const PreferencesValues&)> apply_;
    std::function<void()> openSettings_;
    QComboBox *languages_, *renderPath_, *backend_;
    QLineEdit* rayConfig_;
    QPushButton *rayBrowse_, *rayClear_, *openSettingsButton_, *defaultsButton_;
    QCheckBox *antialiasing_, *mipmaps_, *wireframe_, *lowPower_, *rememberFolders_;
    QGroupBox *displayGroup_, *renderingGroup_, *filesGroup_;
    QLabel *label_, *renderPathLabel_, *rayConfigLabel_, *backendLabel_, *description_;
    QDialogButtonBox* buttons_;
};
}
