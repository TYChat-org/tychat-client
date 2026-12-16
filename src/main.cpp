#include <QApplication>
#include <QMenuBar>
#include <QMessageBox>
#include <QScreen>

#include <cstdio>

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

    // 排障开关：打印菜单栏结构后直接退出（不连服务器）
    if (qEnvironmentVariableIsSet("TYCHAT_MENU_DUMP")) {
        const auto menuActions = window.menuBar()->actions();
        for (QAction *a : menuActions) {
            std::fprintf(stderr, "MENU %s\n", qPrintable(a->text()));
            if (QMenu *m = a->menu()) {
                for (QAction *sub : m->actions()) {
                    if (sub->isSeparator()) {
                        std::fprintf(stderr, "  ---\n");
                    } else {
                        std::fprintf(stderr, "  %s%s\n",
                                     sub->isEnabled() ? "" : "[禁用] ",
                                     qPrintable(sub->text()));
                    }
                }
            }
        }
        return 0;
    }

    return app.exec();
}
