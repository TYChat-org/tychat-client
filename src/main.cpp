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

    // 开发者模式（P1 §3.4）：
    //   --plugin-dev-dir <dir>（可多次；目录本身含 plugin.json 或子目录含 plugin.json）
    //   --plugin-trace（把 RPC 往返以 [trace] 写入插件日志；也可用环境变量 XPR_TRACE=1）
    {
        QStringList devDirs;
        bool trace = false;
        const QStringList args = QCoreApplication::arguments();
        for (int i = 1; i < args.size(); ++i) {
            const QString &a = args.at(i);
            if (a == QLatin1String("--plugin-dev-dir") && i + 1 < args.size()) {
                devDirs.append(args.at(++i));
            } else if (a.startsWith(QLatin1String("--plugin-dev-dir="))) {
                devDirs.append(a.mid(int(QLatin1String("--plugin-dev-dir=").size())));
            } else if (a == QLatin1String("--plugin-trace")) {
                trace = true;
            }
        }
        if (!devDirs.isEmpty() || trace) window.setPluginDevOptions(devDirs, trace);
    }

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
