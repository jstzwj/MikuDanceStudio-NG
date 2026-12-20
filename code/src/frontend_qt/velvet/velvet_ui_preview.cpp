// Interactive preview shell for the Velvet Stage Qt landing: a real window you can click.
#include "velvet/velvet_widgets.hpp"

#include <QApplication>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    mikudancestudio::qt::velvet::VelvetShell shell;
    shell.setWindowTitle(QStringLiteral("MikuDanceStudio NG · Velvet UI preview"));
    shell.resize(1600, 1000);
    shell.show();
    return app.exec();
}
