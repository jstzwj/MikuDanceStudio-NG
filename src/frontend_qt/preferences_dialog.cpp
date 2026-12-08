#include "preferences_dialog.hpp"
#include "mikudancestudio/rhi_backend.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFrame>
#include <QGuiApplication>
#include <QScrollArea>
#include <QScreen>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
namespace mikudancestudio::qt {
PreferencesDialog::PreferencesDialog(Language& language, std::function<PreferencesValues()> read,
                                     std::function<bool(const PreferencesValues&)> apply,
                                     std::function<void()> openSettings, QWidget* parent)
    : QDialog(parent), language_(language), read_(std::move(read)), apply_(std::move(apply)),
      openSettings_(std::move(openSettings)), languages_(new QComboBox(this)),
      renderPath_(new QComboBox(this)), backend_(new QComboBox(this)),
      rayConfig_(new QLineEdit(this)), rayBrowse_(new QPushButton(this)),
      rayClear_(new QPushButton(this)), openSettingsButton_(new QPushButton(this)),
      defaultsButton_(new QPushButton(this)), antialiasing_(new QCheckBox(this)),
      mipmaps_(new QCheckBox(this)), wireframe_(new QCheckBox(this)),
      lowPower_(new QCheckBox(this)), rememberFolders_(new QCheckBox(this)),
      displayGroup_(new QGroupBox(this)), renderingGroup_(new QGroupBox(this)),
      filesGroup_(new QGroupBox(this)), label_(new QLabel(this)),
      renderPathLabel_(new QLabel(this)), rayConfigLabel_(new QLabel(this)),
      backendLabel_(new QLabel(this)), description_(new QLabel(this)),
      buttons_(new QDialogButtonBox(
          QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this)) {
    setObjectName("preferences");
#ifdef __ANDROID__
    setWindowFlags(Qt::Window);
    // Keep part of the editor window visible behind the modal settings page.
    // A full-screen window makes Android report the editor's accessibility
    // root as absent after the dialog closes until another input event.
    if (const auto* screen = QGuiApplication::primaryScreen()) {
        const QSize available = screen->availableGeometry().size();
        setMaximumSize(available);
        resize(qMin(available.width() - 64, 720), qMin(available.height() - 64, 760));
    }
#endif
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setWindowModality(Qt::WindowModal);
    languages_->setObjectName("preferences.language");
    languages_->addItem(QString(), "system");
    for (const auto& info : Language::Available())
        languages_->addItem(info.nativeName, info.code);
    label_->setBuddy(languages_);
    description_->setWordWrap(true);

    antialiasing_->setObjectName("preferences.antialiasing");
    mipmaps_->setObjectName("preferences.mipmaps");
    wireframe_->setObjectName("preferences.wireframe");
    lowPower_->setObjectName("preferences.lowpower");
    rememberFolders_->setObjectName("preferences.rememberfolders");
    auto* displayLayout = new QVBoxLayout(displayGroup_);
    for (auto* box : {antialiasing_, mipmaps_, wireframe_, lowPower_})
        displayLayout->addWidget(box);

    renderPath_->setObjectName("preferences.renderpath");
    renderPath_->addItem(QString(), 0);
    renderPath_->addItem(QString(), 1);
    renderPath_->addItem(QStringLiteral("RayTracing (CPU)"), 2);
    renderPath_->addItem(QStringLiteral("RayTracing (GPU)"), 3);
    backend_->setObjectName("preferences.backend");
    for (auto pair : {std::pair{rhi::Backend::D3D11, "DirectX 11"},
                      {rhi::Backend::D3D12, "DirectX 12"},
                      {rhi::Backend::Vulkan, "Vulkan"},
                      {rhi::Backend::Metal, "Metal"}})
        if (rhi::BackendAvailable(pair.first))
            backend_->addItem(pair.second, int(pair.first));
    rayConfig_->setObjectName("preferences.rayconfig");
    rayConfig_->setReadOnly(true);
    rayBrowse_->setObjectName("preferences.browse");
    rayClear_->setObjectName("preferences.clear");
    auto* rayRow = new QHBoxLayout;
    rayRow->addWidget(rayConfig_, 1);
    rayRow->addWidget(rayBrowse_);
    rayRow->addWidget(rayClear_);
    auto* renderingForm = new QFormLayout(renderingGroup_);
    renderingForm->addRow(renderPathLabel_, renderPath_);
    renderingForm->addRow(rayConfigLabel_, rayRow);
    renderingForm->addRow(backendLabel_, backend_);

    rememberFolders_->setObjectName("preferences.rememberfolders");
    openSettingsButton_->setObjectName("preferences.opensettings");
    defaultsButton_->setObjectName("preferences.defaults");
    auto* filesLayout = new QVBoxLayout(filesGroup_);
    filesLayout->addWidget(rememberFolders_);
    auto* fileButtons = new QHBoxLayout;
#ifndef __ANDROID__
    fileButtons->addWidget(openSettingsButton_);
#else
    openSettingsButton_->hide();
#endif
    fileButtons->addWidget(defaultsButton_);
    fileButtons->addStretch(1);
    filesLayout->addLayout(fileButtons);

    // The content is taller than a phone's landscape work area. Keep the
    // action buttons outside a scrolling body so they never leave the screen.
    auto* content = new QWidget(this);
    auto* contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    auto* form = new QFormLayout;
    form->addRow(label_, languages_);
    contentLayout->addLayout(form);
    contentLayout->addWidget(displayGroup_);
    contentLayout->addWidget(renderingGroup_);
    contentLayout->addWidget(filesGroup_);
    contentLayout->addWidget(description_);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName("preferences.scroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(content);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(scroll, 1);
    layout->addWidget(buttons_);

    connect(buttons_->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            [this] { Apply(); });
    connect(buttons_, &QDialogButtonBox::accepted, this, [this] {
        if (Apply())
            accept();
    });
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(rayBrowse_, &QPushButton::clicked, this, &PreferencesDialog::BrowseRayConfig);
    connect(rayClear_, &QPushButton::clicked, this, [this] { rayConfig_->clear(); });
    connect(defaultsButton_, &QPushButton::clicked, this, [this] {
        auto defaults = PreferencesValues{};
        defaults.backend = int(rhi::DefaultBackend());
#ifdef __ANDROID__
        // Restoring defaults must not opt the emulator into the desktop Ray
        // pipeline; the original fixed-function path is the mobile default.
        defaults.renderPath = 1;
#endif
        Populate(defaults);
    });
    connect(openSettingsButton_, &QPushButton::clicked, this, [this] {
        if (openSettings_)
            openSettings_();
    });
    Retranslate();
    Reset();
}
PreferencesValues PreferencesDialog::Values() const {
    PreferencesValues values;
    values.language = languages_->currentData().toString();
    values.antialiasing = antialiasing_->isChecked();
    values.mipmaps = mipmaps_->isChecked();
    values.wireframe = wireframe_->isChecked();
    values.lowPower = lowPower_->isChecked();
    values.rememberFolders = rememberFolders_->isChecked();
    values.renderPath = renderPath_->currentData().toInt();
    values.rayConfigPath = rayConfig_->text();
    values.backend = backend_->currentData().toInt();
    return values;
}
void PreferencesDialog::Populate(const PreferencesValues& values) {
    const auto language = languages_->findData(values.language);
    languages_->setCurrentIndex(language < 0 ? 0 : language);
    antialiasing_->setChecked(values.antialiasing);
    mipmaps_->setChecked(values.mipmaps);
    wireframe_->setChecked(values.wireframe);
    lowPower_->setChecked(values.lowPower);
    rememberFolders_->setChecked(values.rememberFolders);
    const auto path = renderPath_->findData(values.renderPath);
    renderPath_->setCurrentIndex(path < 0 ? 0 : path);
    rayConfig_->setText(values.rayConfigPath);
    rayConfig_->setToolTip(values.rayConfigPath);
    auto backend = backend_->findData(values.backend);
    if (backend < 0)
        backend = backend_->findData(int(rhi::DefaultBackend()));
    if (backend >= 0)
        backend_->setCurrentIndex(backend);
}
void PreferencesDialog::Reset() {
    Populate(read_());
}
bool PreferencesDialog::Apply() {
    if (!apply_(Values()))
        return false;
    Retranslate();
    return true;
}
void PreferencesDialog::BrowseRayConfig() {
    const auto path =
        QFileDialog::getOpenFileName(this, language_.Text("preferences.rayconfig.title"),
                                     QFileInfo(rayConfig_->text()).absolutePath(),
                                     language_.Text("preferences.rayconfig.filter"));
    if (!path.isEmpty()) {
        rayConfig_->setText(QDir::toNativeSeparators(path));
        rayConfig_->setToolTip(rayConfig_->text());
    }
}
void PreferencesDialog::Retranslate() {
    setWindowTitle(language_.Text("preferences.title"));
    label_->setText(language_.Text("preferences.language"));
    displayGroup_->setTitle(language_.Text("preferences.display"));
    renderingGroup_->setTitle(language_.Text("preferences.rendering"));
    filesGroup_->setTitle(language_.Text("preferences.files"));
    antialiasing_->setText(language_.Text("preferences.antialiasing"));
    mipmaps_->setText(language_.Text("preferences.mipmaps"));
    wireframe_->setText(language_.Text("preferences.wireframe"));
    lowPower_->setText(language_.Text("preferences.lowpower"));
    rememberFolders_->setText(language_.Text("preferences.rememberfolders"));
    renderPathLabel_->setText(language_.Text("preferences.renderpath"));
    renderPath_->setItemText(0, language_.Text("preferences.renderpath.ray"));
    renderPath_->setItemText(1, language_.Text("preferences.renderpath.legacy"));
    rayConfigLabel_->setText(language_.Text("preferences.rayconfig"));
    rayBrowse_->setText(language_.Text("preferences.browse"));
    rayClear_->setText(language_.Text("preferences.clear"));
    backendLabel_->setText(language_.Text("preferences.backend"));
    openSettingsButton_->setText(language_.Text("preferences.opensettings"));
    defaultsButton_->setText(language_.Text("preferences.defaults"));
    description_->setText(language_.Text("preferences.language.help"));
    languages_->setItemText(0, language_.Text("preferences.system"));
    buttons_->button(QDialogButtonBox::Ok)->setText(language_.Text("preferences.ok"));
    buttons_->button(QDialogButtonBox::Cancel)->setText(language_.Text("preferences.cancel"));
    buttons_->button(QDialogButtonBox::Apply)->setText(language_.Text("preferences.apply"));
#ifdef __ANDROID__
    // The Activity owns the maximized window; a fixed 420dp minimum would be
    // wider than a phone's landscape work area.
    setMinimumWidth(320);
#else
    setMinimumWidth(std::max(420, minimumSizeHint().width()));
    adjustSize();
#endif
}
}
