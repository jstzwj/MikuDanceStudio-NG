#pragma once
class QApplication;
class QPalette;
namespace mikudancestudio::qt {
bool MobileEditorPlatform();
bool DarkEditorPalette(const QPalette&);
// Install before creating controls. Repeated calls preserve the selected style.
void InstallEditorStyle(QApplication&);
}
