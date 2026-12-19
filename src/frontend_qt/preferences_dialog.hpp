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
class QPushButton;
namespace mikudancestudio::qt {
// Editable snapshot of File > Preferences. The window reads the live values
// before populating the dialog and applies one snapshot on Apply/OK. Rendering
// settings live in the MikuDanceStudio-NG menu instead.
struct PreferencesValues {
    QString language = "system";
    bool antialiasing = true;
    bool mipmaps = true;
    bool wireframe = false;
    bool lowPower = false;
    bool rememberFolders = true;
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
    Language& language_;
    std::function<PreferencesValues()> read_;
    std::function<bool(const PreferencesValues&)> apply_;
    std::function<void()> openSettings_;
    QComboBox* languages_;
    QPushButton *openSettingsButton_, *defaultsButton_;
    QCheckBox *antialiasing_, *mipmaps_, *wireframe_, *lowPower_, *rememberFolders_;
    QGroupBox *displayGroup_, *filesGroup_;
    QLabel *label_, *description_;
    QDialogButtonBox* buttons_;
};
}
