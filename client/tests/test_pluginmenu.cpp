// 插件菜单注入测试：ui.menuTitle（独立顶级菜单）、分隔线、管理动作解析。

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <cstdio>

#include "core/PluginManager.h"

using namespace tychat;

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (cond) {                                                            \
            ++g_pass;                                                          \
        } else {                                                               \
            ++g_fail;                                                          \
            std::fprintf(stderr, "FAIL  line %d : %s\n", __LINE__, #cond);     \
        }                                                                      \
    } while (0)

#define CHECK_EQ(actual, expected)                                             \
    do {                                                                       \
        const auto a_ = (actual);                                              \
        const auto e_ = (expected);                                            \
        if (a_ == e_) {                                                        \
            ++g_pass;                                                          \
        } else {                                                               \
            ++g_fail;                                                          \
            std::fprintf(stderr, "FAIL  line %d : %s != %s\n", __LINE__, #actual, #expected); \
        }                                                                      \
    } while (0)

// ---------------------------------------------------------------------------
// fixture：在 build/tmp 下建一个临时 app 目录，写入 ExPlugin/<id>/plugin.json
// ---------------------------------------------------------------------------

static QString makeRoot(const QString &name)
{
    const QString base = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../tmp/plugin-menu-test"));
    const QString root = base + QLatin1Char('/') + name;
    QDir(root).removeRecursively();
    QDir().mkpath(root);
    return root;
}

static void writePlugin(const QString &root, const QString &id, const QJsonObject &manifest)
{
    const QString dir = root + QStringLiteral("/ExPlugin/") + id;
    QDir().mkpath(dir);

    QFile f(dir + QStringLiteral("/plugin.json"));
    f.open(QIODevice::WriteOnly);
    f.write(QJsonDocument(manifest).toJson());
    f.close();

    QFile e(dir + QStringLiteral("/run.exe"));
    e.open(QIODevice::WriteOnly);
    e.write("x");
    e.close();
}

static QJsonObject hubManifest(const QString &menuTitle)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), QStringLiteral("hub"));
    o.insert(QStringLiteral("name"), QStringLiteral("TYChat 服务端"));
    o.insert(QStringLiteral("version"), QStringLiteral("0.1.0"));
    o.insert(QStringLiteral("type"), QStringLiteral("server"));
    o.insert(QStringLiteral("entry"), QStringLiteral("run.exe"));

    QJsonArray menu;
    auto item = [](const QString &label, const QString &action, const QString &target = QString()) {
        QJsonObject i;
        i.insert(QStringLiteral("label"), label);
        if (!action.isEmpty()) i.insert(QStringLiteral("action"), action);
        if (!target.isEmpty()) i.insert(QStringLiteral("target"), target);
        return i;
    };
    menu.append(item(QStringLiteral("启动服务端"), QStringLiteral("launch")));
    menu.append(item(QStringLiteral("停止服务端"), QStringLiteral("stop")));
    menu.append(item(QStringLiteral("重启服务端"), QStringLiteral("restart")));
    menu.append(item(QStringLiteral("-"), QString()));
    menu.append(item(QStringLiteral("运行状态…"), QStringLiteral("status")));
    menu.append(item(QStringLiteral("-"), QString()));
    menu.append(item(QStringLiteral("打开数据目录"), QStringLiteral("open"),
                     QStringLiteral("%APPDATA%\\TYChat")));
    menu.append(item(QStringLiteral("打开插件目录"), QStringLiteral("open"),
                     QStringLiteral("%PLUGINDIR%")));

    QJsonObject ui;
    if (!menuTitle.isEmpty()) ui.insert(QStringLiteral("menuTitle"), menuTitle);
    ui.insert(QStringLiteral("menu"), menu);
    ui.insert(QStringLiteral("statusFile"), QStringLiteral("%APPDATA%\\TYChat\\hub.state"));
    o.insert(QStringLiteral("ui"), ui);
    return o;
}

// ---------------------------------------------------------------------------

