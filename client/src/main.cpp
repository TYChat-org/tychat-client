#include <QApplication>
#include <QMessageBox>
#include <QScreen>

#include "ui/MainWindow.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    QApplication::setOrganizationName(QStringLiteral("TYChat"));
    QApplication::setOrganizationDomain(QStringLiteral("tychat.local"));
    QApplication::setApplicationName(QStringLiteral("TYChat"));
    QApplication::setApplicationVersion(QStringLiteral(TYCHAT_VERSION));

    tychat::MainWindow window;
    window.show();

    return app.exec();
}