static void testIndependentMenu()
{
    const QString root = makeRoot(QStringLiteral("independent"));
    writePlugin(root, QStringLiteral("hub"), hubManifest(QStringLiteral("服务端")));

    PluginManager mgr;
    CHECK_EQ(mgr.scan(root), 1);

    const PluginInfo p = mgr.findById(QStringLiteral("hub"));
    CHECK(p.valid);
    CHECK_EQ(p.menuTitle, QStringLiteral("服务端"));
    CHECK_EQ(p.menuItems.size(), 8);
}

static void testMenuActions()
{
    const QString root = makeRoot(QStringLiteral("actions"));
    writePlugin(root, QStringLiteral("hub"), hubManifest(QStringLiteral("服务端")));

    PluginManager mgr;
    mgr.scan(root);
    const PluginInfo p = mgr.findById(QStringLiteral("hub"));

    CHECK_EQ(p.menuItems.at(0).action, QStringLiteral("launch"));
    CHECK_EQ(p.menuItems.at(1).action, QStringLiteral("stop"));
    CHECK_EQ(p.menuItems.at(2).action, QStringLiteral("restart"));
    CHECK_EQ(p.menuItems.at(4).action, QStringLiteral("status"));

    // 分隔线：label 为 "-"，不携带动作
    CHECK_EQ(p.menuItems.at(3).label, QStringLiteral("-"));
    CHECK_EQ(p.menuItems.at(5).label, QStringLiteral("-"));
}

static void testOpenWithPluginDirVar()
{
    const QString root = makeRoot(QStringLiteral("openvar"));
    writePlugin(root, QStringLiteral("hub"), hubManifest(QStringLiteral("服务端")));

    PluginManager mgr;
    mgr.scan(root);
    const PluginInfo p = mgr.findById(QStringLiteral("hub"));

    // target 原样保留，展开发生在打开动作那一刻（%PLUGINDIR% 由主窗口替换）
    CHECK_EQ(p.menuItems.at(6).target, QStringLiteral("%APPDATA%\\TYChat"));
    CHECK_EQ(p.menuItems.at(7).target, QStringLiteral("%PLUGINDIR%"));
}

static void testNoMenuTitleKeepsLegacy()
{
    const QString root = makeRoot(QStringLiteral("legacy"));
    writePlugin(root, QStringLiteral("hub"), hubManifest(QString()));

    PluginManager mgr;
    mgr.scan(root);
    const PluginInfo p = mgr.findById(QStringLiteral("hub"));

    CHECK(p.valid);
    CHECK(p.menuTitle.isEmpty());
    CHECK_EQ(p.menuItems.size(), 8);
}

static void testStatusFile()
{
    const QString root = makeRoot(QStringLiteral("statusfile"));
    writePlugin(root, QStringLiteral("hub"), hubManifest(QStringLiteral("服务端")));

    PluginManager mgr;
    mgr.scan(root);
    const PluginInfo p = mgr.findById(QStringLiteral("hub"));

    // 清单里写的是 %APPDATA%\TYChat\hub.state，投影时应已展开成绝对路径
    CHECK(!p.statusFile.isEmpty());
    CHECK(!p.statusFile.contains(QLatin1Char('%')));
}

static void testMenuTitleTruncated()
{
    const QString root = makeRoot(QStringLiteral("longtitle"));
    const QString longTitle = QStringLiteral("长").repeated(60);
    writePlugin(root, QStringLiteral("hub"), hubManifest(longTitle));

    PluginManager mgr;
    mgr.scan(root);
    const PluginInfo p = mgr.findById(QStringLiteral("hub"));

    CHECK_EQ(p.menuTitle.size(), 32);
}

int runPluginMenuTests()
{
    testIndependentMenu();
    testMenuActions();
    testOpenWithPluginDirVar();
    testNoMenuTitleKeepsLegacy();
    testMenuTitleTruncated();
    testStatusFile();

    std::printf("[pluginmenu] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
